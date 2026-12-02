#include "astral/app/app.hpp"

#include "astral/platform/window.hpp"
#include "astral/world/components.hpp"

#if ASTRAL_ENABLE_AGENT_CONTROL
#include "astral/agent_control/server.hpp"

#include "app_rpc.hpp"
#endif

#include <algorithm>
#include <cmath>
#include <iostream>
#include <optional>
#include <utility>

namespace astral::app {

namespace {

struct LoopState {
    uint64_t frame_index = 0U;
    uint64_t last_clock_ns = 0U;
    double elapsed_seconds = 0.0;
    double accumulator = 0.0;
    double last_frame_ms = 0.0;
    bool initialized = false;
    bool ever_initialized = false;
    bool quit_requested = false;
    bool in_agent_step = false;
};

struct BoolGuard {
    bool& flag;
    explicit BoolGuard(bool& f) noexcept : flag(f) { flag = true; }
    ~BoolGuard() { flag = false; }
};

struct GpuState {
    std::unique_ptr<rhi::IDevice> device;
    std::unique_ptr<shader::ShaderCompiler> shader_compiler;
    std::unique_ptr<render::RenderGraph> render_graph;
    rhi::SwapchainHandle swapchain{};
    ScreenshotRequest screenshot{};
    uint32_t render_width = 0U;
    uint32_t render_height = 0U;
    bool rendered_this_frame = false;
};

[[nodiscard]] core::Result<void> validate_config(const AppConfig& cfg) {
    if (cfg.fixed_dt <= 0.0 || !std::isfinite(cfg.fixed_dt)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "AppConfig::fixed_dt must be finite and > 0");
    }
    if (cfg.max_frame_dt <= 0.0 || !std::isfinite(cfg.max_frame_dt)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "AppConfig::max_frame_dt must be finite and > 0");
    }
    if (cfg.max_substeps == 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "AppConfig::max_substeps must be >= 1");
    }
    if (!cfg.headless && (cfg.width == 0U || cfg.height == 0U)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Windowed AppConfig requires width > 0 and height > 0");
    }
    if (cfg.enable_mcp_stdio && !cfg.agent_script_path.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cannot combine --mcp-stdio and --agent-script");
    }
#if !ASTRAL_ENABLE_AGENT_CONTROL
    if (cfg.enable_mcp_tcp || cfg.enable_mcp_stdio || !cfg.agent_script_path.empty()) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "Agent control is disabled in this build");
    }
#endif
    return core::Result<void>::success();
}

} // namespace

struct App::Impl {
    AppConfig config;
    core::SystemAllocator system_alloc;
    core::LinearArena frame_arena;
    core::StderrLogSink stderr_sink;
    core::Logger logger;
    core::MonotonicClock real_clock;
    core::VirtualClock virtual_clock;
    core::TypeRegistry types;
    std::unique_ptr<core::JobSystem> jobs;
    world::World world;
    world::Schedule fixed_schedule;
    world::Schedule update_schedule;
    platform::InputState input;
    platform::InputMap input_map;
    std::optional<platform::Platform> platform_ctx;
    std::optional<platform::Window> window;
    GpuState gpu;
#if ASTRAL_ENABLE_AGENT_CONTROL
    std::unique_ptr<agent_control::AgentServer> agent_server;
#endif
    std::unique_ptr<EngineServices> services;
    IGame* game = nullptr;
    LoopState loop{};
    std::vector<std::string> script_responses;

    explicit Impl(const AppConfig& cfg)
        : config(cfg), frame_arena(system_alloc, 512U * 1024U), logger(core::LogLevel::Info),
          world(&system_alloc) {
        logger.add_sink(&stderr_sink);
        world::register_core_components(types);
        core::JobSystemDesc job_desc{};
        if (config.worker_threads > 0U) {
            job_desc.compute_workers = config.worker_threads;
        }
        jobs = std::make_unique<core::JobSystem>(job_desc);
#if ASTRAL_ENABLE_AGENT_CONTROL
        agent_server = std::make_unique<agent_control::AgentServer>();
#endif
        refresh_service_refs();
    }

