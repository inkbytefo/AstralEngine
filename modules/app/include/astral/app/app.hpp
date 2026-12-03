#pragma once

#include "astral/app/engine_services.hpp"
#include "astral/core/result.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace astral::app {

struct AppConfig {
    std::string title = "AstralEngine v4";
    std::string scene_name = "default";
    uint32_t width = 1280U;
    uint32_t height = 720U;
    bool headless = false;
    bool enable_gpu = false;
    bool enable_validation = true;
    bool vsync = true;
    bool enable_physics = true;
    bool enable_audio = true;
    bool enable_script = true;
    bool pump_null_audio = true;
    double fixed_dt = 1.0 / 120.0;
    uint32_t max_substeps = 4U;
    double max_frame_dt = 0.25;
    uint32_t max_frames = 0U;     // 0 = run until window close or engine.quit
    uint32_t worker_threads = 0U; // 0 = auto-detect

    // Agent control options (ignored when ASTRAL_ENABLE_AGENT_CONTROL=OFF).
    bool enable_mcp_stdio = false;
    bool enable_mcp_tcp = false;
    uint16_t mcp_port = 47777U;
    std::string agent_script_path;
};

// Parses standard AstralEngine CLI flags into config (--headless, --mcp-stdio, --mcp-port,
// --agent-script, --max-frames, --fixed-dt, --width, --height, --title).
[[nodiscard]] core::Result<void> parse_cli_args(int argc, const char* const* argv,
                                                AppConfig& config);

// Deterministic application shell driving Platform, ECS, JobSystem, and optional AgentControl
// (ADR-015). Zero ImGui dependencies.
class App {
public:
    explicit App(const AppConfig& config = {});
    ~App();

    App(const App&) = delete;
    App& operator=(const App&) = delete;

    [[nodiscard]] core::Result<void> initialize(IGame& game);

    // Executes one complete FrameLoop iteration (BeginFrame -> FixedUpdate -> Update -> EndFrame).
    // If forced_dt > 0, uses forced_dt deterministically instead of measuring wall-clock delta.
    // Returns false once quit has been requested or max_frames has been reached.
    bool run_frame(double forced_dt = -1.0);

    // Convenience runner: initialize -> optional --agent-script -> main loop -> shutdown.
    // Returns 0 on success, non-zero on initialization or script failure.
    [[nodiscard]] int run(IGame& game);

    void shutdown();

    [[nodiscard]] bool is_initialized() const noexcept;
    [[nodiscard]] EngineServices& services() noexcept;
    [[nodiscard]] const EngineServices& services() const noexcept;
    [[nodiscard]] uint64_t frame_index() const noexcept;
    [[nodiscard]] uint64_t rendered_gpu_frames() const noexcept;
    [[nodiscard]] uint32_t render_error_count() const noexcept;
    [[nodiscard]] uint32_t script_error_count() const noexcept;
    [[nodiscard]] uint16_t bound_mcp_port() const noexcept;

    // Captures serialized JSON-RPC response strings from the most recent --agent-script run.
    [[nodiscard]] const std::vector<std::string>& last_script_responses() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::app
