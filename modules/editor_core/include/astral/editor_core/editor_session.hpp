#pragma once

#include "astral/agent_control/registry.hpp"
#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/editor_core/editor_document.hpp"
#include "astral/editor_core/pie_controller.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace astral::editor_core {

namespace detail {
struct RpcSessionState;
}

// Multi-document GPU-free Editor Session owning TypeRegistry, open documents, PiE controller,
// and downward agent_control editor.* JSON-RPC / MCP bindings (ADR-013).
class EditorSession {
public:
    EditorSession();
    ~EditorSession();

    EditorSession(const EditorSession&) = delete;
    EditorSession& operator=(const EditorSession&) = delete;

    [[nodiscard]] core::TypeRegistry& registry() noexcept { return registry_; }
    [[nodiscard]] const core::TypeRegistry& registry() const noexcept { return registry_; }

    [[nodiscard]] size_t create_document(std::string name = "Untitled");
    [[nodiscard]] core::Result<size_t> open_document(std::string_view path);
    [[nodiscard]] core::Result<size_t> open_document_from_json(const core::JsonValue& doc_json,
                                                               std::string name = "Opened");
    bool close_document(size_t index);
    bool set_active_document(size_t index) noexcept;

    [[nodiscard]] size_t document_count() const noexcept { return documents_.size(); }
    [[nodiscard]] size_t active_document_index() const noexcept { return active_index_; }
    [[nodiscard]] EditorDocument* active_document() noexcept;
    [[nodiscard]] const EditorDocument* active_document() const noexcept;
    [[nodiscard]] EditorDocument* document_at(size_t index) noexcept;
    [[nodiscard]] const EditorDocument* document_at(size_t index) const noexcept;

    [[nodiscard]] world::World* active_world() noexcept;
    [[nodiscard]] const world::World* active_world() const noexcept;

    [[nodiscard]] PieController& pie() noexcept { return pie_; }
    [[nodiscard]] const PieController& pie() const noexcept { return pie_; }
    [[nodiscard]] world::WorldId next_unique_world_id() noexcept;

    void register_rpc_methods(agent_control::CommandRegistry& rpc_registry);
    void unregister_rpc_methods(agent_control::CommandRegistry& rpc_registry);

private:
    struct RpcBinding {
        agent_control::CommandRegistry* registry = nullptr;
        std::vector<std::pair<std::string, uint64_t>> methods;
    };

    core::TypeRegistry registry_;
    std::vector<std::unique_ptr<EditorDocument>> documents_;
    size_t active_index_ = 0U;
    PieController pie_;
    std::shared_ptr<detail::RpcSessionState> rpc_state_;
    std::vector<RpcBinding> rpc_bindings_;
    world::WorldId world_id_cursor_ = 0U;
};

} // namespace astral::editor_core