    [[nodiscard]] bool run_frame_internal(double forced_dt, bool pump_agent,
                                          double override_fixed_dt = -1.0);
    [[nodiscard]] core::Result<void> init_gpu();
    [[nodiscard]] core::Result<bool> sync_window_swapchain(bool want_capture);
    [[nodiscard]] core::Result<void> render_gpu_frame(bool wait_complete);
    void shutdown_gpu() noexcept;
    void refresh_service_refs();
    void publish_status();
    void register_rpc_hooks();
};

void App::Impl::refresh_service_refs() {
    const core::ITimeSource* active_clock =
        config.headless ? static_cast<const core::ITimeSource*>(&virtual_clock)
                        : static_cast<const core::ITimeSource*>(&real_clock);
#if ASTRAL_ENABLE_AGENT_CONTROL
    agent_control::CommandRegistry* reg_ptr = agent_server ? &agent_server->registry() : nullptr;
#else
    agent_control::CommandRegistry* reg_ptr = nullptr;
#endif
    EngineServices::Refs refs{};
    refs.world = &world;
    refs.fixed_schedule = &fixed_schedule;
    refs.update_schedule = &update_schedule;
    refs.types = &types;
    refs.input = &input;
    refs.input_map = &input_map;
    refs.window = window.has_value() ? &(*window) : nullptr;
    refs.jobs = jobs.get();
    refs.logger = &logger;
    refs.frame_arena = &frame_arena;
    refs.clock = active_clock;
    refs.rhi = gpu.device.get();
    refs.shader_compiler = gpu.shader_compiler.get();
    refs.render_graph = gpu.render_graph.get();
    refs.screenshot_request = &gpu.screenshot;
    refs.render_width = &gpu.render_width;
    refs.render_height = &gpu.render_height;
    refs.agent_registry = reg_ptr;
    refs.quit_flag = &loop.quit_requested;
    refs.frame_index = &loop.frame_index;
    refs.elapsed_seconds = &loop.elapsed_seconds;
    services = std::make_unique<EngineServices>(refs);
}

core::Result<void> App::Impl::init_gpu() {
    gpu.render_width = config.width;
    gpu.render_height = config.height;
    if (!config.enable_gpu) {
        return core::Result<void>::success();
    }
    rhi::DeviceDesc ddesc{};
    ddesc.backend = rhi::BackendType::Vulkan;
    ddesc.enable_validation = config.enable_validation;
    ddesc.headless = config.headless;
    ddesc.app_name = config.title;
    if (!config.headless && window.has_value()) {
        ddesc.required_instance_extensions = window->required_vulkan_extensions();
    }
    auto dev = rhi::create_device(ddesc);
    if (!dev) {
        return dev.error();
    }
    gpu.device = std::move(dev.value());
    gpu.shader_compiler = std::make_unique<shader::ShaderCompiler>();
    gpu.render_graph = std::make_unique<render::RenderGraph>(*gpu.device, system_alloc);
    if (!config.headless && window.has_value()) {
        gpu.render_width = std::max(window->drawable_width(), 1U);
        gpu.render_height = std::max(window->drawable_height(), 1U);
        auto sc = gpu.device->create_swapchain(
            gpu.render_width, gpu.render_height, config.vsync,
            [this](void* vk_instance) { return window->create_vulkan_surface(vk_instance); });
        if (!sc) {
            shutdown_gpu();
            return sc.error();
        }
        gpu.swapchain = sc.value();
    }
    refresh_service_refs();
    return core::Result<void>::success();
}

