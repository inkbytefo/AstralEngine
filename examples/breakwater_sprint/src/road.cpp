#include "road.hpp"

#include "features/race/race.hpp"

#include <algorithm>
#include <cmath>

namespace sprint {

using namespace astral;

Vec3 RoadFrame::forward() const { return {-std::sin(yaw), 0, -std::cos(yaw)}; }
Vec3 RoadFrame::point(float lateral, float elevation) const {
    return center + Vec3{std::cos(yaw) * lateral, elevation, -std::sin(yaw) * lateral};
}

namespace {

constexpr float sample_spacing = 2.0f;

float road_yaw(float station, float distance) {
    const float s = std::clamp(station, 0.0f, distance);
    const float ease = std::clamp((s - 22.0f) / 95.0f, 0.0f, 1.0f);
    return ease * (0.52f * std::sin(s / 99.0f) - 0.42f * std::sin(s / 191.0f) + 0.11f * std::sin(s / 37.0f));
}

void ribbon(MeshData& mesh, const Road& road, float first, float last, float left, float right, float height) {
    const auto intervals = std::max(1, static_cast<int>(std::ceil((last - first) / sample_spacing)));
    const auto base = static_cast<std::uint32_t>(mesh.vertices.size());
    for (int i = 0; i <= intervals; ++i) {
        const float station = std::lerp(first, last, static_cast<float>(i) / static_cast<float>(intervals));
        const RoadFrame frame = road.at(station);
        mesh.vertices.push_back({frame.point(left, height), {0, 1, 0}, {left, station}});
        mesh.vertices.push_back({frame.point(right, height), {0, 1, 0}, {right, station}});
        if (i == intervals) break;
        const auto index = base + static_cast<std::uint32_t>(i) * 2u;
        mesh.indices.insert(mesh.indices.end(), {index, index + 1, index + 2, index + 1, index + 3, index + 2});
    }
}

void draw(Context& ctx, const MeshData& mesh, MaterialHandle material) {
    ctx.world.create(Transform{}, MeshRenderer{ctx.materials().create_mesh(mesh), material});
}

MaterialHandle paint(Context& ctx, Vec4 color, Vec3 emission = {}) {
    return ctx.materials().create_material({.base_color = color, .roughness = 0.84f, .emissive = emission});
}

void box(Context& ctx, const RoadFrame& frame, Vec3 offset, Vec3 size, MaterialHandle material) {
    ctx.world.create(Transform{.position = frame.point(offset.x, offset.y) - frame.forward() * offset.z,
                               .rotation = Quat::from_axis_angle({0, 1, 0}, frame.yaw), .scale = size},
                     MeshRenderer{ctx.meshes.cube, material});
}

} // namespace

Road::Road(float distance, float margin) : start_(-margin - 20), end_(distance + margin + 20) {
    const auto intervals = static_cast<std::size_t>(std::ceil((end_ - start_) / sample_spacing));
    samples_.reserve(intervals + 1);
    Vec3 center{0, 0, -start_};
    for (std::size_t i = 0; i <= intervals; ++i) {
        const float station = start_ + static_cast<float>(i) * sample_spacing;
        samples_.push_back({center, road_yaw(station, distance)});
        const RoadFrame midpoint{center, road_yaw(station + sample_spacing * 0.5f, distance)};
        center += midpoint.forward() * sample_spacing;
    }
}

RoadFrame Road::at(float station) const {
    const float sample = (std::clamp(station, start_, end_) - start_) / sample_spacing;
    const auto index = std::min(static_cast<std::size_t>(sample), samples_.size() - 2);
    const float fraction = sample - static_cast<float>(index);
    return {lerp(samples_[index].center, samples_[index + 1].center, fraction),
            std::lerp(samples_[index].yaw, samples_[index + 1].yaw, fraction)};
}

void build_road(Context& ctx, const Road& road, const Tuning& tune) {
    const auto asphalt = ctx.materials().load_material("materials/road.material");
    const auto concrete = ctx.materials().load_material("materials/concrete.material");
    const auto ochre = paint(ctx, {0.72f, 0.48f, 0.19f, 1});
    const auto chalk = paint(ctx, {0.67f, 0.73f, 0.72f, 1});
    const auto steel = paint(ctx, {0.115f, 0.15f, 0.17f, 1});
    const auto water = paint(ctx, {0.075f, 0.20f, 0.25f, 1});
    const auto slate = paint(ctx, {0.27f, 0.30f, 0.29f, 1});
    const auto lamp = paint(ctx, {0.74f, 0.57f, 0.31f, 1}, {0.55f, 0.28f, 0.06f});
    const float edge = tune.road_half_width;
    const float start = road.start(), end = road.end();

    MeshData deck, shoulder, white, yellow, barrier;
    ribbon(deck, road, start, end, -edge, edge, 0);
    for (const float side : {-1.0f, 1.0f}) {
        const float inside = side * edge, outside = side * (edge + 2.4f);
        ribbon(shoulder, road, start, end, std::min(inside, outside), std::max(inside, outside), -0.025f);
        const float rail = side * (edge + 0.36f);
        ribbon(barrier, road, start, end, rail - 0.19f, rail + 0.19f, 0.43f);
        const float boundary = side * (edge - 0.15f);
        ribbon(white, road, start, end, boundary - 0.055f, boundary + 0.055f, 0.025f);
        const float division = side * edge * 0.5f;
        for (float s = start; s < end; s += 10.0f) {
            ribbon(white, road, s, std::min(s + 4.2f, end), division - 0.057f, division + 0.057f, 0.026f);
        }
        const float centre = side * 0.13f;
        ribbon(yellow, road, start, end, centre - 0.047f, centre + 0.047f, 0.026f);
    }
    ribbon(white, road, -0.55f, 0.0f, 0, edge, 0.035f);
    for (int tile = 0; tile < 16; ++tile) {
        const float x = -edge + 2 * edge * static_cast<float>(tile) / 16.0f;
        const float width = 2 * edge / 16.0f;
        const float s = tune.distance + (tile % 2 == 0 ? -0.45f : 0.0f);
        ribbon(white, road, s, s + 0.45f, x, x + width, 0.035f);
    }
    draw(ctx, deck, asphalt);
    draw(ctx, shoulder, concrete);
    draw(ctx, white, chalk);
    draw(ctx, yellow, ochre);
    draw(ctx, barrier, steel);

    const RoadFrame harbour = road.at(tune.distance * 0.5f);
    box(ctx, {harbour.center, 0}, {0, -1.9f, 0}, {2600, 0.6f, 3100}, water);
    for (float s = -45; s < tune.distance + 70; s += 51.0f) {
        const RoadFrame frame = road.at(s);
        for (const float side : {-1.0f, 1.0f}) {
            box(ctx, frame, {side * (edge + 0.36f), 0.22f, 0}, {0.36f, 0.46f, 0.45f}, steel);
            box(ctx, frame, {side * (edge + 0.37f), 0.46f, 0}, {0.18f, 0.10f, 0.45f}, ochre);
        }
        if (static_cast<int>(s + 45) % 102 == 0) {
            box(ctx, frame, {edge + 1.45f, 2.8f, 0}, {0.19f, 5.6f, 0.22f}, steel);
            box(ctx, frame, {edge + 0.86f, 5.54f, 0}, {1.44f, 0.11f, 0.34f}, lamp);
        }
    }
    for (float s = -20; s < tune.distance + 170; s += 71.0f) {
        const RoadFrame frame = road.at(s);
        const float variation = std::sin(s * 0.042f);
        box(ctx, frame, {31.0f, 1.3f + variation, 0}, {36, 7 + 2 * variation, 70}, concrete);
        box(ctx, frame, {51, 6 + 3 * variation, 7}, {39, 16 + 4 * variation, 63}, slate);
        box(ctx, frame, {-20.0f, -0.4f, 0}, {17, 2.1f, 24}, slate);
    }

    for (const float station : {0.0f, tune.distance}) {
        const RoadFrame gate = road.at(station);
        for (const float side : {-1.0f, 1.0f}) {
            box(ctx, gate, {side * (edge + 0.85f), 2.80f, 0}, {0.66f, 5.6f, 0.65f}, steel);
        }
        box(ctx, gate, {0, 5.62f, 0}, {2 * edge + 2.46f, 0.8f, 0.75f}, ochre);
        box(ctx, gate, {0, 5.52f, 0.39f}, {2 * edge - 0.50f, 0.10f, 0.08f}, lamp);
    }
}

} // namespace sprint
