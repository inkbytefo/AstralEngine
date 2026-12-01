#include "game.hpp"

#include "features/skirmish/skirmish.hpp"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <string>

namespace quay {

using namespace astral;

namespace {

constexpr Vec4 sand{0.98f, 0.76f, 0.43f, 1};
constexpr Vec4 white{0.96f, 0.96f, 0.93f, 1};
constexpr Vec4 muted{0.72f, 0.76f, 0.75f, 1};
constexpr Vec4 panel{0.035f, 0.048f, 0.049f, 0.91f};
constexpr Vec4 red{0.96f, 0.33f, 0.24f, 1};

void draw_hud(Context& ctx, const Match& m, const Player& p, const Tuning& cfg) {
    if (!ctx.font) return;
    const Vec2 screen = ctx.screen_size();
    const float u = std::max(0.01f, std::min(screen.x / 1080.0f, screen.y / 720.0f));
    const float center = screen.x * 0.5f, middle = screen.y * 0.5f;
    const float bottom = screen.y - 42 * u;
    auto rect = [&](float x, float y, float w, float h, Vec4 c) {
        ctx.hud.rect({x, y}, {x + w * u, y + h * u}, c);
    };
    auto text = [&](std::string_view value, float x, float y, float size, Vec4 color = white, TextAlign align = TextAlign::Left) {
        ctx.hud.text(*ctx.font, value, {x, y}, {.size = size * u, .color = color, .align = align, .shadow = true});
    };

    const auto seconds = static_cast<int>(std::ceil(m.time_left));
    const std::string clock = std::to_string(seconds / 60) + (seconds % 60 < 10 ? ":0" : ":") + std::to_string(seconds % 60);
    rect(center - 113 * u, 21 * u, 226, 59, panel);
    rect(center - 113 * u, 21 * u, 226, 2, sand);
    text(clock, center, 27 * u, 30, seconds <= 15 ? red : white, TextAlign::Center);
    text(std::to_string(m.score) + " / " + std::to_string(cfg.goal) + "  ELIMINATIONS",
         center, 59 * u, 12, muted, TextAlign::Center);
    rect(20 * u, 21 * u, 194, 59, panel);
    rect(20 * u, 21 * u, 2, 59, sand);
    text("IRON QUAY", 32 * u, 26 * u, 23, white);
    text("QUAY 07   /   SOLO SKIRMISH", 33 * u, 56 * u, 12, muted);

    rect(24 * u, bottom - 56 * u, 155, 71, panel);
    rect(24 * u, bottom + 12 * u, 155 * std::clamp(static_cast<float>(p.health) / static_cast<float>(cfg.max_health), 0.0f, 1.0f),
         3, p.health <= 30 ? red : sand);
    text(p.shield > 0 ? "SPAWN SHIELD" : "INTEGRITY", 37 * u, bottom - 46 * u, 12, muted);
    text(std::to_string(p.health), 37 * u, bottom - 29 * u, 29, p.health <= 30 ? red : white);

    const float ammo_x = screen.x - 181 * u;
    rect(ammo_x, bottom - 56 * u, 157, 71, panel);
    rect(ammo_x, bottom + 12 * u, 157, 3, sand);
    text(p.reload > 0 ? "RELOADING" : "PULSE CARBINE", ammo_x + 13 * u, bottom - 46 * u, 12, muted);
    text(std::to_string(p.ammo), ammo_x + 13 * u, bottom - 29 * u, 29, p.ammo <= 5 ? red : white);
    text("/ " + std::to_string(p.reserve), ammo_x + 64 * u, bottom - 20 * u, 17, muted);

    if (p.hurt_flash > 0) {
        const Vec4 tint{red.x, 0.11f, 0.07f, p.hurt_flash * 0.82f};
        rect(0, 0, screen.x / u, 6, tint);
        rect(0, screen.y - 5 * u, screen.x / u, 5, tint);
        rect(0, 0, 5, screen.y / u, tint);
        rect(screen.x - 5 * u, 0, 5, screen.y / u, tint);
    }

    if (!m.finished && p.health > 0) {
        const float gap = (p.aim ? 3.0f : 6.0f) + p.kick * 7.0f + (p.sprint ? 7.0f : 0.0f);
        const Vec4 crosshair = p.hit_flash > 0 ? sand : white;
        rect(center - (gap + 6) * u, middle - u, 6, 2, crosshair);
        rect(center + gap * u, middle - u, 6, 2, crosshair);
        rect(center - u, middle - (gap + 6) * u, 2, 6, crosshair);
        rect(center - u, middle + gap * u, 2, 6, crosshair);
        rect(center - u, middle - u, 2, 2, crosshair);
        if (cfg.round_seconds - m.time_left < 9) {
            text("WASD MOVE   /   SHIFT SPRINT   /   SPACE JUMP   /   RMB AIM   /   LMB FIRE   /   R RELOAD",
                 center, screen.y - 24 * u, 12, white, TextAlign::Center);
        }
        return;
    }

    rect(0, 0, screen.x / u, screen.y / u, {0.025f, 0.035f, 0.037f, m.finished ? 0.78f : 0.56f});
    const std::string_view title = m.finished ? (m.score >= cfg.goal ? "QUAY SECURED" : "TIME EXPIRED") : "SUIT REBOOT";
    text(title, center, middle - 52 * u, 49, sand, TextAlign::Center);
    if (m.finished) {
        text(std::to_string(m.score) + " eliminations  /  " + std::to_string(m.deaths) + " knockouts",
             center, middle + 13 * u, 20, white, TextAlign::Center);
        text("ENTER  PLAY AGAIN    /    ESC  EXIT", center, middle + 56 * u, 14, muted, TextAlign::Center);
    } else {
        text(std::to_string(static_cast<int>(std::ceil(p.respawn))), center, middle + 16 * u, 29, white, TextAlign::Center);
    }
}

class View final : public System {
public:
    View(Entity camera, Entity carbine) : camera_(camera), carbine_(carbine) {}