core::Result<bool> App::Impl::sync_window_swapchain(bool want_capture) {
    if (config.headless || !window.has_value() || !gpu.swapchain.is_valid()) {
        return true;
    }
    const uint32_t dw = window->drawable_width();
    const uint32_t dh = window->drawable_height();
    if (window->is_minimized() || dw == 0U || dh == 0U) {
        gpu.screenshot.clear();
        if (want_capture) {
            return core::Error::make(core::ErrorCode::Unsupported,
                                     "Cannot capture screenshot while minimized");
        }
        return false;
    }
    if (dw != gpu.render_width || dh != gpu.render_height) {
        if (auto rr = gpu.device->resize_swapchain(gpu.swapchain, dw, dh); !rr) {
            gpu.screenshot.clear();
            return rr.error();
        }
        gpu.render_width = dw;
        gpu.render_height = dh;
    }
    return true;
}

core::Result<void> App::Impl::render_gpu_frame(bool wait_complete) {
    if (!gpu.device || !gpu.render_graph || !game) {
        return core::Result<void>::success();
    }
    const bool want_capture = gpu.screenshot.active();
    auto ready = sync_window_swapchain(want_capture);
    if (!ready) {
        return ready.error();
    }
    if (!ready.value()) {
        return core::Result<void>::success();
    }
    rhi::TextureHandle backbuffer{};
    uint32_t img_idx = 0U;
    bool acquired = false;

    auto slot = gpu.device->begin_frame();
    if (!slot) {
        gpu.screenshot.clear();
        return slot.error();
    }
    if (gpu.swapchain.is_valid()) {
        auto acq = gpu.device->acquire_next_image(gpu.swapchain, img_idx);
        if (!acq) {
            (void)gpu.device->resize_swapchain(gpu.swapchain, gpu.render_width, gpu.render_height);
            gpu.screenshot.clear();
            gpu.device->end_frame();
            return want_capture ? acq.error() : core::Result<void>::success();
        }
        backbuffer = acq.value();
        acquired = true;
    }

    gpu.render_graph->reset();
    game->on_render(*services, *gpu.render_graph, backbuffer);
    auto fail_cleanup = [&](core::Error err) -> core::Result<void> {
        gpu.screenshot.clear();
        if (acquired) {
            (void)gpu.device->resize_swapchain(gpu.swapchain, gpu.render_width, gpu.render_height);
        }
        gpu.device->end_frame();
        return err;
    };
    if (auto cr = gpu.render_graph->compile(); !cr) {
        return fail_cleanup(cr.error());
    }
    auto cmd = gpu.device->begin_command_list(rhi::QueueType::Graphics);
    if (!cmd) {
        return fail_cleanup(cmd.error());
    }
    if (auto er = gpu.render_graph->execute(*cmd.value(), true); !er) {
        (void)gpu.device->submit(*cmd.value(), true);
        return fail_cleanup(er.error());
    }
    const bool sync_wait = wait_complete || want_capture;
    if (auto sr = gpu.device->submit(*cmd.value(), sync_wait); !sr) {
        return fail_cleanup(sr.error());
    }
    if (acquired) {
        if (auto pr = gpu.device->present(gpu.swapchain, img_idx); !pr) {
            (void)gpu.device->resize_swapchain(gpu.swapchain, gpu.render_width, gpu.render_height);
        }
    }
    auto fr = gpu.render_graph->finalize_frame(sync_wait);
    gpu.screenshot.clear();
    gpu.device->end_frame();
    gpu.rendered_this_frame = true;
    if (!fr) {
        return fr.error();
    }
    if (want_capture && gpu.render_graph->executed_capture_count() == 0U) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "No RenderGraph pass captured requested screenshot");
    }
    return core::Result<void>::success();
}

void App::Impl::shutdown_gpu() noexcept {
    if (gpu.device) {
        gpu.device->wait_idle();
    }
    if (gpu.render_graph) {
        gpu.render_graph->release_transient_pool();
        gpu.render_graph.reset();
    }
    gpu.shader_compiler.reset();
    if (gpu.device && gpu.swapchain.is_valid()) {
        gpu.device->destroy_swapchain(gpu.swapchain);
        gpu.swapchain = {};
    }
    gpu.device.reset();
}

