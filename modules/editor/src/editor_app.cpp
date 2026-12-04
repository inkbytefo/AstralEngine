#include "astral/editor/editor_app.hpp"

#include "astral/agent_control/registry.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/world/components.hpp"

#include "editor_internal.hpp"

#include <algorithm>
#include <filesystem>
#include <mutex>
#include <utility>

namespace astral::editor {

namespace {

struct GpuResources {
    rhi::IDevice* rhi = nullptr;
    std::unique_ptr<render::PbrRenderer> pbr;
    detail::EditorSceneSync scene_sync;
    detail::ImGuiRhiRenderer imgui_rhi;
    rhi::TextureHandle viewport_tex{};
    uint32_t viewport_w = 0U;
    uint32_t viewport_h = 0U;
    rhi::TextureHandle headless_ui_tex{};
    uint32_t headless_ui_w = 0U;
    uint32_t headless_ui_h = 0U;
    render::PbrRenderSettings pbr_settings{};
    bool ready = false;
};

struct UiRpcState {
    std::mutex mutex;
    bool alive = true;
    EditorPanelFlags panels{};
    uint32_t viewport_w = 0U;
    uint32_t viewport_h = 0U;
    bool viewport_hovered = false;
    bool viewport_focused = false;
    bool gpu_ready = false;
    uint64_t imgui_vertices = 0U;
    uint64_t imgui_draw_calls = 0U;
    uint32_t rg_executed_passes = 0U;
    uint32_t rg_total_passes = 0U;
};

[[nodiscard]] core::Result<rhi::TextureHandle> recreate_color_target(rhi::IDevice& dev,
                                                                     rhi::TextureHandle& existing,
                                                                     uint32_t w, uint32_t h,
                                                                     std::string debug_name) {
    rhi::TextureDesc td{};
    td.width = std::max(w, 1U);
    td.height = std::max(h, 1U);
    td.format = rhi::Format::RGBA8Unorm;
    td.usage = rhi::TextureUsage::ColorAttachment | rhi::TextureUsage::Sampled |
               rhi::TextureUsage::TransferSrc;
    td.debug_name = std::move(debug_name);
    auto tex = dev.create_texture(td);
    if (!tex) {
        return tex.error();
    }
    if (existing.is_valid()) {
        // Resize is infrequent; drain in-flight GPU work before retiring the previous target
        // (in addition to IDevice's deferred destruction queue).
        dev.wait_idle();
        dev.destroy_texture(existing);
    }
    existing = tex.value();
    return existing;
}

} // namespace

struct EditorApp::Impl {
    EditorAppConfig config;
    editor_core::EditorSession session;
    EditorPanelFlags panels{};
    ViewportCameraState camera{};
    assets::Vfs vfs;
    std::vector<AssetBrowserEntry> assets;
    detail::EditorConsoleSink console_sink;
    std::vector<ConsoleEntry> console_snapshot;
    RenderGraphSnapshot last_rg_snapshot{};
    detail::ImGuiInputBridge input_bridge;
    detail::UiInteractionState ui{};
    ImGuiContext* imgui_ctx = nullptr;
    GpuResources gpu{};
    std::shared_ptr<UiRpcState> ui_rpc = std::make_shared<UiRpcState>();
    agent_control::CommandRegistry* bound_rpc = nullptr;
    uint64_t ui_state_rpc_id = 0U;
    core::Logger* bound_logger = nullptr;
    uint64_t last_imgui_vertices = 0U;
    uint64_t last_imgui_draw_calls = 0U;
    bool initialized = false;
    bool ui_frame_built = false;

    explicit Impl(EditorAppConfig cfg) : config(std::move(cfg)) {
        ui.desired_viewport_w = std::clamp(config.viewport_width, 64U, 2048U);
        ui.desired_viewport_h = std::clamp(config.viewport_height, 64U, 2048U);
    }

    ~Impl() { shutdown_all(); }