    void update(Context& ctx) override {
        const Tuning& cfg = *ctx.singleton<Tuning>();
        const Match& match = *ctx.singleton<Match>();
        ctx.world.each<const Player, const Transform, const CharacterController>(
            [&](const Player& p, const Transform& feet, const CharacterController& cc) {
                const bool active = p.health > 0 && !match.finished;
                const float blend = 1.0f - std::exp(-14.0f * ctx.time.delta);
                const float wanted_aim = active && p.aim && p.reload == 0 ? 1.0f : 0.0f;
                zoom_ += (wanted_aim - zoom_) * blend;
                const float moving = active ? std::clamp(length(Vec3{cc.velocity.x, 0, cc.velocity.z}) / cfg.walk_speed, 0.0f, 1.5f) : 0.0f;
                stride_ = std::fmod(stride_ + ctx.time.delta * (p.sprint ? 15.0f : 10.0f) * moving, 2.0f * std::numbers::pi_v<float>);
                const float bob = std::cos(stride_) * moving * (1.0f - zoom_) * (cc.on_ground ? 1.0f : 0.0f);
                const float recoil = p.kick * (p.aim ? 0.009f : 0.016f);
                auto& camera = *ctx.world.get<Transform>(camera_);
                camera.position = feet.position + Vec3{0, cfg.eye_height + bob * 0.014f - (p.health == 0 ? 0.62f : 0), 0};
                camera.rotation = Quat::from_axis_angle({0, 1, 0}, p.yaw)
                    * Quat::from_axis_angle({1, 0, 0}, p.pitch + recoil - (p.health == 0 ? 0.16f : 0));
                ctx.world.get<Camera>(camera_)->fov_y = radians(66.0f - zoom_ * 21.0f);

                const float reload = p.reload > 0 ? std::sin(std::numbers::pi_v<float> * (p.reload / cfg.reload_seconds)) : 0;
                auto& model = *ctx.world.get<Transform>(carbine_);
                model.position = {0.21f * (1.0f - zoom_) + bob * 0.025f,
                                  -0.21f + zoom_ * 0.132f + bob * 0.025f - reload * 0.20f - (p.sprint ? 0.08f : 0),
                                  -0.34f + p.kick * 0.072f};
                model.rotation = Quat::from_axis_angle({1, 0, 0}, recoil * 4.0f - reload * 0.6f)
                    * Quat::from_axis_angle({0, 0, 1}, bob * 0.035f - reload * 0.55f - (p.sprint ? 0.28f : 0));
                if (!active) model.position.y = -5;
                draw_hud(ctx, match, p, cfg);
            });
        cues_.read(ctx.world, [&](const Cue& cue) { present_cue(ctx, cue); });
    }

private:
    static void present_cue(Context& ctx, const Cue& cue) {
        std::string_view sound;
        PlayDesc desc{.volume = 0.40f};
        if (cue.kind == "fire" || cue.kind == "enemy") {
            const bool enemy = cue.kind == "enemy";
            ctx.debug.line(cue.from, cue.to, enemy ? red : sand, {.seconds = 0.055f});
            if (!enemy) ctx.debug.cross(cue.from, 0.085f, sand, {.seconds = 0.035f});
            sound = "sfx/pulse.wav";
            if (enemy) desc = {.volume = 0.23f, .pitch = 0.68f, .spatial = true,
                               .position = cue.from, .min_distance = 3, .max_distance = 30};
        } else if (cue.kind == "hit" || cue.kind == "eliminate") {
            const bool eliminated = cue.kind == "eliminate";
            ctx.debug.cross(cue.to, eliminated ? 0.40f : 0.11f, sand, {.seconds = eliminated ? 0.16f : 0.07f});
            sound = eliminated ? "sfx/clear.wav" : "sfx/hit.wav";
        } else if (cue.kind == "reload" || cue.kind == "ready") {
            sound = "sfx/click.wav";
            desc.pitch = cue.kind == "ready" ? 1.24f : 0.86f;
        } else if (cue.kind == "hurt" || cue.kind == "down") {
            sound = "sfx/damage.wav";
            desc.pitch = cue.kind == "down" ? 0.69f : 1.0f;
        }
        if (!sound.empty()) ctx.audio->play(ctx.audio_service().sound(sound), desc);
    }