void App::Impl::publish_status() {
#if ASTRAL_ENABLE_AGENT_CONTROL
    if (!agent_server) {
        return;
    }
    agent_control::EngineStatusSnapshot snap;
    snap.frame_index = loop.frame_index;
    snap.frame_ms = loop.last_frame_ms;
    snap.fps = loop.last_frame_ms > 1.0e-6 ? (1000.0 / loop.last_frame_ms) : 0.0;
    snap.entity_count = world.entity_count();
    snap.validation_errors = gpu.device ? gpu.device->validation_error_count() : 0U;
    snap.is_headless = config.headless;
    snap.active_scene = config.scene_name;
    agent_server->status().publish(std::move(snap));
#endif
}

void App::Impl::register_rpc_hooks() {
#if ASTRAL_ENABLE_AGENT_CONTROL
    detail::AppRpcHooks hooks{};
    hooks.step_frames = [this](uint32_t frames, double step_dt) -> uint32_t {
        if (loop.in_agent_step || !loop.initialized || !game) {
            return 0U;
        }
        const BoolGuard guard(loop.in_agent_step);
        uint32_t ran = 0U;
        const double use_dt = step_dt > 0.0 ? step_dt : config.fixed_dt;
        for (uint32_t i = 0U; i < frames; ++i) {
            if (loop.quit_requested ||
                (config.max_frames > 0U && loop.frame_index >= config.max_frames)) {
                break;
            }
            const bool keep_going = run_frame_internal(use_dt, false, use_dt);
            ++ran;
            if (!keep_going) {
                break;
            }
        }
        return ran;
    };
    hooks.request_quit = [this]() { loop.quit_requested = true; };
    hooks.get_frame_index = [this]() { return loop.frame_index; };
    hooks.get_elapsed_seconds = [this]() { return loop.elapsed_seconds; };
    hooks.capture_screenshot = [this](std::string pass_name,
                                      std::string path) -> core::Result<void> {
        if (!gpu.device || !gpu.render_graph || !game) {
            return core::Error::make(core::ErrorCode::Unsupported, "GPU renderer not initialized");
        }
        gpu.screenshot.pass_name = std::move(pass_name);
        gpu.screenshot.output_png_path = std::move(path);
        return render_gpu_frame(true);
    };
    hooks.input = &input;
    hooks.rhi = gpu.device.get();
    hooks.render_graph = gpu.render_graph.get();
    detail::register_app_rpc_methods(agent_server->registry(), std::move(hooks));
#endif
}

