#pragma once

#include "astral/core/log.hpp"
#include "astral/core/math.hpp"
#include "astral/render/render_graph.hpp"
#include "astral/render/render_scene.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace astral::editor {

// Visibility toggles for dockable editor panels (zero ImGui headers — ADR-013).
struct EditorPanelFlags {
    bool viewport = true;
    bool hierarchy = true;
    bool inspector = true;
    bool asset_browser = true;
    bool render_graph = true;
    bool console = true;
};

// Orbit/pan/zoom camera state driving the editor 3D PBR viewport.
struct ViewportCameraState {
    math::Vec3 target{0.0f, 0.5f, 0.0f};
    float yaw_rad = 0.65f;
    float pitch_rad = 0.42f;
    float distance = 6.5f;
    float fov_deg = 50.0f;
    float near_plane = 0.05f;
    float far_plane = 200.0f;

    void orbit(float delta_yaw_rad, float delta_pitch_rad) noexcept {
        yaw_rad += delta_yaw_rad;
        constexpr float kMaxPitch = 1.48f;
        pitch_rad = std::clamp(pitch_rad + delta_pitch_rad, -kMaxPitch, kMaxPitch);
    }

    void zoom(float wheel_steps) noexcept {
        const float factor = std::pow(0.88f, wheel_steps);
        distance = std::clamp(distance * factor, 0.5f, 120.0f);
    }

    void pan(float dx_world, float dy_world) noexcept {
        const float cp = std::cos(pitch_rad);
        const math::Vec3 forward{-std::sin(yaw_rad) * cp, -std::sin(pitch_rad),
                                 -std::cos(yaw_rad) * cp};
        const math::Vec3 right =
            math::normalize(math::cross(forward, math::Vec3{0.0f, 1.0f, 0.0f}));
        const math::Vec3 up = math::normalize(math::cross(right, forward));
        target = target + right * dx_world + up * dy_world;
    }

    [[nodiscard]] math::Vec3 eye_position() const noexcept {
        const float cp = std::cos(pitch_rad);
        const math::Vec3 offset{std::sin(yaw_rad) * cp * distance, std::sin(pitch_rad) * distance,
                                std::cos(yaw_rad) * cp * distance};
        return target + offset;
    }

    [[nodiscard]] render::RenderCamera to_render_camera(uint32_t width,
                                                        uint32_t height) const noexcept {
        const uint32_t w = std::max(width, 1U);
        const uint32_t h = std::max(height, 1U);
        const float aspect = static_cast<float>(w) / static_cast<float>(h);
        return render::RenderCamera::from_look_at(
            eye_position(), target, math::Vec3{0.0f, 1.0f, 0.0f}, math::radians(fov_deg), aspect,
            near_plane, far_plane);
    }
};

struct AssetBrowserEntry {
    std::string virtual_path;
    std::string filename;
    std::string extension;
    bool is_directory = false;
    uint64_t size_bytes = 0U;
};

struct ConsoleEntry {
    core::LogLevel level = core::LogLevel::Info;
    std::string category;
    std::string message;
    uint64_t frame_index = 0U;
};

struct RenderGraphPassSnapshot {
    std::string name;
    double gpu_ms = 0.0;
    bool culled = false;
};

struct RenderGraphSnapshot {
    uint32_t total_passes = 0U;
    uint32_t executed_passes = 0U;
    uint32_t culled_passes = 0U;
    uint32_t barrier_count = 0U;
    uint32_t transient_textures_allocated = 0U;
    uint32_t transient_textures_reused = 0U;
    size_t arena_used_bytes = 0U;
    size_t arena_capacity_bytes = 512U * 1024U;
    std::vector<RenderGraphPassSnapshot> passes;

    static RenderGraphSnapshot from_stats(const render::RGStats& stats) {
        RenderGraphSnapshot snap{};
        snap.total_passes = stats.total_passes;
        snap.executed_passes = stats.executed_passes;
        snap.culled_passes = stats.culled_passes;
        snap.barrier_count = stats.barrier_count;
        snap.transient_textures_allocated = stats.transient_textures_allocated;
        snap.transient_textures_reused = stats.transient_textures_reused;
        snap.arena_used_bytes = stats.arena_used_bytes;
        snap.passes.reserve(stats.pass_timings.size());
        for (const auto& pt : stats.pass_timings) {
            snap.passes.push_back(RenderGraphPassSnapshot{pt.name, pt.gpu_ms, pt.culled});
        }
        return snap;
    }
};

} // namespace astral::editor