    void init_imgui();
    void init_gpu_stack(app::EngineServices& services);
    void register_ui_rpc(agent_control::CommandRegistry& reg);
    void sync_ui_rpc_snapshot();
    void process_pending_ui_actions();
    void build_imgui_frame(app::EngineServices& services, double dt);
    void shutdown_gpu() noexcept;
    void shutdown_all() noexcept;
};

void EditorApp::Impl::init_imgui() {
    if (imgui_ctx != nullptr) {
        return;
    }
    imgui_ctx = ImGui::CreateContext();
    detail::ScopedImGuiContext scope(imgui_ctx);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    if (config.enable_docking) {
        io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    }
    detail::apply_editor_style();
    io.Fonts->Build();
}

void EditorApp::Impl::init_gpu_stack(app::EngineServices& services) {
    rhi::IDevice* dev = services.rhi();
    shader::ShaderCompiler* compiler = services.shader_compiler();
    if (!dev || !compiler) {
        return;
    }
    gpu.rhi = dev;
    detail::ScopedImGuiContext scope(imgui_ctx);

    if (auto sr = gpu.scene_sync.init(*dev); !sr) {
        console_sink.write(core::LogLevel::Error, "Editor", sr.error().message);
        shutdown_gpu();
        return;
    }
    gpu.pbr = std::make_unique<render::PbrRenderer>(*dev, *compiler);
    if (auto pr = gpu.pbr->init(); !pr) {
        console_sink.write(core::LogLevel::Error, "Editor", pr.error().message);
        shutdown_gpu();
        return;
    }
    if (auto ir = gpu.imgui_rhi.init(*dev, *compiler, config.shader_dir); !ir) {
        console_sink.write(core::LogLevel::Error, "Editor", ir.error().message);
        shutdown_gpu();
        return;
    }
    const uint32_t vw = std::clamp(config.viewport_width, 64U, 2048U);
    const uint32_t vh = std::clamp(config.viewport_height, 64U, 2048U);
    if (auto vt = recreate_color_target(*dev, gpu.viewport_tex, vw, vh, "EditorViewportColor");
        !vt) {
        console_sink.write(core::LogLevel::Error, "Editor", vt.error().message);
        shutdown_gpu();
        return;
    }
    gpu.viewport_w = vw;
    gpu.viewport_h = vh;
    gpu.pbr_settings.enable_gtao = false;
    gpu.pbr_settings.enable_bloom = false;
    gpu.ready = true;
}

void EditorApp::Impl::register_ui_rpc(agent_control::CommandRegistry& reg) {
    agent_control::MethodSpec spec{};
    spec.name = "editor.ui_state";
    spec.description =
        "Return live Layer 4 editor UI panel flags, viewport size, and ImGui/RG stats";
    spec.main_thread = false;
    std::shared_ptr<UiRpcState> state = ui_rpc;
    ui_state_rpc_id = reg.register_method_with_id(
        std::move(spec),
        [state](const core::JsonValue&, const agent_control::RpcContext&)
            -> core::Result<core::JsonValue, agent_control::RpcError> {
            std::scoped_lock lock(state->mutex);
            if (!state->alive) {
                return agent_control::RpcError::make(agent_control::RpcErrorCode::kNotReady,
                                                     "Editor UI shut down");
            }
            core::JsonValue::Object po;
            po.emplace("viewport", core::JsonValue(state->panels.viewport));
            po.emplace("hierarchy", core::JsonValue(state->panels.hierarchy));
            po.emplace("inspector", core::JsonValue(state->panels.inspector));
            po.emplace("asset_browser", core::JsonValue(state->panels.asset_browser));
            po.emplace("render_graph", core::JsonValue(state->panels.render_graph));
            po.emplace("console", core::JsonValue(state->panels.console));

            core::JsonValue::Object o;
            o.emplace("panels", core::JsonValue(std::move(po)));
            o.emplace("viewport_width", core::JsonValue(state->viewport_w));
            o.emplace("viewport_height", core::JsonValue(state->viewport_h));
            o.emplace("viewport_hovered", core::JsonValue(state->viewport_hovered));
            o.emplace("viewport_focused", core::JsonValue(state->viewport_focused));
            o.emplace("gpu_ready", core::JsonValue(state->gpu_ready));
            o.emplace("imgui_vertices",
                      core::JsonValue(static_cast<int64_t>(state->imgui_vertices)));
            o.emplace("imgui_draw_calls",
                      core::JsonValue(static_cast<int64_t>(state->imgui_draw_calls)));
            o.emplace("rg_executed_passes", core::JsonValue(state->rg_executed_passes));
            o.emplace("rg_total_passes", core::JsonValue(state->rg_total_passes));
            return core::JsonValue(std::move(o));
        });
}

void EditorApp::Impl::sync_ui_rpc_snapshot() {
    std::scoped_lock lock(ui_rpc->mutex);
    ui_rpc->panels = panels;
    ui_rpc->viewport_w = gpu.ready ? gpu.viewport_w : ui.desired_viewport_w;
    ui_rpc->viewport_h = gpu.ready ? gpu.viewport_h : ui.desired_viewport_h;
    ui_rpc->viewport_hovered = ui.viewport_hovered;
    ui_rpc->viewport_focused = ui.viewport_focused;
    ui_rpc->gpu_ready = gpu.ready;
    ui_rpc->imgui_vertices = last_imgui_vertices;
    ui_rpc->imgui_draw_calls = last_imgui_draw_calls;
    ui_rpc->rg_executed_passes = last_rg_snapshot.executed_passes;
    ui_rpc->rg_total_passes = last_rg_snapshot.total_passes;
}

void EditorApp::Impl::process_pending_ui_actions() {
    if (!ui.pending_open_scene.empty()) {
        std::filesystem::path target(ui.pending_open_scene);
        if (target.is_relative() && !config.project_root.empty()) {
            target = std::filesystem::path(config.project_root) / target;
        }
        if (auto r = session.open_document(target.string()); !r) {
            console_sink.write(core::LogLevel::Error, "Editor", r.error().message);
        } else {
            session.set_active_document(r.value());
        }
        ui.pending_open_scene.clear();
    }
    if (ui.pending_pie_start) {
        ui.pending_pie_start = false;
        if (auto* doc = session.active_document()) {
            const world::WorldId rt_id = session.next_unique_world_id();
            if (auto r = session.pie().start(doc->world(), session.registry(), rt_id); !r) {
                console_sink.write(core::LogLevel::Error, "PiE", r.error().message);
            }
        }
    }
    if (ui.pending_pie_pause) {
        ui.pending_pie_pause = false;
        (void)session.pie().pause();
    }
    if (ui.pending_pie_resume) {
        ui.pending_pie_resume = false;
        (void)session.pie().resume();
    }
    if (ui.pending_pie_step) {
        ui.pending_pie_step = false;
        (void)session.pie().step(1.0 / 60.0, 1U);
    }
    if (ui.pending_pie_stop) {
        ui.pending_pie_stop = false;
        session.pie().stop();
    }
}

void EditorApp::Impl::build_imgui_frame(app::EngineServices& services, double dt) {
    if (!imgui_ctx) {
        return;
    }
    detail::ScopedImGuiContext scope(imgui_ctx);
    const uint32_t disp_w = services.render_width() > 0U ? services.render_width()
                                                         : std::max(config.viewport_width, 640U);
    const uint32_t disp_h = services.render_height() > 0U ? services.render_height()
                                                          : std::max(config.viewport_height, 360U);

    input_bridge.feed(services.input(), dt, disp_w, disp_h, services.window() != nullptr);
    ImGui::NewFrame();

    if (config.enable_docking) {
        (void)ImGui::DockSpaceOverViewport(0, ImGui::GetMainViewport(),
                                           ImGuiDockNodeFlags_PassthruCentralNode);
    }
    if (!ui.dock_layout_initialized) {
        detail::position_default_panels(static_cast<float>(disp_w), static_cast<float>(disp_h));
        ui.dock_layout_initialized = true;
    }

    detail::draw_main_menu_and_toolbar(session, panels, ui, console_sink);

    ImTextureID vp_tex_id = static_cast<ImTextureID>(0U);
    if (gpu.ready && gpu.rhi && gpu.viewport_tex.is_valid()) {
        vp_tex_id =
            detail::encode_bindless_texture(gpu.rhi->texture_bindless_index(gpu.viewport_tex));
    }
    detail::draw_viewport_panel(session, camera, services.input(), vp_tex_id, gpu.viewport_w,
                                gpu.viewport_h, panels, ui);
    detail::draw_hierarchy_panel(session, panels, ui);
    detail::draw_inspector_panel(session, panels, ui);

    bool want_refresh = false;
    detail::draw_asset_browser_panel(assets, want_refresh, panels, ui);
    if (want_refresh) {
        detail::scan_asset_directory(vfs, config.project_root, assets);
    }

    detail::draw_render_graph_panel(last_rg_snapshot, panels);

    bool want_clear = false;
    detail::draw_console_panel(console_snapshot, want_clear, panels, ui);
    if (want_clear) {
        console_sink.clear();
        console_snapshot.clear();
    }

    ImGui::Render();
    ui_frame_built = true;
    if (const ImDrawData* dd = ImGui::GetDrawData()) {
        last_imgui_vertices = static_cast<uint64_t>(std::max(dd->TotalVtxCount, 0));
        uint64_t calls = 0U;
        for (int i = 0; i < dd->CmdListsCount; ++i) {
            calls += static_cast<uint64_t>(dd->CmdLists[i]->CmdBuffer.Size);
        }
        last_imgui_draw_calls = calls;
    }
}

void EditorApp::Impl::shutdown_gpu() noexcept {
    if (gpu.rhi) {
        gpu.rhi->wait_idle();
        if (gpu.viewport_tex.is_valid()) {
            gpu.rhi->destroy_texture(gpu.viewport_tex);
            gpu.viewport_tex = {};
        }
        if (gpu.headless_ui_tex.is_valid()) {
            gpu.rhi->destroy_texture(gpu.headless_ui_tex);
            gpu.headless_ui_tex = {};
        }
    }
    gpu.imgui_rhi.shutdown();
    if (gpu.pbr) {
        gpu.pbr->shutdown();
        gpu.pbr.reset();
    }
    gpu.scene_sync.shutdown();
    gpu.rhi = nullptr;
    gpu.viewport_w = 0U;
    gpu.viewport_h = 0U;
    gpu.headless_ui_w = 0U;
    gpu.headless_ui_h = 0U;
    gpu.ready = false;
}

void EditorApp::Impl::shutdown_all() noexcept {
    session.pie().stop();
    {
        std::scoped_lock lock(ui_rpc->mutex);
        ui_rpc->alive = false;
    }
    if (bound_rpc) {
        if (ui_state_rpc_id != 0U) {
            (void)bound_rpc->unregister_method_if_id("editor.ui_state", ui_state_rpc_id);
            ui_state_rpc_id = 0U;
        }
        session.unregister_rpc_methods(*bound_rpc);
        bound_rpc = nullptr;
    }
    if (bound_logger) {
        bound_logger->remove_sink(&console_sink);
        bound_logger = nullptr;
    }
    shutdown_gpu();
    if (imgui_ctx) {
        if (ImGui::GetCurrentContext() == imgui_ctx) {
            ImGui::SetCurrentContext(nullptr);
        }
        ImGui::DestroyContext(imgui_ctx);
        imgui_ctx = nullptr;
    }
    initialized = false;
    ui_frame_built = false;
}

EditorApp::EditorApp(EditorAppConfig config) : impl_(std::make_unique<Impl>(std::move(config))) {}

EditorApp::~EditorApp() = default;

void EditorApp::on_init(app::EngineServices& services) {
    impl_->shutdown_all();
    {
        std::scoped_lock lock(impl_->ui_rpc->mutex);
        impl_->ui_rpc->alive = true;
    }
    world::register_core_components(impl_->session.registry());

    impl_->bound_logger = &services.logger();
    impl_->bound_logger->add_sink(&impl_->console_sink);

    if (!impl_->config.project_root.empty()) {
        std::error_code ec;
        if (std::filesystem::exists(impl_->config.project_root, ec)) {
            (void)impl_->vfs.mount_disk("", impl_->config.project_root, 0);
        }
    }
    refresh_asset_browser();

    bool opened_initial = false;
    if (!impl_->config.initial_scene_path.empty()) {
        if (auto r = load_scene_file(impl_->config.initial_scene_path); !r) {
            push_console_log(core::LogLevel::Error, "Editor", r.error().message);
        } else {
            opened_initial = true;
        }
    }
    if (impl_->session.document_count() == 0U) {
        const size_t idx = impl_->session.create_document("MainScene");
        impl_->session.set_active_document(idx);
    }
    if (!opened_initial && impl_->config.create_default_scene) {
        if (auto* doc = impl_->session.active_document();
            doc && doc->world().entity_count() == 0U) {
            doc->set_name("MainScene");
            detail::populate_default_editor_scene(*doc);
        }
    }

    impl_->init_imgui();
    impl_->init_gpu_stack(services);

    if (auto* reg = services.agent_registry()) {
        impl_->bound_rpc = reg;
        impl_->session.register_rpc_methods(*reg);
        impl_->register_ui_rpc(*reg);
    }
    impl_->initialized = true;
    impl_->sync_ui_rpc_snapshot();
}

void EditorApp::on_fixed_update(app::EngineServices&, double fixed_dt) {
    if (impl_->session.pie().state() == editor_core::PieState::Playing) {
        (void)impl_->session.pie().step(fixed_dt, 1U);
    }
}

void EditorApp::on_update(app::EngineServices& services, double dt) {
    impl_->console_sink.set_frame_index(services.frame_index());
    impl_->process_pending_ui_actions();
    impl_->console_sink.copy_to(impl_->console_snapshot);
    if (const auto* rg = services.render_graph()) {
        impl_->last_rg_snapshot = RenderGraphSnapshot::from_stats(rg->last_stats());
    }
    if (impl_->gpu.ready && impl_->gpu.rhi) {
        const uint32_t want_vw = std::clamp(impl_->ui.desired_viewport_w, 64U, 2048U);
        const uint32_t want_vh = std::clamp(impl_->ui.desired_viewport_h, 64U, 2048U);
        if (want_vw != impl_->gpu.viewport_w || want_vh != impl_->gpu.viewport_h) {
            if (auto vt = recreate_color_target(*impl_->gpu.rhi, impl_->gpu.viewport_tex, want_vw,
                                                want_vh, "EditorViewportColor");
                vt.ok()) {
                impl_->gpu.viewport_w = want_vw;
                impl_->gpu.viewport_h = want_vh;
            }
        }
    }
    impl_->build_imgui_frame(services, dt);
    impl_->sync_ui_rpc_snapshot();
}

struct ResolvedUiTarget {
    rhi::TextureHandle texture{};
    uint32_t width = 64U;
    uint32_t height = 64U;
    rhi::Format format = rhi::Format::RGBA8Unorm;
    rhi::BarrierLayout final_layout = rhi::BarrierLayout::ShaderReadOnly;
};

[[nodiscard]] core::Result<ResolvedUiTarget>
resolve_ui_output_target(GpuResources& gpu, const app::EngineServices& services,
                         rhi::TextureHandle backbuffer) {
    ResolvedUiTarget out{};
    out.width = std::max(services.render_width(), 64U);
    out.height = std::max(services.render_height(), 64U);
    if (backbuffer.is_valid()) {
        out.texture = backbuffer;
        if (const auto td = gpu.rhi->texture_desc(backbuffer)) {
            out.width = td->width;
            out.height = td->height;
            out.format = td->format;
        }
        out.final_layout = rhi::BarrierLayout::PresentSrc;
        return out;
    }
    if (!gpu.headless_ui_tex.is_valid() || gpu.headless_ui_w != out.width ||
        gpu.headless_ui_h != out.height) {
        auto ht = recreate_color_target(*gpu.rhi, gpu.headless_ui_tex, out.width, out.height,
                                        "EditorHeadlessUiTarget");
        if (!ht) {
            return ht.error();
        }
        gpu.headless_ui_w = out.width;
        gpu.headless_ui_h = out.height;
    }
    out.texture = gpu.headless_ui_tex;
    return out;
}

void EditorApp::on_render(app::EngineServices& services, render::RenderGraph& graph,
                          rhi::TextureHandle backbuffer) {
    if (!impl_->gpu.ready || !impl_->gpu.rhi || !impl_->gpu.pbr || !impl_->imgui_ctx) {
        return;
    }

    if (world::World* active_world = impl_->session.active_world()) {
        std::span<const world::Entity> sel{};
        if (const auto* doc = impl_->session.active_document()) {
            sel = doc->selection();
        }
        impl_->gpu.scene_sync.sync_world(*active_world, sel);
    }

    const auto* shot = services.pending_screenshot();
    const bool capture_imgui = shot && (shot->pass_name.empty() || shot->pass_name == "final" ||
                                        shot->pass_name == "ImGuiPass");
    std::vector<render::PassCaptureRequest> pbr_caps;
    if (shot && !capture_imgui) {
        pbr_caps.push_back(render::PassCaptureRequest{shot->pass_name, shot->output_png_path});
    }

    const render::RenderCamera cam =
        impl_->camera.to_render_camera(impl_->gpu.viewport_w, impl_->gpu.viewport_h);
    const render::RenderTargetSpec vp_spec{
        impl_->gpu.viewport_tex, impl_->gpu.viewport_w,         impl_->gpu.viewport_h,
        rhi::Format::RGBA8Unorm, rhi::BarrierLayout::Undefined, rhi::BarrierLayout::ShaderReadOnly};
    if (auto pr = impl_->gpu.pbr->render_frame(graph, *impl_->gpu.scene_sync.scene(), cam,
                                               impl_->gpu.pbr_settings, vp_spec, pbr_caps);
        !pr) {
        push_console_log(core::LogLevel::Error, "EditorRender", pr.error().message);
        return;
    }

    auto ui_target = resolve_ui_output_target(impl_->gpu, services, backbuffer);
    if (!ui_target) {
        push_console_log(core::LogLevel::Error, "EditorRender", ui_target.error().message);
        return;
    }

    detail::ScopedImGuiContext scope(impl_->imgui_ctx);
    const ImDrawData* dd = impl_->ui_frame_built ? ImGui::GetDrawData() : nullptr;
    auto ui_rg = impl_->gpu.imgui_rhi.record_pass(
        graph, dd, ui_target.value().texture, ui_target.value().width, ui_target.value().height,
        ui_target.value().format, rhi::BarrierLayout::Undefined, ui_target.value().final_layout,
        impl_->gpu.viewport_tex);
    if (!ui_rg) {
        push_console_log(core::LogLevel::Error, "EditorRender", ui_rg.error().message);
        return;
    }
    impl_->last_imgui_vertices = impl_->gpu.imgui_rhi.last_vertex_count();
    impl_->last_imgui_draw_calls = impl_->gpu.imgui_rhi.last_draw_calls();
    if (capture_imgui) {
        graph.request_capture("ImGuiPass", ui_rg.value(), shot->output_png_path);
    }
    impl_->sync_ui_rpc_snapshot();
}

void EditorApp::on_shutdown(app::EngineServices&) {
    impl_->shutdown_all();
}

editor_core::EditorSession& EditorApp::session() noexcept {
    return impl_->session;
}
const editor_core::EditorSession& EditorApp::session() const noexcept {
    return impl_->session;
}
EditorPanelFlags& EditorApp::panel_flags() noexcept {
    return impl_->panels;
}
const EditorPanelFlags& EditorApp::panel_flags() const noexcept {
    return impl_->panels;
}
ViewportCameraState& EditorApp::camera() noexcept {
    return impl_->camera;
}
const ViewportCameraState& EditorApp::camera() const noexcept {
    return impl_->camera;
}
uint32_t EditorApp::viewport_width() const noexcept {
    return impl_->gpu.ready ? impl_->gpu.viewport_w : impl_->ui.desired_viewport_w;
}
uint32_t EditorApp::viewport_height() const noexcept {
    return impl_->gpu.ready ? impl_->gpu.viewport_h : impl_->ui.desired_viewport_h;
}
bool EditorApp::is_gpu_ready() const noexcept {
    return impl_->gpu.ready;
}
uint64_t EditorApp::last_imgui_vertex_count() const noexcept {
    return impl_->last_imgui_vertices;
}
uint64_t EditorApp::last_imgui_draw_calls() const noexcept {
    return impl_->last_imgui_draw_calls;
}
const RenderGraphSnapshot& EditorApp::last_rg_snapshot() const noexcept {
    return impl_->last_rg_snapshot;
}
std::span<const AssetBrowserEntry> EditorApp::asset_entries() const noexcept {
    return impl_->assets;
}
std::span<const ConsoleEntry> EditorApp::console_entries() const noexcept {
    return impl_->console_snapshot;
}

void EditorApp::push_console_log(core::LogLevel level, std::string_view category,
                                 std::string_view message) {
    impl_->console_sink.write(level, category, message);
}

void EditorApp::clear_console() noexcept {
    impl_->console_sink.clear();
    impl_->console_snapshot.clear();
}

void EditorApp::refresh_asset_browser() {
    detail::scan_asset_directory(impl_->vfs, impl_->config.project_root, impl_->assets);
}

core::Result<void> EditorApp::load_scene_file(std::string_view path) {
    auto idx = impl_->session.open_document(path);
    if (!idx) {
        return idx.error();
    }
    impl_->session.set_active_document(idx.value());
    return core::Result<void>::success();
}

} // namespace astral::editor