bool App::Impl::run_frame_internal(double forced_dt, bool pump_agent, double override_fixed_dt) {
    if (!loop.initialized || !game) {
        return false;
    }

    // 1. BeginFrame: reset scratch arena, pump platform input, drain agent queue, then update
    //    action edges exactly once per frame.
    frame_arena.reset();
    gpu.rendered_this_frame = false;
    input.begin_frame();
    if (window.has_value()) {
        window->poll_events(input);
        if (window->should_close()) {
            loop.quit_requested = true;
        }
    }

#if ASTRAL_ENABLE_AGENT_CONTROL
    if (pump_agent && agent_server && !loop.in_agent_step) {
        (void)agent_server->pump_main_thread(world, types);
        if (loop.quit_requested ||
            (config.max_frames > 0U && loop.frame_index >= config.max_frames)) {
            return false;
        }
    }
#else
    (void)pump_agent;
#endif

    double dt = 0.0;
    if (override_fixed_dt > 0.0 && std::isfinite(override_fixed_dt)) {
        dt = override_fixed_dt;
    } else if (forced_dt > 0.0 && std::isfinite(forced_dt)) {
        dt = std::min(forced_dt, config.max_frame_dt);
    } else if (config.headless) {
        dt = config.fixed_dt;
    } else {
        const uint64_t now_ns = real_clock.now_ns();
        const uint64_t delta_ns = now_ns >= loop.last_clock_ns ? (now_ns - loop.last_clock_ns) : 0U;
        loop.last_clock_ns = now_ns;
        dt = std::clamp(core::ns_to_seconds(delta_ns), 0.0, config.max_frame_dt);
    }
    loop.last_frame_ms = dt * 1000.0;

    input.update_actions(loop.elapsed_seconds, input_map);

    // 2. FixedUpdate: exact single step when explicitly overridden by engine.step, else
    //    deterministic fixed-dt accumulator capped at max_substeps.
    if (override_fixed_dt > 0.0) {
        game->on_fixed_update(*services, override_fixed_dt);
        fixed_schedule.run(world, *jobs, override_fixed_dt);
    } else {
        loop.accumulator += dt;
        const double fixed_dt = config.fixed_dt;
        uint32_t substeps = 0U;
        while (loop.accumulator + 1.0e-9 >= fixed_dt && substeps < config.max_substeps) {
            game->on_fixed_update(*services, fixed_dt);
            fixed_schedule.run(world, *jobs, fixed_dt);
            loop.accumulator = std::max(0.0, loop.accumulator - fixed_dt);
            ++substeps;
        }
        if (substeps == config.max_substeps && loop.accumulator > fixed_dt) {
            loop.accumulator = 0.0;
        }
    }

    // 3. Update & depth-ordered hierarchy transform propagation.
    game->on_update(*services, dt);
    update_schedule.run(world, *jobs, dt);
    world.propagate_transforms();

    // 3.5. Render (when GPU enabled and not already rendered by a BeginFrame screenshot RPC).
    if (gpu.device && gpu.render_graph && !gpu.rendered_this_frame) {
        if (auto rr = render_gpu_frame(false); !rr) {
            logger.error("render", rr.error().message);
        }
    }

    // 4. EndFrame: synchronize clocks, bump ECS ticks/events, and publish status snapshot.
    world.advance_tick();
    ++loop.frame_index;
    loop.elapsed_seconds += dt;
    if (config.headless || forced_dt > 0.0 || override_fixed_dt > 0.0) {
        virtual_clock.advance_seconds(dt);
    }
    publish_status();

    return !loop.quit_requested &&
           (config.max_frames == 0U || loop.frame_index < config.max_frames);
}

App::App(const AppConfig& config) : impl_(std::make_unique<Impl>(config)) {}

App::~App() {
    shutdown();
}

core::Result<void> App::initialize(IGame& game) {
    if (impl_->loop.initialized || impl_->loop.ever_initialized) {
        return core::Error::make(core::ErrorCode::AlreadyExists,
                                 "App instance is single-use and already initialized");
    }
    if (auto valid = validate_config(impl_->config); !valid) {
        return valid.error();
    }

    platform::PlatformDesc pdesc{};
    pdesc.headless = impl_->config.headless;
    auto plat = platform::Platform::create(pdesc);
    if (!plat) {
        return plat.error();
    }
    impl_->platform_ctx.emplace(std::move(plat.value()));

    platform::WindowDesc wdesc{};
    wdesc.title = impl_->config.title;
    wdesc.width = impl_->config.width;
    wdesc.height = impl_->config.height;
    wdesc.mode =
        impl_->config.headless ? platform::WindowMode::Headless : platform::WindowMode::Windowed;
    wdesc.vulkan_enabled = !impl_->config.headless;
    auto win = platform::Window::create(*impl_->platform_ctx, wdesc);
    if (!win) {
        impl_->platform_ctx.reset();
        return win.error();
    }
    impl_->window.emplace(std::move(win.value()));
    impl_->refresh_service_refs();
    if (auto gr = impl_->init_gpu(); !gr) {
        impl_->window.reset();
        impl_->platform_ctx.reset();
        return gr.error();
    }
    impl_->register_rpc_hooks();
    impl_->loop.last_clock_ns = impl_->real_clock.now_ns();
    impl_->loop.quit_requested = false;
    impl_->publish_status();

    // Keep initialized=false & game=nullptr until on_init completes cleanly (prevents UAF on
    // throw).
    try {
        game.on_init(*impl_->services);
    } catch (...) {
#if ASTRAL_ENABLE_AGENT_CONTROL
        detail::unregister_app_rpc_methods(impl_->agent_server->registry());
#endif
        impl_->shutdown_gpu();
        impl_->window.reset();
        impl_->platform_ctx.reset();
        throw;
    }

    impl_->game = &game;
    impl_->loop.initialized = true;
    impl_->loop.ever_initialized = true;
    impl_->publish_status();

#if ASTRAL_ENABLE_AGENT_CONTROL
    if (impl_->config.enable_mcp_tcp || impl_->config.enable_mcp_stdio) {
        agent_control::AgentServerConfig scfg{};
        scfg.enable_tcp = impl_->config.enable_mcp_tcp;
        scfg.tcp_port = impl_->config.mcp_port;
        scfg.enable_stdio = impl_->config.enable_mcp_stdio;
        auto start_res = impl_->agent_server->start(scfg);
        if (!start_res) {
            shutdown();
            return start_res.error();
        }
    }
#endif

    return core::Result<void>::success();
}

