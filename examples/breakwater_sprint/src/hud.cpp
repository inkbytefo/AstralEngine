#include "hud.hpp"

#include "features/race/race.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace sprint {

using namespace astral;

void draw_hud(Context& ctx, const Car& p, const Race& r, const Tuning& cfg, bool traffic_ahead) {
    if (!ctx.font) return;
    constexpr Vec4 cream{0.96f, 0.94f, 0.88f, 1}, muted{0.74f, 0.78f, 0.77f, 1};
    constexpr Vec4 gold{0.96f, 0.71f, 0.38f, 1}, danger{0.98f, 0.44f, 0.29f, 1};
    constexpr Vec4 pale_blue{0.64f, 0.87f, 0.91f, 1}, panel{0.044f, 0.055f, 0.057f, 0.92f};
    const Vec2 screen = ctx.screen_size();
    const float unit = std::max(0.01f, std::min(screen.x / 1100, screen.y / 720));
    const float x = screen.x * 0.5f, y = screen.y * 0.5f, bottom = screen.y - 32 * unit;
    const auto box = [&](float left, float top, float w, float h, Vec4 color) {
        ctx.hud.rect({left, top}, {left + w * unit, top + h * unit}, color);
    };
    const auto label = [&](std::string_view text, float left, float top, float size, Vec4 color,
                           TextAlign align = TextAlign::Left) {
        ctx.hud.text(*ctx.font, text, {left, top}, {.size = size * unit, .color = color, .align = align, .shadow = true});
    };
    const auto rank = std::to_string(r.position) + " / " + std::to_string(r.entrants);
    const float progress = std::clamp(p.station / cfg.distance, 0.0f, 1.0f);
    const auto left = static_cast<int>(std::ceil(std::max(0.0f, cfg.distance - p.station)));
    const int elapsed_cs = static_cast<int>(r.elapsed * 100);
    char time[24];
    std::snprintf(time, sizeof(time), "%d:%02d.%02d", elapsed_cs / 6000, elapsed_cs / 100 % 60, elapsed_cs % 100);

    box(24 * unit, 22 * unit, 224, 58, panel);
    box(24 * unit, 22 * unit, 2, 58, gold);
    label("BREAKWATER SPRINT", 36 * unit, 28 * unit, 20, cream);
    label(time, 36 * unit, 53 * unit, 17, muted);
    box(x - 120 * unit, 22 * unit, 240, 55, panel);
    label(std::to_string(left) + " m TO FINISH", x, 31 * unit, 17, cream, TextAlign::Center);
    box(x - 105 * unit, 61 * unit, 210, 3, muted);
    box(x - 105 * unit, 61 * unit, 210 * progress, 3, gold);
    box(screen.x - 142 * unit, 22 * unit, 118, 68, panel);
    label("POSITION", screen.x - 83 * unit, 30 * unit, 12, muted, TextAlign::Center);
    label(rank, screen.x - 83 * unit, 44 * unit, 28, cream, TextAlign::Center);

    box(24 * unit, bottom - 88 * unit, 180, 88, panel);
    label(std::to_string(static_cast<int>(std::lround(p.speed * 3.6f))), 36 * unit, bottom - 80 * unit, 38, cream);
    label("KM/H", 132 * unit, bottom - 63 * unit, 13, muted);
    label(p.boosting ? "BOOST" : "NITRO", 36 * unit, bottom - 32 * unit, 12, p.boosting ? pale_blue : muted);
    box(36 * unit, bottom - 13 * unit, 156, 4, {0.31f, 0.37f, 0.37f, 1});
    box(36 * unit, bottom - 13 * unit, 156 * p.nitro, 4, pale_blue);

    if (!r.finished && r.countdown == 0) {
        if (p.impact > 0) {
            label("IMPACT", x, 102 * unit, 19, danger, TextAlign::Center);
        } else if (p.lane < -0.6f) {
            label("ONCOMING LANE", x, 102 * unit, 18, danger, TextAlign::Center);
        } else if (traffic_ahead) {
            label("TRAFFIC AHEAD", x, 102 * unit, 18, gold, TextAlign::Center);
        } else if (p.drifting) {
            label("DRIFT", x, 102 * unit, 18, cream, TextAlign::Center);
        }
    }

    if (r.finished) {
        box(0, 0, screen.x / unit, screen.y / unit, {0.025f, 0.04f, 0.043f, 0.70f});
        label("FINISH", x, y - 104 * unit, 50, gold, TextAlign::Center);
        label(rank + "   ·   " + time, x, y - 31 * unit, 32, cream, TextAlign::Center);
        label(std::to_string(r.impacts) + " impacts", x, y + 18 * unit, 17, muted, TextAlign::Center);
        label("ENTER / R  RESTART     ESC  EXIT", x, y + 78 * unit, 15, cream, TextAlign::Center);
        return;
    }
    if (r.countdown > 0 || r.elapsed < 0.65f) {
        const std::string launch = r.countdown > 0 ? std::to_string(static_cast<int>(std::ceil(r.countdown))) : "GO";
        label(launch, x, y - 120 * unit, 64, gold, TextAlign::Center);
    }
    if (r.elapsed < 7.0f) {
        box(x - 253 * unit, screen.y - 28 * unit, 506, 21, panel);
        label("W / S  PEDALS     A / D  STEER     SPACE  HANDBRAKE     SHIFT  NITRO     R  RESTART",
              x, screen.y - 25 * unit, 12, cream, TextAlign::Center);
    }
}

} // namespace sprint
