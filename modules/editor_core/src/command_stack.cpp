#include "astral/editor_core/command_stack.hpp"

#include <utility>

namespace astral::editor_core {

namespace {

class CompoundCommand final : public IEditorCommand {
public:
    CompoundCommand(std::string label, std::vector<std::unique_ptr<IEditorCommand>> children)
        : label_(std::move(label)), children_(std::move(children)) {}

    [[nodiscard]] std::string_view label() const noexcept override { return label_; }

    [[nodiscard]] bool compensation_failed() const noexcept override {
        return compensation_failed_;
    }

    [[nodiscard]] core::Result<void> apply(world::World& world,
                                           const core::TypeRegistry& registry) override {
        compensation_failed_ = false;
        for (size_t i = 0U; i < children_.size(); ++i) {
            if (auto r = children_[i]->apply(world, registry); !r) {
                if (children_[i]->compensation_failed()) {
                    compensation_failed_ = true;
                }
                for (size_t k = i; k > 0U; --k) {
                    if (!children_[k - 1U]->revert(world, registry) ||
                        children_[k - 1U]->compensation_failed()) {
                        compensation_failed_ = true;
                    }
                }
                return r.error();
            }
        }
        return core::Result<void>::success();
    }

    [[nodiscard]] core::Result<void> revert(world::World& world,
                                            const core::TypeRegistry& registry) override {
        compensation_failed_ = false;
        for (size_t i = children_.size(); i > 0U; --i) {
            if (auto r = children_[i - 1U]->revert(world, registry); !r) {
                if (children_[i - 1U]->compensation_failed()) {
                    compensation_failed_ = true;
                }
                for (size_t k = i; k < children_.size(); ++k) {
                    if (!children_[k]->apply(world, registry) ||
                        children_[k]->compensation_failed()) {
                        compensation_failed_ = true;
                    }
                }
                return r.error();
            }
        }
        return core::Result<void>::success();
    }

    void on_discard(world::World& world) noexcept override {
        for (size_t i = children_.size(); i > 0U; --i) {
            children_[i - 1U]->on_discard(world);
        }
    }

private:
    std::string label_;
    std::vector<std::unique_ptr<IEditorCommand>> children_;
    bool compensation_failed_ = false;
};

} // namespace

void CommandStack::push_committed(std::unique_ptr<IEditorCommand> cmd, world::World& world,
                                  uint64_t before_rev, uint64_t after_rev) {
    for (size_t i = history_.size(); i > cursor_; --i) {
        history_[i - 1U].cmd->on_discard(world);
    }
    history_.resize(cursor_);

    history_.push_back(HistoryEntry{std::move(cmd), before_rev, after_rev});
    if (max_history_ > 0U) {
        while (history_.size() > max_history_) {
            history_.front().cmd->on_discard(world);
            history_.erase(history_.begin());
        }
    }
    cursor_ = history_.size();
    merge_sealed_ = false;
}

core::Result<void> CommandStack::execute(std::unique_ptr<IEditorCommand> cmd, world::World& world,
                                         const core::TypeRegistry& registry) {
    if (recovery_required_) {
        if (cmd) {
            cmd->on_discard(world);
        }
        return core::Error::make(core::ErrorCode::InternalError,
                                 "CommandStack requires recovery via clear()");
    }
    if (!cmd) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Command must not be null");
    }
    if (auto res = cmd->apply(world, registry); !res) {
        const bool broken = cmd->compensation_failed();
        cmd->on_discard(world);
        if (broken) {
            recovery_required_ = true;
            current_revision_ = next_revision_++;
        }
        return res.error();
    }
    if (cmd->is_noop()) {
        cmd->on_discard(world);
        return core::Result<void>::success();
    }

    const uint64_t prev_rev = current_revision_;
    const uint64_t new_rev = next_revision_++;
    current_revision_ = new_rev;

    if (!active_tx_.empty()) {
        auto& children = active_tx_.back().children;
        if (!children.empty() && children.back()->try_merge_in_transaction(*cmd)) {
            cmd->on_discard(world);
            if (children.back()->is_noop()) {
                children.back()->on_discard(world);
                children.pop_back();
                if (children.empty()) {
                    current_revision_ = active_tx_.back().start_revision;
                }
            }
            return core::Result<void>::success();
        }
        children.push_back(std::move(cmd));
        return core::Result<void>::success();
    }

    if (!merge_sealed_ && cursor_ > 0U && cursor_ == history_.size() && cmd->merge_key() != 0U) {
        auto& top = history_[cursor_ - 1U];
        if (top.cmd->merge_key() == cmd->merge_key() && top.cmd->try_merge(*cmd)) {
            cmd->on_discard(world);
            if (top.cmd->is_noop()) {
                const uint64_t restored_rev = top.before_revision;
                top.cmd->on_discard(world);
                history_.pop_back();
                --cursor_;
                current_revision_ = restored_rev;
            } else {
                top.after_revision = new_rev;
            }
            return core::Result<void>::success();
        }
    }

    push_committed(std::move(cmd), world, prev_rev, new_rev);
    return core::Result<void>::success();
}

void CommandStack::begin_transaction(std::string label) {
    if (recovery_required_) {
        return;
    }
    active_tx_.push_back(OpenTransaction{std::move(label), {}, current_revision_});
}

