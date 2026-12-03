#pragma once

#include "astral/app/app.hpp"
#include "astral/platform/window.hpp"
#include "astral/world/components.hpp"

#if ASTRAL_ENABLE_AGENT_CONTROL
#include "astral/agent_control/server.hpp"

#include "app_rpc.hpp"
#endif

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace astral::app {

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

struct GpuState {
    std::unique_ptr<rhi::IDevice> device;
    std::unique_ptr<shader::ShaderCompiler> shader_compiler;
    std::unique_ptr<render::RenderGraph> render_graph;
    rhi::SwapchainHandle swapchain{};
    ScreenshotRequest screenshot{};
    uint32_t render_width = 0U;
    uint32_t render_height = 0U;
    uint64_t submitted_frames = 0U;
    uint32_t render_errors = 0U;
    bool rendered_this_frame = false;
};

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

} // namespace astral::app
