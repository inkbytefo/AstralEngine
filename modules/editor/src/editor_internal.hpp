#pragma once

#include "astral/assets/vfs.hpp"
#include "astral/core/log.hpp"
#include "astral/core/result.hpp"
#include "astral/editor/editor_app.hpp"
#include "astral/editor_core/editor_session.hpp"
#include "astral/editor_core/inspector_dom.hpp"
#include "astral/platform/input.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/render/render_scene.hpp"
#include "astral/rhi/device.hpp"
#include "astral/shader/compiler.hpp"
#include "astral/world/entity.hpp"

#include <array>
#include <atomic>
#include <cstdint>
#include <imgui.h>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace astral::editor::detail {

// RAII context switch so multiple EditorApp instances never stomp each other's ImGuiContext.
class ScopedImGuiContext {
public:
    explicit ScopedImGuiContext(ImGuiContext* ctx) noexcept
        : prev_(ImGui::GetCurrentContext()), active_(ctx) {
        if (active_) {
            ImGui::SetCurrentContext(active_);
        }
    }
    ~ScopedImGuiContext() noexcept {
        if (prev_ != active_) {
            ImGui::SetCurrentContext(prev_);
        } else {
            ImGui::SetCurrentContext(nullptr);
        }
    }

    ScopedImGuiContext(const ScopedImGuiContext&) = delete;
    ScopedImGuiContext& operator=(const ScopedImGuiContext&) = delete;

private:
    ImGuiContext* prev_ = nullptr;
    ImGuiContext* active_ = nullptr;
};

[[nodiscard]] constexpr ImTextureID encode_bindless_texture(uint32_t bindless_idx) noexcept {
    if (bindless_idx == rhi::kInvalidBindlessIndex) {
        return static_cast<ImTextureID>(0U);
    }
    return static_cast<ImTextureID>(static_cast<uint64_t>(bindless_idx) + 1U);
}

[[nodiscard]] constexpr uint32_t decode_bindless_texture(ImTextureID tex_id) noexcept {
    const auto raw = static_cast<uint64_t>(tex_id);
    return raw == 0U ? rhi::kInvalidBindlessIndex : static_cast<uint32_t>(raw - 1U);
}

// Pure Astral::Rhi + RenderGraph Dear ImGui renderer (zero Vulkan/SDL3 vendor backends — ADR-013).
class ImGuiRhiRenderer {
public:
    ImGuiRhiRenderer() = default;
    ~ImGuiRhiRenderer() { shutdown(); }

    ImGuiRhiRenderer(const ImGuiRhiRenderer&) = delete;
    ImGuiRhiRenderer& operator=(const ImGuiRhiRenderer&) = delete;

    [[nodiscard]] core::Result<void> init(rhi::IDevice& device, shader::ShaderCompiler& compiler,
                                          std::string_view shader_dir);
    void shutdown() noexcept;
    [[nodiscard]] bool is_initialized() const noexcept { return initialized_; }

    // Records "ImGuiPass" into `graph`. `sampled_viewport` (if valid) is read as ShaderRead
    // (imported with Undefined -> ShaderReadOnly to chain after PbrRenderer::render_frame).
    [[nodiscard]] core::Result<render::RGTextureHandle>
    record_pass(render::RenderGraph& graph, const ImDrawData* draw_data,
                rhi::TextureHandle color_target, uint32_t target_width, uint32_t target_height,
                rhi::Format target_format, rhi::BarrierLayout target_initial_layout,
                rhi::BarrierLayout target_final_layout, rhi::TextureHandle sampled_viewport);

    [[nodiscard]] uint64_t last_vertex_count() const noexcept { return last_vertices_; }
    [[nodiscard]] uint64_t last_draw_calls() const noexcept { return last_draw_calls_; }

private:
    struct FrameBuffers {
        rhi::BufferHandle vertex_buffer{};
        rhi::BufferHandle index_buffer{};
        uint64_t vertex_capacity = 0U;
        uint64_t index_capacity = 0U;
    };

    [[nodiscard]] core::Result<rhi::PipelineHandle> get_or_create_pipeline(rhi::Format fmt);
    [[nodiscard]] core::Result<void> ensure_frame_buffers(uint32_t slot, uint64_t vtx_bytes,
                                                          uint64_t idx_bytes);

