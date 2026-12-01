#pragma once

#include <astral/app/app.hpp>

#include <vector>

namespace sprint {

struct Tuning;

struct RoadFrame {
    astral::Vec3 center;
    float yaw;

    [[nodiscard]] astral::Vec3 forward() const;
    [[nodiscard]] astral::Vec3 point(float lateral, float elevation = 0) const;
};

/// Polyline sampling by distance in metres. Includes the lead-in and the runoff for traffic.
class Road {
public:
    Road(float distance, float margin);
    [[nodiscard]] RoadFrame at(float station) const;
    [[nodiscard]] float start() const { return start_; }
    [[nodiscard]] float end() const { return end_; }
private:
    float start_, end_;
    std::vector<RoadFrame> samples_;
};

void build_road(astral::Context& ctx, const Road& road, const Tuning& tune);

} // namespace sprint
