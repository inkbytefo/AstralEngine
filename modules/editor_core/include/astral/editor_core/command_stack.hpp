#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/core/visitor.hpp"
#include "astral/world/world.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace astral::editor_core {

// Reversible mutation unit for EditorSession / EditorDocument (ADR-013).
class IEditorCommand {
public:
    virtual ~IEditorCommand() = default;

    [[nodiscard]] virtual std::string_view label() const noexcept = 0;
    [[nodiscard]] virtual uint64_t merge_key() const noexcept { return 0U; }
    [[nodiscard]] virtual bool is_noop() const noexcept { return false; }
    [[nodiscard]] virtual bool compensation_failed() const noexcept { return false; }

    // Contracts: a failing apply() or revert() must leave world state unchanged and release any
    // temporary ECS slot reservations acquired during that failed attempt.
    [[nodiscard]] virtual core::Result<void> apply(world::World& world,
                                                   const core::TypeRegistry& registry) = 0;
    [[nodiscard]] virtual core::Result<void> revert(world::World& world,
                                                    const core::TypeRegistry& registry) = 0;

    // Optional coalescing for continuous drags/sliders sharing the same merge_key (Lumix/Godot).
    virtual bool try_merge(const IEditorCommand& /*next*/) { return false; }

    // Coalescing within a single transaction scope (cancels net-zero edits before commit).
    virtual bool try_merge_in_transaction(const IEditorCommand& next) { return try_merge(next); }

    // Called before command destruction when truncated/evicted from undo/redo history so commands
    // holding reserved ECS entity slots can release them cleanly back to the world freelist.
    virtual void on_discard(world::World& /*world*/) noexcept {}
};

// Transactional undo/redo stack with nested transaction scopes, no-op pruning, command
// coalescing, and revision-based dirty tracking (O3DE + Godot + Lumix patterns).
class CommandStack {
public:
    explicit CommandStack(size_t max_history = 256U) noexcept : max_history_(max_history) {}

    [[nodiscard]] core::Result<void> execute(std::unique_ptr<IEditorCommand> cmd,
                                             world::World& world,
                                             const core::TypeRegistry& registry);

    void begin_transaction(std::string label);
    [[nodiscard]] core::Result<void> commit_transaction(world::World& world);
    [[nodiscard]] core::Result<void> rollback_transaction(world::World& world,
                                                          const core::TypeRegistry& registry);

    [[nodiscard]] core::Result<void> undo(world::World& world, const core::TypeRegistry& registry);
    [[nodiscard]] core::Result<void> redo(world::World& world, const core::TypeRegistry& registry);

    void clear(world::World& world) noexcept;
    void seal_merge_boundary() noexcept { merge_sealed_ = true; }

    [[nodiscard]] bool can_undo() const noexcept {
        return !recovery_required_ && active_tx_.empty() && cursor_ > 0U;
    }
    [[nodiscard]] bool can_redo() const noexcept {
        return !recovery_required_ && active_tx_.empty() && cursor_ < history_.size();
    }
    [[nodiscard]] bool needs_recovery() const noexcept { return recovery_required_; }
    [[nodiscard]] size_t undo_count() const noexcept { return cursor_; }
    [[nodiscard]] size_t redo_count() const noexcept { return history_.size() - cursor_; }
    [[nodiscard]] bool in_transaction() const noexcept { return !active_tx_.empty(); }
    [[nodiscard]] size_t transaction_depth() const noexcept { return active_tx_.size(); }
    [[nodiscard]] uint64_t revision() const noexcept { return current_revision_; }
    [[nodiscard]] std::string_view undo_label() const noexcept;
    [[nodiscard]] std::string_view redo_label() const noexcept;

private:
    struct HistoryEntry {
        std::unique_ptr<IEditorCommand> cmd;
        uint64_t before_revision = 0U;
        uint64_t after_revision = 0U;
    };

    struct OpenTransaction {
        std::string label;
        std::vector<std::unique_ptr<IEditorCommand>> children;
        uint64_t start_revision = 0U;
    };

    void push_committed(std::unique_ptr<IEditorCommand> cmd, world::World& world,
                        uint64_t before_rev, uint64_t after_rev);

    size_t max_history_ = 256U;
    std::vector<HistoryEntry> history_;
    std::vector<OpenTransaction> active_tx_;
    size_t cursor_ = 0U;
    uint64_t current_revision_ = 0U;
    uint64_t next_revision_ = 1U;
    bool merge_sealed_ = false;
    bool recovery_required_ = false;
};

// RAII scope that begins a CommandStack transaction and rolls back on destruction unless
// commit() succeeded.
class ScopedTransaction {
public:
    ScopedTransaction(CommandStack& stack, world::World& world, const core::TypeRegistry& registry,
                      std::string label);
    ~ScopedTransaction();

    ScopedTransaction(const ScopedTransaction&) = delete;
    ScopedTransaction& operator=(const ScopedTransaction&) = delete;

    [[nodiscard]] core::Result<void> commit();

private:
    CommandStack& stack_;
    world::World& world_;
    const core::TypeRegistry& registry_;
    bool finished_ = false;
};

// Built-in transactional ECS authoring commands.
[[nodiscard]] std::unique_ptr<IEditorCommand>
make_spawn_entity_command(std::string name = "Entity", world::Entity parent = {},
                          world::Entity* out_entity = nullptr);

[[nodiscard]] std::unique_ptr<IEditorCommand> make_delete_entity_command(world::Entity root);

[[nodiscard]] std::unique_ptr<IEditorCommand>
make_add_component_command(world::Entity entity, std::string component_name,
                           core::JsonValue initial_json = {});

[[nodiscard]] std::unique_ptr<IEditorCommand>
make_remove_component_command(world::Entity entity, std::string component_name);

[[nodiscard]] std::unique_ptr<IEditorCommand>
make_set_property_command(world::Entity entity, std::string component_name, std::string field_path,
                          core::JsonValue new_value, uint64_t merge_key = 0U);

[[nodiscard]] std::unique_ptr<IEditorCommand> make_reparent_command(world::Entity child,
                                                                    world::Entity new_parent);

} // namespace astral::editor_core
