#include "astral/editor_core/editor_session.hpp"

#include "astral/world/components.hpp"

#include "editor_rpc.hpp"

#include <filesystem>
#include <mutex>
#include <thread>

namespace astral::editor_core {

EditorSession::EditorSession() : rpc_state_(std::make_shared<detail::RpcSessionState>()) {
    rpc_state_->session = this;
    rpc_state_->owner_thread = std::this_thread::get_id();
    world::register_core_components(registry_);
    {
        world::World seed_world;
        world_id_cursor_ = seed_world.id();
    }
    (void)create_document("Untitled");
}

EditorSession::~EditorSession() {
    if (rpc_state_) {
        std::scoped_lock lock(rpc_state_->mutex);
        rpc_state_->session = nullptr;
    }
    pie_.stop();
    documents_.clear();
}

world::WorldId EditorSession::next_unique_world_id() noexcept {
    while (true) {
        ++world_id_cursor_;
        if (world_id_cursor_ == 0U || world_id_cursor_ == 0xFFFFFFFEU) {
            world_id_cursor_ = 1U;
        }
        bool in_use = pie_.runtime_world() && pie_.runtime_world()->id() == world_id_cursor_;
        for (const auto& doc : documents_) {
            if (doc && doc->world().id() == world_id_cursor_) {
                in_use = true;
                break;
            }
        }
        if (!in_use) {
            return world_id_cursor_;
        }
    }
}

size_t EditorSession::create_document(std::string name) {
    documents_.push_back(
        std::make_unique<EditorDocument>(registry_, std::move(name), next_unique_world_id()));
    const size_t idx = documents_.size() - 1U;
    if (!pie_.is_active()) {
        active_index_ = idx;
    }
    return idx;
}

core::Result<size_t> EditorSession::open_document(std::string_view path) {
    if (pie_.is_active()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot open document while PiE is active");
    }
    std::string doc_name = std::filesystem::path(path).stem().string();
    if (doc_name.empty()) {
        doc_name = "Scene";
    }
    auto doc = std::make_unique<EditorDocument>(registry_, std::move(doc_name));
    if (auto r = doc->load_from_file(path, next_unique_world_id()); !r) {
        return r.error();
    }
    documents_.push_back(std::move(doc));
    active_index_ = documents_.size() - 1U;
    return active_index_;
}

core::Result<size_t> EditorSession::open_document_from_json(const core::JsonValue& doc_json,
                                                            std::string name) {
    if (pie_.is_active()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot open document while PiE is active");
    }
    if (name.empty()) {
        name = "Opened";
    }
    auto doc = std::make_unique<EditorDocument>(registry_, std::move(name));
    if (auto r = doc->load_from_json(doc_json, next_unique_world_id()); !r) {
        return r.error();
    }
    documents_.push_back(std::move(doc));
    active_index_ = documents_.size() - 1U;
    return active_index_;
}

bool EditorSession::close_document(size_t index) {
    if (index >= documents_.size()) {
        return false;
    }
    if (index == active_index_ && pie_.is_active()) {
        pie_.stop();
    }
    documents_.erase(documents_.begin() + static_cast<ptrdiff_t>(index));
    if (documents_.empty()) {
        active_index_ = 0U;
    } else if (index < active_index_) {
        --active_index_;
    } else if (active_index_ >= documents_.size()) {
        active_index_ = documents_.size() - 1U;
    }
    return true;
}

bool EditorSession::set_active_document(size_t index) noexcept {
    if (pie_.is_active() || index >= documents_.size()) {
        return false;
    }
    active_index_ = index;
    return true;
}

EditorDocument* EditorSession::active_document() noexcept {
    return active_index_ < documents_.size() ? documents_[active_index_].get() : nullptr;
}

const EditorDocument* EditorSession::active_document() const noexcept {
    return active_index_ < documents_.size() ? documents_[active_index_].get() : nullptr;
}

EditorDocument* EditorSession::document_at(size_t index) noexcept {
    return index < documents_.size() ? documents_[index].get() : nullptr;
}

const EditorDocument* EditorSession::document_at(size_t index) const noexcept {
    return index < documents_.size() ? documents_[index].get() : nullptr;
}

world::World* EditorSession::active_world() noexcept {
    if (pie_.is_active() && pie_.runtime_world()) {
        return pie_.runtime_world();
    }
    EditorDocument* doc = active_document();
    return doc ? &doc->world() : nullptr;
}

const world::World* EditorSession::active_world() const noexcept {
    if (pie_.is_active() && pie_.runtime_world()) {
        return pie_.runtime_world();
    }
    const EditorDocument* doc = active_document();
    return doc ? &doc->world() : nullptr;
}

void EditorSession::register_rpc_methods(agent_control::CommandRegistry& rpc_registry) {
    auto recorded = detail::register_editor_rpc_methods(rpc_registry, rpc_state_);
    for (RpcBinding& binding : rpc_bindings_) {
        if (binding.registry == &rpc_registry) {
            binding.methods = std::move(recorded);
            return;
        }
    }
    rpc_bindings_.push_back(RpcBinding{&rpc_registry, std::move(recorded)});
}

void EditorSession::unregister_rpc_methods(agent_control::CommandRegistry& rpc_registry) {
    for (auto it = rpc_bindings_.begin(); it != rpc_bindings_.end(); ++it) {
        if (it->registry == &rpc_registry) {
            detail::unregister_editor_rpc_methods(rpc_registry, it->methods);
            rpc_bindings_.erase(it);
            return;
        }
    }
}

} // namespace astral::editor_core