    Entity camera_, carbine_;
    float zoom_ = 0, stride_ = 0;
    EventReader<Cue> cues_;
};

void carbine_model(Context& ctx, Entity root) {
    const auto material = [&](Vec4 color, float roughness, float metal, Vec3 emission = {}) {
        return ctx.materials().create_material({.base_color = color, .roughness = roughness, .metallic = metal, .emissive = emission});
    };
    const auto dark = material({0.050f, 0.067f, 0.071f, 1}, 0.44f, 0.35f);
    const auto shell = material({0.26f, 0.25f, 0.23f, 1}, 0.58f, 0.29f);
    const auto brass = material({0.66f, 0.43f, 0.16f, 1}, 0.38f, 0.35f);
    const auto light = material({0.71f, 0.83f, 0.72f, 1}, 0.33f, 0, {0.55f, 0.88f, 0.54f});
    const auto glove = material({0.12f, 0.142f, 0.119f, 1}, 0.86f, 0.0f);
    const auto part = [&](Vec3 position, Vec3 scale, MaterialHandle surface, Quat rotation = {}) {
        ctx.world.create(Transform{.position = position, .rotation = rotation, .scale = scale},
                         Parent{root}, MeshRenderer{ctx.meshes.cube, surface});
    };
    part({0, 0, -0.09f}, {0.15f, 0.115f, 0.36f}, shell);
    part({0, 0.052f, -0.15f}, {0.116f, 0.041f, 0.35f}, dark);
    part({0, -0.018f, -0.31f}, {0.114f, 0.083f, 0.17f}, shell);
    part({0, -0.010f, -0.42f}, {0.086f, 0.061f, 0.14f}, dark);
    part({0, -0.01f, -0.495f}, {0.112f, 0.074f, 0.053f}, dark);
    part({0, -0.093f, -0.06f}, {0.103f, 0.145f, 0.099f}, dark, Quat::from_axis_angle({1, 0, 0}, -0.27f));
    part({0, 0.013f, 0.100f}, {0.13f, 0.084f, 0.10f}, dark);
    part({0, 0.073f, -0.37f}, {0.019f, 0.043f, 0.032f}, brass);
    part({0, 0.096f, -0.37f}, {0.014f, 0.012f, 0.022f}, light);
    for (const float x : {-0.045f, 0.045f}) {
        part({x, 0.082f, 0.041f}, {0.030f, 0.046f, 0.031f}, dark);
        part({x, 0.086f, 0.057f}, {0.010f, 0.013f, 0.008f}, brass);
    }
    for (int i = 0; i < 4; ++i) {
        part({-0.076f, 0.025f, -0.14f - static_cast<float>(i) * 0.035f}, {0.012f, 0.033f, 0.014f}, brass);
    }
    part({0.068f, -0.107f, -0.015f}, {0.106f, 0.145f, 0.145f}, glove, Quat::from_axis_angle({1, 0, 0}, -0.25f));
    part({0.110f, -0.151f, 0.127f}, {0.128f, 0.151f, 0.240f}, dark, Quat::from_axis_angle({0, 0, 1}, 0.34f));
    part({-0.059f, -0.075f, -0.260f}, {0.092f, 0.10f, 0.12f}, glove);
    part({-0.117f, -0.155f, -0.115f}, {0.11f, 0.11f, 0.255f}, dark, Quat::from_axis_angle({1, 0, 0}, -0.42f));
}

} // namespace

void build_presentation(Context& ctx) {
    ctx.sun = {.direction = {-0.58f, -0.68f, 0.43f}, .color = {1.0f, 0.83f, 0.64f}, .intensity = 2.45f};
    ctx.environment = {.sky = {0.38f, 0.53f, 0.68f}, .ground = {0.31f, 0.29f, 0.24f},
                       .ambient = 0.56f, .exposure = 1.00f, .aerial_extinction = 0.0025f, .aerial_start_m = 17};
    ctx.sky = ctx.materials().load_material("materials/quay_sky.material");
    const Entity camera = ctx.world.create(Transform{}, Camera{.fov_y = radians(66), .near_plane = 0.055f, .far_plane = 160});
    const Entity carbine = ctx.world.create(Transform{.scale = {0.83f, 0.83f, 0.83f}}, Parent{camera});
    carbine_model(ctx, carbine);
    ctx.add_system<View>(Phase::PostUpdate, camera, carbine);
}

} // namespace quay
