#include "astral/world/components.hpp"

#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>
#include <span>
#include <string>
#include <vector>

namespace astral::editor::detail {

namespace {

[[nodiscard]] bool is_entity_selected(std::span<const world::Entity> selection,
                                      world::Entity entity) noexcept {
    return std::find(selection.begin(), selection.end(), entity) != selection.end();
}

[[nodiscard]] std::string format_entity_label(const world::World& world, world::Entity entity) {
    char buf[96]{};
    if (const auto* nm = world.get<world::Name>(entity); nm && !nm->value.empty()) {
        std::snprintf(buf, sizeof(buf), "%s##ent_%u_%u", nm->value.c_str(), entity.index,
                      entity.generation);
    } else {
        std::snprintf(buf, sizeof(buf), "Entity #%u##ent_%u_%u", entity.index, entity.index,
                      entity.generation);
    }
    return std::string(buf);
}

void draw_entity_node(const world::World& world, world::Entity entity,
                      editor_core::EditorDocument* doc, bool read_only, uint32_t depth) {
    if (depth > 32U || !world.is_alive(entity)) {
        return;
    }
    const auto* children = world.get<world::Children>(entity);
    const bool has_children = children && !children->list.empty();

    ImGuiTreeNodeFlags flags =
        ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth |
        (has_children ? ImGuiTreeNodeFlags_DefaultOpen : ImGuiTreeNodeFlags_Leaf);
    if (doc && is_entity_selected(doc->selection(), entity)) {
        flags |= ImGuiTreeNodeFlags_Selected;
    }

    const std::string label = format_entity_label(world, entity);
    const bool open = ImGui::TreeNodeEx(label.c_str(), flags);
    if (!read_only && doc && ImGui::IsItemClicked()) {
        doc->select(std::span(&entity, 1U));
    }

    if (open) {
        if (has_children) {
            for (const world::Entity child : children->list) {
                draw_entity_node(world, child, doc, read_only, depth + 1U);
            }
        }
        ImGui::TreePop();
    }
}

} // namespace

void draw_hierarchy_panel(editor_core::EditorSession& session, EditorPanelFlags& panels,
                          UiInteractionState& ui) {
    if (!panels.hierarchy) {
        return;
    }
    if (ImGui::Begin("Hierarchy", &panels.hierarchy)) {
        const bool in_pie = session.pie().is_active();
        auto* doc = session.active_document();
        const world::World* world = session.active_world();
        if (!world) {
            ImGui::TextDisabled("No active scene document.");
            ImGui::End();
            return;
        }

        if (in_pie) {
            ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.30f, 1.0f), "Runtime World (PiE read-only)");
        } else if (doc) {
            if (ImGui::SmallButton("+ Spawn")) {
                auto e = doc->spawn_entity("Entity");
                if (e) {
                    const world::Entity ent = e.value();
                    (void)doc->add_component(ent, "LocalTransform");
                    doc->select(std::span(&ent, 1U));
                }
            }
            ImGui::SameLine();
            const bool has_sel = !doc->selection().empty();
            ImGui::BeginDisabled(!has_sel);
            if (ImGui::SmallButton("Delete") && has_sel) {
                const world::Entity target = doc->selection().front();
                if (auto dr = doc->delete_entity(target); !dr) {
                    ui.inspector_error = dr.error().message;
                }
            }
            ImGui::EndDisabled();
        }

        ImGui::Separator();
        const std::vector<world::Entity> all = world->all_entities();
        for (const world::Entity e : all) {
            if (!world->has<world::ChildOf>(e)) {
                draw_entity_node(*world, e, doc, in_pie, 0U);
            }
        }
    }
    ImGui::End();
}

} // namespace astral::editor::detail
