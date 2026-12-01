#include "game.hpp"

#include "features/race/race.hpp"
#include "hud.hpp"
#include "road.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <utility>

namespace sprint {

using namespace astral;

namespace {

MaterialHandle paint(Context& ctx, Vec4 color, Vec3 emission = {}) {
    return ctx.materials().create_material({.base_color = color, .roughness = 0.79f, .emissive = emission});
}

struct Garage {
    std::array<MaterialHandle, 4> racers;
    std::array<MaterialHandle, 3> traffic;
    MaterialHandle player, tires, glass, pale, red, trim;
    MeshHandle wheel;
};

Garage paint_shop(Context& ctx) {
    return {
        .racers = {paint(ctx, {0.38f, 0.16f, 0.085f, 1}), paint(ctx, {0.16f, 0.40f, 0.29f, 1}),
                   paint(ctx, {0.54f, 0.51f, 0.38f, 1}), paint(ctx, {0.32f, 0.28f, 0.44f, 1})},
        .traffic = {paint(ctx, {0.26f, 0.33f, 0.38f, 1}), paint(ctx, {0.38f, 0.41f, 0.41f, 1}),
                    paint(ctx, {0.21f, 0.26f, 0.18f, 1})},
        .player = paint(ctx, {0.68f, 0.35f, 0.10f, 1}),
        .tires = paint(ctx, {0.032f, 0.039f, 0.042f, 1}),
        .glass = paint(ctx, {0.066f, 0.108f, 0.135f, 1}),
        .pale = paint(ctx, {0.65f, 0.78f, 0.82f, 1}, {0.55f, 0.69f, 0.74f}),
        .red = paint(ctx, {0.67f, 0.075f, 0.035f, 1}, {0.67f, 0.051f, 0.013f}),
        .trim = paint(ctx, {0.093f, 0.120f, 0.128f, 1}),
        .wheel = ctx.meshes.sphere,
    };
}

void add_car_model(Context& ctx, Entity root, const Garage& m, const Car& car, std::size_t index) {
    const bool traffic = car.role == Role::Traffic;
    const bool van = traffic && index % 5 == 0;
    const MaterialHandle color = traffic ? m.traffic[index % m.traffic.size()]
        : car.role == Role::Player ? m.player : m.racers[index % m.racers.size()];
    const auto part = [&](Vec3 p, Vec3 size, MaterialHandle material, MeshHandle mesh = {}) {
        ctx.world.create(Transform{.position = p, .scale = size}, Parent{root},
                         MeshRenderer{mesh.valid() ? mesh : ctx.meshes.cube, material});
    };
    part({0, 0.56f, 0}, {1.84f, 0.49f, 4.03f}, color);
    part({0, 0.43f, 0}, {1.79f, 0.18f, 4.13f}, m.trim);
    part({0, 0.87f, 0.10f}, {1.60f, 0.18f, 2.0f}, color);
    part({0, van ? 1.21f : 1.04f, van ? 0.26f : -0.12f},
         {1.43f, van ? 0.74f : 0.40f, van ? 2.9f : 1.65f}, m.glass);
    part({0, van ? 1.60f : 1.27f, van ? 0.26f : -0.12f},
         {1.43f, 0.08f, van ? 2.9f : 1.45f}, color);
    if (!traffic) {
        part({0, 0.93f, 1.78f}, {1.66f, 0.08f, 0.27f}, m.trim);
        part({0, 0.58f, 2.026f}, {0.59f, 0.10f, 0.035f}, m.trim);
    }
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * 0.68f;
        part({x, 0.65f, 2.018f}, {0.40f, 0.11f, 0.045f}, m.red);
        part({x, 0.67f, -2.018f}, {0.40f, 0.12f, 0.045f}, m.pale);
        for (const float end : {-1.26f, 1.22f}) {
            part({side * 0.83f, 0.34f, end}, {0.34f, 0.68f, 0.68f}, m.tires, m.wheel);
        }
    }
}

class RaceView final : public System {
public:
    RaceView(Road road, Entity camera, VoiceHandle engine, SoundHandle impact)
        : road_(std::move(road)), camera_(camera), engine_(engine), crash_(impact) {}

