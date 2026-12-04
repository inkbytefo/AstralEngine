#include "editor_internal.hpp"

#include <algorithm>
#include <cstdio>

namespace astral::editor::detail {

void apply_editor_style() noexcept {
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 4.0f;
    style.FrameRounding = 3.0f;
    style.GrabRounding = 3.0f;
    style.TabRounding = 3.0f;
    style.WindowBorderSize = 1.0f;
    style.FramePadding = ImVec2(6.0f, 3.0f);
    style.ItemSpacing = ImVec2(6.0f, 4.0f);
    ImVec4* c = style.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.11f, 0.12f, 0.14f, 1.0f);
    c[ImGuiCol_TitleBg] = ImVec4(0.08f, 0.09f, 0.11f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.15f, 0.22f, 0.34f, 1.0f);
    c[ImGuiCol_Header] = ImVec4(0.20f, 0.32f, 0.48f, 0.70f);
    c[ImGuiCol_HeaderHovered] = ImVec4(0.26f, 0.44f, 0.68f, 0.85f);
    c[ImGuiCol_HeaderActive] = ImVec4(0.22f, 0.50f, 0.82f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.20f, 0.24f, 0.30f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.28f, 0.38f, 0.54f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.20f, 0.46f, 0.76f, 1.0f);
}