    rhi::IDevice* device_ = nullptr;
    std::vector<uint32_t> vs_spirv_;
    std::vector<uint32_t> fs_spirv_;
    rhi::TextureHandle font_texture_{};
    rhi::SamplerHandle font_sampler_{};
    std::unordered_map<uint8_t, rhi::PipelineHandle> pipelines_;
    std::array<FrameBuffers, rhi::kFramesInFlight> frame_bufs_{};
    uint32_t frame_cursor_ = 0U;
    uint64_t last_vertices_ = 0U;
    uint64_t last_draw_calls_ = 0U;
    bool initialized_ = false;
};

// Bridges platform::InputState into ImGuiIO without SDL3.
class ImGuiInputBridge {
public:
    void feed(const platform::InputState& input, double dt, uint32_t width, uint32_t height,
              bool has_window);

private:
    std::array<bool, platform::InputState::kKeyCount> prev_keys_{};
    std::array<bool, platform::InputState::kMouseCount> prev_mouse_{};
};

// Synchronizes active ECS World (Authoring or PiE runtime) into RenderScene proxies.
class EditorSceneSync {
public:
    EditorSceneSync() = default;
    ~EditorSceneSync() { shutdown(); }

    [[nodiscard]] core::Result<void> init(rhi::IDevice& device);
    void shutdown() noexcept;
    void sync_world(world::World& world, std::span<const world::Entity> selection);

    [[nodiscard]] render::RenderScene* scene() noexcept { return scene_.get(); }
    [[nodiscard]] const render::RenderScene* scene() const noexcept { return scene_.get(); }

private:
    std::unique_ptr<render::RenderScene> scene_;
    render::MeshProxyHandle cube_mesh_{};
    render::MeshProxyHandle plane_mesh_{};
    render::MaterialProxyHandle default_mat_{};
    render::MaterialProxyHandle selected_mat_{};
    render::MaterialProxyHandle floor_mat_{};
    std::vector<render::RenderObjectHandle> active_objects_;
    bool lights_initialized_ = false;
};

// Thread-safe log sink forwarding core::Logger entries into the Editor Console ring buffer.
class EditorConsoleSink final : public core::ILogSink {
public:
    static constexpr size_t kMaxEntries = 512U;

    void write(core::LogLevel level, std::string_view category, std::string_view message) override;
    void set_frame_index(uint64_t frame) noexcept {
        frame_index_.store(frame, std::memory_order_relaxed);
    }
    void clear() noexcept;
    void copy_to(std::vector<ConsoleEntry>& out) const;

private:
    mutable std::mutex mutex_;
    std::vector<ConsoleEntry> entries_;
    std::atomic<uint64_t> frame_index_{0U};
};

struct UiInteractionState {
    uint32_t desired_viewport_w = 640U;
    uint32_t desired_viewport_h = 360U;
    bool viewport_hovered = false;
    bool viewport_focused = false;
    bool dock_layout_initialized = false;
    bool pending_pie_start = false;
    bool pending_pie_stop = false;
    bool pending_pie_pause = false;
    bool pending_pie_resume = false;
    bool pending_pie_step = false;
    std::string pending_open_scene;
    std::string asset_filter;
    std::string inspector_error;
    core::LogLevel console_min_level = core::LogLevel::Info;
    editor_core::InspectorDom cached_dom{};
};

void apply_editor_style() noexcept;
void position_default_panels(float display_w, float display_h);
void draw_main_menu_and_toolbar(editor_core::EditorSession& session, EditorPanelFlags& panels,
                                UiInteractionState& ui, EditorConsoleSink& console);
void draw_viewport_panel(editor_core::EditorSession& session, ViewportCameraState& camera,
                         const platform::InputState& input, ImTextureID viewport_tex,
                         uint32_t tex_w, uint32_t tex_h, EditorPanelFlags& panels,
                         UiInteractionState& ui);
void draw_hierarchy_panel(editor_core::EditorSession& session, EditorPanelFlags& panels,
                          UiInteractionState& ui);
void draw_inspector_panel(editor_core::EditorSession& session, EditorPanelFlags& panels,
                          UiInteractionState& ui);
void draw_asset_browser_panel(std::span<const AssetBrowserEntry> entries, bool& want_refresh,
                              EditorPanelFlags& panels, UiInteractionState& ui);
void draw_render_graph_panel(const RenderGraphSnapshot& rg, EditorPanelFlags& panels);
void draw_console_panel(std::span<const ConsoleEntry> entries, bool& want_clear,
                        EditorPanelFlags& panels, UiInteractionState& ui);

void populate_default_editor_scene(editor_core::EditorDocument& doc);
void scan_asset_directory(const assets::Vfs& vfs, const std::string& project_root,
                          std::vector<AssetBrowserEntry>& out_entries);

} // namespace astral::editor::detail
