#pragma once

#include "astral/app/engine_services.hpp"
#include "astral/core/log.hpp"
#include "astral/core/result.hpp"
#include "astral/editor/panel_types.hpp"
#include "astral/editor_core/editor_session.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace astral::editor {

struct EditorAppConfig {
    std::string project_root;
    std::string initial_scene_path;
    std::string shader_dir;
    bool enable_docking = true;
    uint32_t viewport_width = 640U;
    uint32_t viewport_height = 360U;
    bool create_default_scene = true;
};

// Isolated Layer 4 Desktop/Headless Editor Shell hosting editor_core, PbrRenderer viewport,
// generic InspectorDom UI, Hierarchy, Asset Browser, RenderGraph viewer, and PiE controls
// (ADR-013). Zero Dear ImGui types appear in this public header.
class EditorApp final : public app::IGame {
public:
    explicit EditorApp(EditorAppConfig config = {});
    ~EditorApp() override;

    EditorApp(const EditorApp&) = delete;
    EditorApp& operator=(const EditorApp&) = delete;

    void on_init(app::EngineServices& services) override;
    void on_fixed_update(app::EngineServices& services, double fixed_dt) override;
    void on_update(app::EngineServices& services, double dt) override;
    void on_render(app::EngineServices& services, render::RenderGraph& graph,
                   rhi::TextureHandle backbuffer) override;
    void on_shutdown(app::EngineServices& services) override;

    [[nodiscard]] editor_core::EditorSession& session() noexcept;
    [[nodiscard]] const editor_core::EditorSession& session() const noexcept;

    [[nodiscard]] EditorPanelFlags& panel_flags() noexcept;
    [[nodiscard]] const EditorPanelFlags& panel_flags() const noexcept;

    [[nodiscard]] ViewportCameraState& camera() noexcept;
    [[nodiscard]] const ViewportCameraState& camera() const noexcept;

    [[nodiscard]] uint32_t viewport_width() const noexcept;
    [[nodiscard]] uint32_t viewport_height() const noexcept;
    [[nodiscard]] bool is_gpu_ready() const noexcept;
    [[nodiscard]] uint64_t last_imgui_vertex_count() const noexcept;
    [[nodiscard]] uint64_t last_imgui_draw_calls() const noexcept;
    [[nodiscard]] const RenderGraphSnapshot& last_rg_snapshot() const noexcept;
    [[nodiscard]] std::span<const AssetBrowserEntry> asset_entries() const noexcept;
    [[nodiscard]] std::span<const ConsoleEntry> console_entries() const noexcept;

    void push_console_log(core::LogLevel level, std::string_view category,
                          std::string_view message);
    void clear_console() noexcept;
    void refresh_asset_browser();
    [[nodiscard]] core::Result<void> load_scene_file(std::string_view path);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::editor
