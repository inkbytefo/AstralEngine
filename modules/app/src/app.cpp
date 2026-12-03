#include "app_impl.hpp"

#include <algorithm>
#include <cmath>
#include <iostream>
#include <utility>

namespace astral::app {

namespace {

struct BoolGuard {
    bool& flag;
    explicit BoolGuard(bool& f) noexcept : flag(f) { flag = true; }
    ~BoolGuard() { flag = false; }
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

core::Result<void> App::Impl::init_sim() {
    if (config.enable_physics) {
        physics::PhysicsWorldDesc pdesc{};
        pdesc.fixed_dt = static_cast<float>(config.fixed_dt);
        pdesc.job_system = jobs.get();
        auto pw = physics::PhysicsWorld::create(pdesc);
        if (!pw) {
            return pw.error();
        }
        sim.physics = std::move(pw.value());
        sim.physics_bridge = std::make_unique<PhysicsBridge>(world, *sim.physics);
    }
    if (config.enable_audio) {
        audio::AudioEngineDesc adesc{};
        adesc.backend = config.headless ? audio::AudioBackend::Null : audio::AudioBackend::Auto;
        auto ae = audio::AudioEngine::create(adesc);
        if (!ae) {
            shutdown_sim();
            return ae.error();
        }
        sim.audio = std::move(ae.value());
        sim.audio_bridge = std::make_unique<AudioBridge>(world, *sim.audio);
        if (config.pump_null_audio && sim.audio->active_backend() == audio::AudioBackend::Null) {
            sim.null_audio_scratch.assign(2048U * 2U, 0.0f);
        }
    }
    if (config.enable_script) {
        auto se = script::ScriptEngine::create();
        if (!se) {
            shutdown_sim();
            return se.error();
        }
        sim.script = std::move(se.value());
        sim.script_bridge = std::make_unique<ScriptBridge>(
            platform.input, platform.input_map, sim.physics_bridge.get(), sim.physics.get(),
            sim.audio_bridge.get(), logger);
        sim.script->bind_context(&world, &types, sim.script_bridge->services());
    }
    sim.fti_alpha = 1.0;
    sim.script_errors = 0U;
    refresh_service_refs();
    return core::Result<void>::success();
}

void App::Impl::shutdown_sim() noexcept {
    if (sim.script) {
        sim.script->bind_context(nullptr, nullptr, {});
        sim.script->shutdown();
        sim.script.reset();
    }
    sim.script_bridge.reset();
    sim.audio_bridge.reset();
    if (sim.audio) {
        sim.audio->shutdown();
        sim.audio.reset();
    }
    sim.null_audio_scratch.clear();
    sim.null_audio_scratch.shrink_to_fit();
    sim.physics_bridge.reset();
    if (sim.physics) {
        sim.physics->shutdown();
        sim.physics.reset();
    }
}

void App::Impl::pump_null_audio(double dt) noexcept {
    if (!config.pump_null_audio || !sim.audio || !sim.audio->is_initialized() ||
        sim.audio->active_backend() != audio::AudioBackend::Null ||
        sim.null_audio_scratch.empty()) {
        return;
    }
    const double step_sec = std::max(dt, config.fixed_dt > 0.0 ? config.fixed_dt : (1.0 / 120.0));
    const uint32_t max_frames = static_cast<uint32_t>(sim.null_audio_scratch.size() / 2U);
    const uint32_t frames =
        static_cast<uint32_t>(std::clamp(static_cast<double>(sim.audio->sample_rate()) * step_sec,
                                         64.0, static_cast<double>(max_frames)));
    if (frames > 0U) {
        (void)sim.audio->render_frames(
            std::span<float>(sim.null_audio_scratch.data(), static_cast<size_t>(frames) * 2U));
    }
}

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
    refs.input = &platform.input;
    refs.input_map = &platform.input_map;
    refs.window = platform.window.has_value() ? &(*platform.window) : nullptr;
    refs.jobs = jobs.get();
    refs.logger = &logger;
    refs.frame_arena = &frame_arena;
    refs.clock = active_clock;
    refs.gpu = {gpu.device.get(), gpu.shader_compiler.get(), gpu.render_graph.get(),
                &gpu.screenshot,  &gpu.render_width,         &gpu.render_height};
    refs.sim = {sim.physics.get(),        sim.audio.get(),        sim.script.get(),
                sim.physics_bridge.get(), sim.audio_bridge.get(), &sim.fti_alpha};
    refs.agent_registry = reg_ptr;
    refs.quit_flag = &loop.quit_requested;
    refs.frame_index = &loop.frame_index;
    refs.elapsed_seconds = &loop.elapsed_seconds;
    services = std::make_unique<EngineServices>(refs);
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
    hooks.input = &platform.input;
    hooks.rhi = gpu.device.get();
    hooks.render_graph = gpu.render_graph.get();
    hooks.physics = sim.physics.get();
    hooks.physics_bridge = sim.physics_bridge.get();
    hooks.audio = sim.audio.get();
    hooks.audio_bridge = sim.audio_bridge.get();
    hooks.script = sim.script.get();
    hooks.world = &world;
    hooks.types = &types;
    detail::register_app_rpc_methods(agent_server->registry(), std::move(hooks));
#endif
}

double App::Impl::compute_frame_dt(double forced_dt, double override_fixed_dt) {
    if (override_fixed_dt > 0.0 && std::isfinite(override_fixed_dt)) {
        return override_fixed_dt;
    }
    if (forced_dt > 0.0 && std::isfinite(forced_dt)) {
        return std::min(forced_dt, config.max_frame_dt);
    }
    if (config.headless) {
        return config.fixed_dt;
    }
    const uint64_t now_ns = real_clock.now_ns();
    const uint64_t delta_ns = now_ns >= loop.last_clock_ns ? (now_ns - loop.last_clock_ns) : 0U;
    loop.last_clock_ns = now_ns;
    return std::clamp(core::ns_to_seconds(delta_ns), 0.0, config.max_frame_dt);
}

void App::Impl::run_fixed_step(double step_dt) {
    game->on_fixed_update(*services, step_dt);
    fixed_schedule.run(world, *jobs, step_dt);
    if (sim.script && sim.script->is_initialized()) {
        if (auto sr = sim.script->call_fixed_update(static_cast<float>(step_dt)); !sr) {
            ++sim.script_errors;
            logger.error("script", sr.error().message);
        }
    }
    if (sim.physics && sim.physics_bridge) {
        sim.physics_bridge->sync_to_physics(static_cast<float>(step_dt));
        if (auto pr = sim.physics->step(static_cast<float>(step_dt)); !pr) {
            logger.error("physics", pr.error().message);
        }
        sim.physics_bridge->sync_from_physics();
    }
}

bool App::Impl::run_frame_internal(double forced_dt, bool pump_agent, double override_fixed_dt) {
    if (!loop.initialized || !game) {
        return false;
    }

    // 1. BeginFrame: reset scratch arena, pump platform input, drain agent queue, update edges.
    frame_arena.reset();
    gpu.rendered_this_frame = false;
    platform.input.begin_frame();
    if (platform.window.has_value()) {
        platform.window->poll_events(platform.input);
        if (platform.window->should_close()) {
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

    const double dt = compute_frame_dt(forced_dt, override_fixed_dt);
    loop.last_frame_ms = dt * 1000.0;
    platform.input.update_actions(loop.elapsed_seconds, platform.input_map);

    // 2. FixedUpdate: exact single step when explicitly overridden, else fixed-dt accumulator.
    if (override_fixed_dt > 0.0) {
        run_fixed_step(override_fixed_dt);
        sim.fti_alpha = 1.0;
    } else {
        loop.accumulator += dt;
        const double fixed_dt = config.fixed_dt;
        uint32_t substeps = 0U;
        while (loop.accumulator + 1.0e-9 >= fixed_dt && substeps < config.max_substeps) {
            run_fixed_step(fixed_dt);
            loop.accumulator = std::max(0.0, loop.accumulator - fixed_dt);
            ++substeps;
        }
        if (substeps == config.max_substeps && loop.accumulator > fixed_dt) {
            loop.accumulator = 0.0;
        }
        sim.fti_alpha = config.headless ? 1.0 : std::clamp(loop.accumulator / fixed_dt, 0.0, 1.0);
    }

    // 3. Update, Luau scripts, hierarchy transforms, and spatial audio sync.
    game->on_update(*services, dt);
    update_schedule.run(world, *jobs, dt);
    if (sim.script && sim.script->is_initialized()) {
        if (auto sr = sim.script->call_update(static_cast<float>(dt)); !sr) {
            ++sim.script_errors;
            logger.error("script", sr.error().message);
        }
    }
    world.propagate_transforms();
    if (sim.audio_bridge) {
        sim.audio_bridge->sync();
        pump_null_audio(dt);
    }

    // 3.5. Render (when GPU enabled and not already rendered by a BeginFrame screenshot RPC).
    if (gpu.device && gpu.render_graph && !gpu.rendered_this_frame) {
        if (auto rr = render_gpu_frame(false); !rr) {
            ++gpu.render_errors;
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
    impl_->platform.platform_ctx.emplace(std::move(plat.value()));

    platform::WindowDesc wdesc{};
    wdesc.title = impl_->config.title;
    wdesc.width = impl_->config.width;
    wdesc.height = impl_->config.height;
    wdesc.mode =
        impl_->config.headless ? platform::WindowMode::Headless : platform::WindowMode::Windowed;
    wdesc.vulkan_enabled = !impl_->config.headless;
    auto win = platform::Window::create(*impl_->platform.platform_ctx, wdesc);
    if (!win) {
        impl_->platform.platform_ctx.reset();
        return win.error();
    }
    impl_->platform.window.emplace(std::move(win.value()));
    impl_->refresh_service_refs();
    if (auto gr = impl_->init_gpu(); !gr) {
        impl_->platform.window.reset();
        impl_->platform.platform_ctx.reset();
        impl_->refresh_service_refs();
        return gr.error();
    }
    if (auto sr = impl_->init_sim(); !sr) {
        impl_->shutdown_gpu();
        impl_->platform.window.reset();
        impl_->platform.platform_ctx.reset();
        impl_->refresh_service_refs();
        return sr.error();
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
        impl_->shutdown_sim();
        impl_->shutdown_gpu();
        impl_->platform.window.reset();
        impl_->platform.platform_ctx.reset();
        impl_->refresh_service_refs();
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
    if (!impl_->loop.quit_requested && !impl_->config.agent_script_path.empty()) {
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
            if (exit_code == 0 &&
                (impl_->gpu.render_errors > 0U || impl_->sim.script_errors > 0U)) {
                return 4;
            }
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
    if (exit_code == 0 && (impl_->gpu.render_errors > 0U || impl_->sim.script_errors > 0U)) {
        return 4;
    }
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
    impl_->shutdown_sim();
    impl_->shutdown_gpu();
    impl_->platform.window.reset();
    impl_->platform.platform_ctx.reset();
    impl_->loop.initialized = false;
    impl_->refresh_service_refs();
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

uint64_t App::rendered_gpu_frames() const noexcept {
    return impl_->gpu.submitted_frames;
}

uint32_t App::render_error_count() const noexcept {
    return impl_->gpu.render_errors;
}

uint32_t App::script_error_count() const noexcept {
    return impl_->sim.script_errors;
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
