#pragma once

namespace astral { class Context; }

namespace sprint {

struct Car;
struct Race;
struct Tuning;

void draw_hud(astral::Context& ctx, const Car& player, const Race& race, const Tuning& tuning, bool traffic_ahead);

} // namespace sprint