core::Result<void> CommandStack::commit_transaction(world::World& world) {
    if (recovery_required_) {
        return core::Error::make(core::ErrorCode::InternalError,
                                 "CommandStack requires recovery via clear()");
    }
    if (active_tx_.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "No open transaction to commit");
    }
    OpenTransaction tx = std::move(active_tx_.back());
    active_tx_.pop_back();

    // Automatically prune empty / no-op transactions (O3DE pattern).
    if (tx.children.empty()) {
        current_revision_ = tx.start_revision;
        return core::Result<void>::success();
    }

    std::unique_ptr<IEditorCommand> final_cmd;
    if (tx.children.size() == 1U) {
        final_cmd = std::move(tx.children.front());
    } else {
        final_cmd = std::make_unique<CompoundCommand>(std::move(tx.label), std::move(tx.children));
    }

    if (!active_tx_.empty()) {
        auto& outer_children = active_tx_.back().children;
        if (!outer_children.empty() &&
            outer_children.back()->try_merge_in_transaction(*final_cmd)) {
            final_cmd->on_discard(world);
            if (outer_children.back()->is_noop()) {
                outer_children.back()->on_discard(world);
                outer_children.pop_back();
                if (outer_children.empty()) {
                    current_revision_ = active_tx_.back().start_revision;
                }
            }
            return core::Result<void>::success();
        }
        outer_children.push_back(std::move(final_cmd));
        return core::Result<void>::success();
    }

    const uint64_t new_rev = next_revision_++;
    current_revision_ = new_rev;
    push_committed(std::move(final_cmd), world, tx.start_revision, new_rev);
    return core::Result<void>::success();
}

core::Result<void> CommandStack::rollback_transaction(world::World& world,
                                                      const core::TypeRegistry& registry) {
    if (recovery_required_) {
        return core::Error::make(core::ErrorCode::InternalError,
                                 "CommandStack requires recovery via clear()");
    }
    if (active_tx_.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "No open transaction to rollback");
    }
    OpenTransaction& tx = active_tx_.back();
    for (size_t i = tx.children.size(); i > 0U; --i) {
        if (auto r = tx.children[i - 1U]->revert(world, registry); !r) {
            if (tx.children[i - 1U]->compensation_failed()) {
                recovery_required_ = true;
                current_revision_ = next_revision_++;
            }
            tx.children.resize(i);
            return r.error();
        }
        tx.children[i - 1U]->on_discard(world);
    }
    const uint64_t restored_rev = tx.start_revision;
    active_tx_.pop_back();
    current_revision_ = restored_rev;
    return core::Result<void>::success();
}

core::Result<void> CommandStack::undo(world::World& world, const core::TypeRegistry& registry) {
    if (recovery_required_) {
        return core::Error::make(core::ErrorCode::InternalError,
                                 "CommandStack requires recovery via clear()");
    }
    if (!can_undo()) {
        return core::Error::make(core::ErrorCode::OutOfRange,
                                 active_tx_.empty() ? "Nothing to undo"
                                                    : "Cannot undo while transaction is open");
    }
    HistoryEntry& entry = history_[cursor_ - 1U];
    if (auto res = entry.cmd->revert(world, registry); !res) {
        if (entry.cmd->compensation_failed()) {
            recovery_required_ = true;
            current_revision_ = next_revision_++;
        }
        return res.error();
    }
    --cursor_;
    current_revision_ = entry.before_revision;
    merge_sealed_ = true;
    return core::Result<void>::success();
}

core::Result<void> CommandStack::redo(world::World& world, const core::TypeRegistry& registry) {
    if (recovery_required_) {
        return core::Error::make(core::ErrorCode::InternalError,
                                 "CommandStack requires recovery via clear()");
    }
    if (!can_redo()) {
        return core::Error::make(core::ErrorCode::OutOfRange,
                                 active_tx_.empty() ? "Nothing to redo"
                                                    : "Cannot redo while transaction is open");
    }
    HistoryEntry& entry = history_[cursor_];
    if (auto res = entry.cmd->apply(world, registry); !res) {
        if (entry.cmd->compensation_failed()) {
            recovery_required_ = true;
            current_revision_ = next_revision_++;
        }
        return res.error();
    }
    current_revision_ = entry.after_revision;
    ++cursor_;
    merge_sealed_ = true;
    return core::Result<void>::success();
}

void CommandStack::clear(world::World& world) noexcept {
    for (size_t t = active_tx_.size(); t > 0U; --t) {
        auto& children = active_tx_[t - 1U].children;
        for (size_t i = children.size(); i > 0U; --i) {
            children[i - 1U]->on_discard(world);
        }
    }
    active_tx_.clear();
    for (size_t i = history_.size(); i > 0U; --i) {
        history_[i - 1U].cmd->on_discard(world);
    }
    history_.clear();
    cursor_ = 0U;
    merge_sealed_ = false;
    recovery_required_ = false;
}

std::string_view CommandStack::undo_label() const noexcept {
    return can_undo() ? history_[cursor_ - 1U].cmd->label() : std::string_view{};
}

std::string_view CommandStack::redo_label() const noexcept {
    return can_redo() ? history_[cursor_].cmd->label() : std::string_view{};
}

ScopedTransaction::ScopedTransaction(CommandStack& stack, world::World& world,
                                     const core::TypeRegistry& registry, std::string label)
    : stack_(stack), world_(world), registry_(registry) {
    stack_.begin_transaction(std::move(label));
}

ScopedTransaction::~ScopedTransaction() {
    if (!finished_ && stack_.in_transaction()) {
        (void)stack_.rollback_transaction(world_, registry_);
    }
}

core::Result<void> ScopedTransaction::commit() {
    if (finished_) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "ScopedTransaction already finished");
    }
    finished_ = true;
    return stack_.commit_transaction(world_);
}

} // namespace astral::editor_core