    void update(Context& ctx) override {
        const auto& race = *ctx.singleton<Race>();
        const auto& tuning = *ctx.singleton<Tuning>();
        const Car* player = nullptr;
        ctx.world.each<Transform, const Car>([&](Transform& pose, const Car& car) {
            const RoadFrame frame = road_.at(car.station);
            const float facing = car.direction < 0 ? std::numbers::pi_v<float> : 0.0f;
            const float slip = car.drifting ? 0.045f : 0.022f;
            const float yaw = frame.yaw + facing - std::clamp(car.lateral_speed * slip, -0.36f, 0.36f);
            pose.position = frame.point(car.lane, 0.02f);
            pose.rotation = Quat::from_axis_angle({0, 1, 0}, yaw);
            if (car.role == Role::Player) player = &car;
        });
        if (!player) return;
        const auto& p = *player;
        follow(ctx, p);
        bool traffic_ahead = false;
        ctx.world.each<const Car>([&](const Car& other) {
            const float gap = other.station - p.station;
            traffic_ahead |= other.role == Role::Traffic && gap > 0 && gap < 48
                && std::abs(other.lane - p.lane) < tuning.car_half_width * 2;
        });
        draw_hud(ctx, p, race, tuning, traffic_ahead);
        if (ctx.audio) {
            ctx.audio->set_pitch(engine_, 0.62f + p.speed * 0.025f);
            ctx.audio->set_volume(engine_, race.finished ? 0.f : 0.13f + p.speed * 0.0019f);
            if (race.impacts > previous_impacts_) ctx.audio->play(crash_, {.volume = 0.50f});
        }
        previous_impacts_ = race.impacts;
    }

private:
    void follow(Context& ctx, const Car& p) {
        const auto frame = road_.at(p.station);
        const auto track_ahead = road_.at(p.station + 11.0f);
        const Vec3 desired = frame.point(p.lane * 0.83f, 3.85f) - frame.forward() * (6.8f + p.speed * 0.019f);
        const Vec3 target = track_ahead.point(p.lane * 0.72f, 0.48f);
        auto& camera = *ctx.world.get<Transform>(camera_);
        const float distance = length(desired - camera.position);
        // Tight damping keeps the chase camera readable. Snap after a large reset.
        const float response = distance > 18.0f || !camera_ready_ ? 1.0f : 1.0f - std::exp(-30.0f * ctx.time.delta);
        camera.position = lerp(camera.position, desired, response);
        camera_ready_ = true;
        const Vec3 view = target - camera.position;
        camera.rotation = Quat::from_axis_angle({0, 1, 0}, std::atan2(-view.x, -view.z)) *
            Quat::from_axis_angle({1, 0, 0}, std::atan2(view.y, std::hypot(view.x, view.z)));
        auto& lens = *ctx.world.get<Camera>(camera_);
        const float fov = radians(55.0f + (p.boosting ? 8.0f : 0.0f) + p.speed * 0.055f);
        lens.fov_y = std::lerp(lens.fov_y, fov, response);
    }

    Road road_;
    Entity camera_;
    VoiceHandle engine_;
    SoundHandle crash_;
    int previous_impacts_ = 0;
    bool camera_ready_ = false;
};

} // namespace

void build_presentation(Context& ctx) {
    const auto cfg = *ctx.singleton<Tuning>();
    Road road(cfg.distance, cfg.traffic_margin);
    ctx.sun = {.direction = {-0.48f, -0.48f, -0.54f}, .color = {1.0f, 0.82f, 0.64f}, .intensity = 2.05f};
    ctx.environment = {.sky = {0.38f, 0.52f, 0.60f}, .ground = {0.26f, 0.24f, 0.20f},
                       .ambient = 0.65f, .exposure = 0.96f, .aerial_extinction = 0.0045f, .aerial_start_m = 38};
    build_road(ctx, road, cfg);
    const Garage materials = paint_shop(ctx);
    std::vector<std::pair<Entity, Car>> fleet;
    ctx.world.each<const Car>([&](Entity entity, const Car& car) { fleet.emplace_back(entity, car); });
    for (std::size_t i = 0; i < fleet.size(); ++i) add_car_model(ctx, fleet[i].first, materials, fleet[i].second, i);
    const Entity camera = ctx.world.create(Transform{}, Camera{.fov_y = radians(55), .near_plane = 0.08f, .far_plane = 520});
    VoiceHandle engine;
    SoundHandle crash;
    if (ctx.audio) {
        engine = ctx.audio->play(ctx.audio_service().sound("sfx/engine.wav"), {.volume = 0.13f, .pitch = 0.62f, .loop = true});
        crash = ctx.audio_service().sound("sfx/impact.wav");
    }
    ctx.add_system<RaceView>(Phase::PostUpdate, std::move(road), camera, engine, crash);
}

} // namespace sprint
