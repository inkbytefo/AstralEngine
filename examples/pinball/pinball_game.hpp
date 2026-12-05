#pragma once

#include "astral/app/engine_services.hpp"
#include "astral/assets/vfs.hpp"
#include "astral/render/pbr_renderer.hpp"
#include "astral/render/render_scene.hpp"

#include "pinball_table.hpp"

#include <cstdint>
#include <memory>
#include <string>

namespace astral::pinball {

// Phase 6 Acceptance Game built strictly via public Astral::App API (zero engine internals,
// zero editor/ImGui — ADR-015).
class PinballGame final : public app::IGame {
public:
    explicit PinballGame(std::string exe_dir = {}) : exe_dir_(std::move(exe_dir)) {}
    ~PinballGame() override = default;

    void on_init(app::EngineServices& services) override;
    void on_fixed_update(app::EngineServices& services, double fixed_dt) override;
    void on_update(app::EngineServices& services, double dt) override;
    void on_render(app::EngineServices& services, render::RenderGraph& graph,
                   rhi::TextureHandle backbuffer) override;
    void on_shutdown(app::EngineServices& services) override;

    [[nodiscard]] bool failed() const noexcept { return failed_; }
    [[nodiscard]] bool loaded_from_apak() const noexcept { return loaded_from_apak_; }
    [[nodiscard]] bool loaded_shaders_from_apak() const noexcept { return has_engine_apak_; }
    [[nodiscard]] uint32_t cooked_shader_loads() const noexcept { return cooked_shader_loads_; }
    [[nodiscard]] uint32_t validation_error_count() const noexcept { return validation_errors_; }
    [[nodiscard]] uint32_t validation_warning_count() const noexcept {
        return validation_warnings_;
    }

private:
    void fail(app::EngineServices& services, const std::string& msg);
    [[nodiscard]] bool mount_game_vfs();
    [[nodiscard]] render::ShaderBytecodeLoader make_cooked_shader_loader();
    [[nodiscard]] core::Result<void> load_feature_sets(script::ScriptEngine& se);
    [[nodiscard]] bool ensure_headless_target(rhi::IDevice& dev, uint32_t w, uint32_t h);
    void update_plunger_mechanics(app::EngineServices& services);
    void sync_table_lights_to_render(app::EngineServices& services);
    void check_drain_and_bounds(app::EngineServices& services);

    std::string exe_dir_;
    assets::Vfs vfs_;
    std::unique_ptr<render::PbrRenderer> renderer_;
    std::unique_ptr<render::RenderScene> scene_;
    render::PbrRenderSettings settings_{};
    PinballTableHandles table_{};
    rhi::TextureHandle headless_rt_{};
    uint32_t headless_w_ = 0U;
    uint32_t headless_h_ = 0U;
    uint32_t validation_errors_ = 0U;
    uint32_t validation_warnings_ = 0U;
    uint32_t launch_count_ = 0U;
    uint32_t cooked_shader_loads_ = 0U;
    bool plunger_pulled_ = false;
    bool loaded_from_apak_ = false;
    bool has_engine_apak_ = false;
    bool failed_ = false;
};

} // namespace astral::pinball