void position_default_panels(float dw, float dh) {
    const float menu_h = ImGui::GetFrameHeight();
    const float body_h = std::max(dh - menu_h, 200.0f);
    const float top_h = std::max(body_h * 0.68f, 120.0f);
    const float bot_h = std::max(body_h - top_h, 80.0f);
    const float left_w = std::clamp(dw * 0.20f, 140.0f, 280.0f);
    const float right_w = std::clamp(dw * 0.26f, 180.0f, 360.0f);
    const float center_w = std::max(dw - left_w - right_w, 160.0f);

    ImGui::SetNextWindowPos(ImVec2(0.0f, menu_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(left_w, top_h), ImGuiCond_FirstUseEver);
    ImGui::Begin("Hierarchy");
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(left_w, menu_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(center_w, top_h), ImGuiCond_FirstUseEver);
    ImGui::Begin("Viewport");
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(left_w + center_w, menu_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(right_w, top_h), ImGuiCond_FirstUseEver);
    ImGui::Begin("Inspector");
    ImGui::End();

    const float third_w = dw / 3.0f;
    ImGui::SetNextWindowPos(ImVec2(0.0f, menu_h + top_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(third_w, bot_h), ImGuiCond_FirstUseEver);
    ImGui::Begin("Asset Browser");
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(third_w, menu_h + top_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(third_w, bot_h), ImGuiCond_FirstUseEver);
    ImGui::Begin("RenderGraph");
    ImGui::End();

    ImGui::SetNextWindowPos(ImVec2(third_w * 2.0f, menu_h + top_h), ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize(ImVec2(dw - third_w * 2.0f, bot_h), ImGuiCond_FirstUseEver);
    ImGui::Begin("Console");
    ImGui::End();
}

namespace {

void draw_file_and_edit_menus(editor_core::EditorSession& session, EditorConsoleSink& console) {
    auto* doc = session.active_document();
    const bool in_pie = session.pie().is_active();
    if (ImGui::BeginMenu("File")) {
        if (ImGui::MenuItem("New Scene", nullptr, false, !in_pie)) {
            const size_t idx = session.create_document("Untitled");
            session.set_active_document(idx);
        }
        if (ImGui::MenuItem("Save", "Ctrl+S", false,
                            !in_pie && doc != nullptr && !doc->file_path().empty())) {
            if (auto r = doc->save_to_file(doc->file_path()); !r) {
                console.write(core::LogLevel::Error, "Editor", r.error().message);
            } else {
                console.write(core::LogLevel::Info, "Editor", "Scene saved");
            }
        }
        ImGui::EndMenu();
    }
    if (ImGui::BeginMenu("Edit")) {
        const bool can_undo = !in_pie && doc && doc->commands().can_undo();
        const bool can_redo = !in_pie && doc && doc->commands().can_redo();
        if (ImGui::MenuItem("Undo", "Ctrl+Z", false, can_undo)) {
            (void)doc->undo();
        }
        if (ImGui::MenuItem("Redo", "Ctrl+Y", false, can_redo)) {
            (void)doc->redo();
        }
        ImGui::EndMenu();
    }
}

void draw_gizmo_and_pie_toolbar(editor_core::EditorSession& session, UiInteractionState& ui) {
    auto* doc = session.active_document();
    const auto pie_state = session.pie().state();
    if (doc != nullptr) {
        const auto mode = doc->gizmo_mode();
        if (ImGui::RadioButton("Move", mode == editor_core::GizmoMode::Translate)) {
            doc->set_gizmo_mode(editor_core::GizmoMode::Translate);
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("Rotate", mode == editor_core::GizmoMode::Rotate)) {
            doc->set_gizmo_mode(editor_core::GizmoMode::Rotate);
        }
        ImGui::SameLine();
        if (ImGui::RadioButton("Scale", mode == editor_core::GizmoMode::Scale)) {
            doc->set_gizmo_mode(editor_core::GizmoMode::Scale);
        }
        ImGui::SameLine();
        const bool local = doc->gizmo_space() == editor_core::GizmoSpace::Local;
        if (ImGui::SmallButton(local ? "Local" : "World")) {
            doc->set_gizmo_space(local ? editor_core::GizmoSpace::World
                                       : editor_core::GizmoSpace::Local);
        }
    }

    ImGui::SameLine(0.0f, 18.0f);
    if (pie_state == editor_core::PieState::Edit) {
        if (ImGui::SmallButton("Play")) {
            ui.pending_pie_start = true;
        }
    } else {
        if (pie_state == editor_core::PieState::Playing) {
            if (ImGui::SmallButton("Pause")) {
                ui.pending_pie_pause = true;
            }
        } else {
            if (ImGui::SmallButton("Resume")) {
                ui.pending_pie_resume = true;
            }
            ImGui::SameLine();
            if (ImGui::SmallButton("Step")) {
                ui.pending_pie_step = true;
            }
        }
        ImGui::SameLine();
        if (ImGui::SmallButton("Stop")) {
            ui.pending_pie_stop = true;
        }
        ImGui::SameLine();
        ImGui::TextColored(ImVec4(0.35f, 0.92f, 0.45f, 1.0f), "[PiE %s #%llu]",
                           pie_state == editor_core::PieState::Playing ? "PLAY" : "PAUSED",
                           static_cast<unsigned long long>(session.pie().step_count()));
    }
}

} // namespace

void draw_main_menu_and_toolbar(editor_core::EditorSession& session, EditorPanelFlags& panels,
                                UiInteractionState& ui, EditorConsoleSink& console) {
    if (ImGui::BeginMainMenuBar()) {
        draw_file_and_edit_menus(session, console);
        if (ImGui::BeginMenu("View")) {
            ImGui::MenuItem("Viewport", nullptr, &panels.viewport);
            ImGui::MenuItem("Hierarchy", nullptr, &panels.hierarchy);
            ImGui::MenuItem("Inspector", nullptr, &panels.inspector);
            ImGui::MenuItem("Asset Browser", nullptr, &panels.asset_browser);
            ImGui::MenuItem("RenderGraph", nullptr, &panels.render_graph);
            ImGui::MenuItem("Console", nullptr, &panels.console);
            ImGui::EndMenu();
        }
        ImGui::Separator();
        draw_gizmo_and_pie_toolbar(session, ui);
        ImGui::EndMainMenuBar();
    }
}

void draw_viewport_panel(editor_core::EditorSession& session, ViewportCameraState& camera,
                         const platform::InputState& input, ImTextureID viewport_tex,
                         uint32_t tex_w, uint32_t tex_h, EditorPanelFlags& panels,
                         UiInteractionState& ui) {
    if (!panels.viewport) {
        ui.viewport_hovered = false;
        ui.viewport_focused = false;
        return;
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(2.0f, 2.0f));
    if (ImGui::Begin("Viewport", &panels.viewport)) {
        ui.viewport_hovered = ImGui::IsWindowHovered();
        ui.viewport_focused = ImGui::IsWindowFocused();

        const ImVec2 avail = ImGui::GetContentRegionAvail();
        const auto want_w = static_cast<uint32_t>(std::clamp(avail.x, 64.0f, 2048.0f));
        const auto want_h = static_cast<uint32_t>(std::clamp(avail.y, 64.0f, 2048.0f));
        ui.desired_viewport_w = want_w;
        ui.desired_viewport_h = want_h;

        if (viewport_tex != static_cast<ImTextureID>(0U) && tex_w > 0U && tex_h > 0U) {
            ImGui::Image(viewport_tex, ImVec2(std::max(avail.x, 64.0f), std::max(avail.y, 64.0f)));
        } else {
            const auto* w = session.active_world();
            ImGui::TextDisabled("Viewport (%ux%u, %u entities — GPU disabled)", want_w, want_h,
                                w ? w->entity_count() : 0U);
        }

        if (ui.viewport_hovered) {
            const math::Vec2 delta = input.mouse_delta();
            if (input.is_mouse_down(platform::MouseButton::Right)) {
                camera.orbit(-delta.x * 0.006f, delta.y * 0.006f);
            } else if (input.is_mouse_down(platform::MouseButton::Middle)) {
                const float scale = camera.distance * 0.002f;
                camera.pan(-delta.x * scale, delta.y * scale);
            }
            const float wy = input.mouse_wheel().y;
            if (wy != 0.0f) {
                camera.zoom(wy);
            }
        }
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

} // namespace astral::editor::detail
