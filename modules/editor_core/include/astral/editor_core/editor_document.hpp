#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/core/visitor.hpp"
#include "astral/editor_core/command_stack.hpp"
#include "astral/editor_core/inspector_dom.hpp"
#include "astral/editor_core/types.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace astral::editor_core {

// Isolated GPU-free authoring document owning an ECS World, selection set, undo stack,
// InspectorDom cache, and revision-based dirty tracking (ADR-013).
class EditorDocument {
public:
    EditorDocument(const core::TypeRegistry& registry, std::string name = "Untitled",
                   world::WorldId explicit_world_id = 0U);
    ~EditorDocument();

    EditorDocument(const EditorDocument&) = delete;
    EditorDocument& operator=(const EditorDocument&) = delete;

    [[nodiscard]] std::string_view name() const noexcept { return name_; }
    void set_name(std::string name) { name_ = std::move(name); }
    [[nodiscard]] std::string_view file_path() const noexcept { return file_path_; }

    [[nodiscard]] world::World& world() noexcept { return *authoring_world_; }
    [[nodiscard]] const world::World& world() const noexcept { return *authoring_world_; }
    [[nodiscard]] const core::TypeRegistry& registry() const noexcept { return registry_; }
    [[nodiscard]] CommandStack& commands() noexcept { return commands_; }
    [[nodiscard]] const CommandStack& commands() const noexcept { return commands_; }

    // Selection & Gizmo state
    void select(std::span<const world::Entity> entities);
    void clear_selection() noexcept;
    void prune_dead_selection();
    [[nodiscard]] std::span<const world::Entity> selection() const noexcept { return selection_; }

    [[nodiscard]] GizmoMode gizmo_mode() const noexcept { return gizmo_mode_; }
    void set_gizmo_mode(GizmoMode mode) noexcept { gizmo_mode_ = mode; }
    [[nodiscard]] GizmoSpace gizmo_space() const noexcept { return gizmo_space_; }
    void set_gizmo_space(GizmoSpace space) noexcept { gizmo_space_ = space; }

    // Transactional authoring helpers
    [[nodiscard]] core::Result<world::Entity> spawn_entity(std::string name = "Entity",
                                                           world::Entity parent = {});
    [[nodiscard]] core::Result<void> delete_entity(world::Entity entity);
    [[nodiscard]] core::Result<void> add_component(world::Entity entity, std::string component_name,
                                                   core::JsonValue initial_json = {});
    [[nodiscard]] core::Result<void> remove_component(world::Entity entity,
                                                      std::string component_name);
    [[nodiscard]] core::Result<void> set_property(world::Entity entity, std::string component_name,
                                                  std::string field_path, core::JsonValue new_value,
                                                  uint64_t merge_key = 0U);
    [[nodiscard]] core::Result<void> set_property_on_selection(std::string component_name,
                                                               std::string field_path,
                                                               core::JsonValue new_value,
                                                               uint64_t merge_key = 0U);
    [[nodiscard]] core::Result<void> reparent(world::Entity child, world::Entity new_parent);

    void begin_transaction(std::string label);
    [[nodiscard]] core::Result<void> commit_transaction();
    [[nodiscard]] core::Result<void> rollback_transaction();
    [[nodiscard]] core::Result<void> undo();
    [[nodiscard]] core::Result<void> redo();

    // Dirty tracking, RFC 6902 diffing, and serialization
    [[nodiscard]] bool is_dirty() const noexcept;
    [[nodiscard]] core::Result<void> mark_saved();
    [[nodiscard]] core::Result<core::JsonValue> save_to_json();
    [[nodiscard]] core::Result<void> save_to_file(std::string_view path);
    [[nodiscard]] core::Result<void> load_from_json(const core::JsonValue& doc,
                                                    world::WorldId explicit_world_id = 0U);
    [[nodiscard]] core::Result<void> load_from_file(std::string_view path,
                                                    world::WorldId explicit_world_id = 0U);
    [[nodiscard]] core::Result<core::JsonValue> diff_since_save() const;

    // Toolkit-agnostic property inspector virtual DOM
    [[nodiscard]] InspectorDom build_inspector() const;
    [[nodiscard]] std::vector<PropertyPatch> refresh_inspector(InspectorDom& out_dom);

private:
    std::string name_;
    std::string file_path_;
    const core::TypeRegistry& registry_;
    std::unique_ptr<world::World> authoring_world_;
    CommandStack commands_;
    std::vector<world::Entity> selection_;
    GizmoMode gizmo_mode_ = GizmoMode::Translate;
    GizmoSpace gizmo_space_ = GizmoSpace::Local;
    uint64_t saved_revision_ = 0U;
    core::JsonValue saved_snapshot_json_;
    InspectorDom cached_dom_;
    bool has_cached_dom_ = false;
};

} // namespace astral::editor_core