bool App::run_frame(double forced_dt) {
    return impl_->run_frame_internal(forced_dt, true);
}

int App::run(IGame& game) {
    auto init_res = initialize(game);
    if (!init_res) {
        impl_->logger.error("app", init_res.error().message);
        return 1;
    }

    int exit_code = 0;
#if ASTRAL_ENABLE_AGENT_CONTROL
    if (!impl_->config.agent_script_path.empty()) {
        impl_->script_responses.clear();
        auto script_res = impl_->agent_server->execute_script_file(impl_->config.agent_script_path,
                                                                   impl_->world, impl_->types);
        if (!script_res) {
            impl_->logger.error("app", script_res.error().message);
            shutdown();
            return 2;
        }
        for (const auto& resp : script_res.value()) {
            const std::string line = agent_control::dump_rpc_response(resp);
            impl_->script_responses.push_back(line);
            std::cout << line << "\n";
            if (resp.is_error) {
                exit_code = 3;
            }
        }
        std::cout << std::flush;
        if (!impl_->config.enable_mcp_tcp && !impl_->config.enable_mcp_stdio &&
            impl_->config.max_frames == 0U) {
            shutdown();
            return exit_code;
        }
    }
#endif

    while (!impl_->loop.quit_requested &&
           (impl_->config.max_frames == 0U || impl_->loop.frame_index < impl_->config.max_frames)) {
        if (!run_frame()) {
            break;
        }
    }

    shutdown();
    return exit_code;
}

void App::shutdown() {
    if (!impl_ || !impl_->loop.initialized) {
        return;
    }
#if ASTRAL_ENABLE_AGENT_CONTROL
    if (impl_->agent_server) {
        impl_->agent_server->stop();
        detail::unregister_app_rpc_methods(impl_->agent_server->registry());
    }
#endif
    if (impl_->game) {
        impl_->game->on_shutdown(*impl_->services);
        impl_->game = nullptr;
    }
    impl_->shutdown_gpu();
    impl_->window.reset();
    impl_->platform_ctx.reset();
    impl_->loop.initialized = false;
}

bool App::is_initialized() const noexcept {
    return impl_->loop.initialized;
}

EngineServices& App::services() noexcept {
    return *impl_->services;
}

const EngineServices& App::services() const noexcept {
    return *impl_->services;
}

uint64_t App::frame_index() const noexcept {
    return impl_->loop.frame_index;
}

uint16_t App::bound_mcp_port() const noexcept {
#if ASTRAL_ENABLE_AGENT_CONTROL
    return impl_->agent_server ? impl_->agent_server->bound_tcp_port() : 0U;
#else
    return 0U;
#endif
}

const std::vector<std::string>& App::last_script_responses() const noexcept {
    return impl_->script_responses;
}

} // namespace astral::app
