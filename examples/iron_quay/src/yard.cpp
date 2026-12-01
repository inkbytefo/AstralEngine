#include "game.hpp"

#include "features/skirmish/skirmish.hpp"

#include <algorithm>
#include <array>
#include <cmath>

namespace quay {

using namespace astral;

namespace {

// The player capsule remains on layer 0. Pulse shots see cover and robot bodies on layer 1.
constexpr std::uint8_t arena_layer = 1;

MaterialHandle paint(Context& ctx, Vec4 color, float roughness = 0.79f, float metal = 0, Vec3 emission = {},
                     TextureHandle grain = {}, float tile_m = 2.5f) {
    return ctx.materials().create_material({.base_color = color, .roughness = roughness, .metallic = metal,
        .emissive = emission, .base_color_texture = grain,
        .mapping = {.projection = TextureProjection::Triplanar, .tile_size_m = tile_m}});
}

TextureHandle surface_grain(Context& ctx) {
    if (!ctx.renderer) return {};
    constexpr std::uint32_t side = 128;
    constexpr float circle = 2 * std::numbers::pi_v<float>;
    ImageData image{.width = side, .height = side, .rgba = std::vector<std::uint8_t>(side * side * 4, 255), .srgb = false};
    std::uint32_t noise = 418733;
    for (std::uint32_t y = 0; y < side; ++y) {
        for (std::uint32_t x = 0; x < side; ++x) {
            noise = noise * 1664525u + 1013904223u;
            const float u = static_cast<float>(x) * circle / side, v = static_cast<float>(y) * circle / side;
            const float mottling = std::sin(2 * u + 3 * v) * std::cos(4 * v - u) * 18.0f
                                 + std::sin(5 * u - 4 * v) * std::cos(v + 2 * u) * 13.0f;
            const float grit = static_cast<float>((noise >> 24) & 63u) * 0.56f;
            const auto value = static_cast<std::uint8_t>(std::clamp(172.0f + mottling + grit, 0.0f, 255.0f));
            const std::size_t i = (std::size_t{y} * side + x) * 4;
            image.rgba[i] = image.rgba[i + 1] = image.rgba[i + 2] = value;
        }
    }
    return ctx.renderer->create_texture(image);
}

// Art details use shared cube geometry. Only the enclosing hull of each cover object enters physics.
void box(Context& ctx, Vec3 center, Vec3 size, MaterialHandle material, bool solid = false, Quat rotation = {}) {
    if (solid) {
        ctx.world.create(Transform{.position = center, .rotation = rotation},
                         RigidBody{.desc = {.shape = ShapeDesc::box(size * 0.5f), .motion = MotionType::Static, .layer = arena_layer}});
    }
    if (ctx.device) {
        ctx.world.create(Transform{.position = center, .rotation = rotation, .scale = size},
                         MeshRenderer{ctx.meshes.cube, material});
    }
}

void container(Context& ctx, Vec3 base, float length, MaterialHandle panels, MaterialHandle trim, MaterialHandle brass) {
    constexpr float width = 2.55f, height = 2.74f;
    box(ctx, base + Vec3{0, height * 0.5f, 0}, {width, height, length}, panels, true);
    if (!ctx.device) return;
    for (const float side : {-1.0f, 1.0f}) {
        const float x = side * width * 0.5f;
        for (float z = -length * 0.5f + 0.32f; z < length * 0.5f - 0.2f; z += 0.31f) {
            box(ctx, base + Vec3{x, 1.36f, z}, {0.09f, 2.44f, 0.087f}, panels);
        }
        for (const float y : {0.08f, height - 0.08f}) {
            box(ctx, base + Vec3{x, y, 0}, {0.17f, 0.17f, length + 0.10f}, trim);
        }
        for (const float end : {-1.0f, 1.0f}) {
            box(ctx, base + Vec3{x, height * 0.5f, end * length * 0.5f},
                {0.19f, height, 0.22f}, trim);
            box(ctx, base + Vec3{side * 0.61f, 1.35f, end * (length * 0.5f + 0.026f)},
                {0.055f, 2.35f, 0.06f}, trim);
            box(ctx, base + Vec3{side * 0.62f, 0.85f, end * (length * 0.5f + 0.042f)},
                {0.38f, 0.078f, 0.075f}, brass);
        }
    }
    for (const float end : {-1.0f, 1.0f}) {
        box(ctx, base + Vec3{0, height * 0.5f, end * (length * 0.5f + 0.012f)}, {0.045f, 2.58f, 0.052f}, trim);
    }
}

void crate(Context& ctx, Vec3 base, Vec3 size, MaterialHandle panel, MaterialHandle trim) {
    box(ctx, base + Vec3{0, size.y * 0.5f, 0}, size, panel, true);
    for (const float x : {-0.39f, 0.39f}) {
        for (const float z : {-0.5f, 0.5f}) {
            box(ctx, base + Vec3{x * size.x, size.y * 0.5f, z * size.z}, {0.12f, size.y, 0.08f}, trim);
        }
    }
}

void sentinel(Context& ctx, Vec3 home, Vec3 patrol, float reaction, int health,
              MaterialHandle armor, MaterialHandle joints, MaterialHandle light) {
    const Entity root = ctx.world.create(Transform{.position = home},
        RigidBody{.desc = {.shape = ShapeDesc::box({0.38f, 0.91f, 0.31f}), .motion = MotionType::Kinematic, .layer = arena_layer}},
        Sentinel{.home = home, .patrol = patrol, .health = health, .attack = reaction, .offset = reaction});
    if (!ctx.device) return;
    const auto part = [&](Vec3 local, Vec3 size, MaterialHandle material, Quat rotation = {}) {
        ctx.world.create(Transform{.position = local, .rotation = rotation, .scale = size},
                         Parent{root}, MeshRenderer{ctx.meshes.cube, material});
    };
    part({0, 0.20f, 0}, {0.62f, 0.48f, 0.49f}, armor);
    part({0, 0.52f, 0}, {0.25f, 0.14f, 0.25f}, joints);
    part({0, 0.68f, -0.03f}, {0.39f, 0.28f, 0.37f}, armor);
    part({0, 0.70f, -0.226f}, {0.29f, 0.068f, 0.029f}, light);
    part({0, 0.28f, -0.254f}, {0.25f, 0.048f, 0.028f}, light);
    part({0, -0.11f, 0.01f}, {0.49f, 0.19f, 0.39f}, joints);
    part({0, 0.20f, 0.27f}, {0.43f, 0.36f, 0.15f}, joints);
    for (const float side : {-1.0f, 1.0f}) {
        part({side * 0.35f, 0.28f, 0.01f}, {0.20f, 0.29f, 0.34f}, armor);
        part({side * 0.36f, 0.11f, -0.22f}, {0.14f, 0.14f, 0.47f}, joints);
        part({side * 0.18f, -0.45f, 0}, {0.24f, 0.48f, 0.28f}, armor);
        part({side * 0.18f, -0.75f, -0.08f}, {0.25f, 0.20f, 0.39f}, joints);
    }
}

void gantry(Context& ctx, MaterialHandle steel, MaterialHandle orange, MaterialHandle lamp) {
    for (const float x : {-15.5f, 15.5f}) {
        for (const float z : {-14.5f, -21.5f}) {
            box(ctx, {x, 5.45f, z}, {0.58f, 10.9f, 0.68f}, steel, true);
            box(ctx, {x, 0.40f, z}, {1.40f, 0.80f, 1.40f}, orange, true);
        }
        for (const float side : {-1.0f, 1.0f}) {
            box(ctx, {x, 8.7f, -18}, {0.33f, 8.9f, 0.30f}, steel, false,
                Quat::from_axis_angle({1, 0, 0}, side * 0.89f));
        }
    }
    for (const float z : {-14.5f, -21.5f}) {
        box(ctx, {0, 10.9f, z}, {33.0f, 0.43f, 0.66f}, steel);
        box(ctx, {0, 13.2f, z}, {33.0f, 0.39f, 0.56f}, orange);
        for (int bay = -4; bay <= 4; ++bay) {
            const float x = static_cast<float>(bay) * 3.3f;
            box(ctx, {x, 12.05f, z}, {0.24f, 4.0f, 0.29f}, steel, false,
                Quat::from_axis_angle({0, 0, 1}, bay % 2 == 0 ? -0.95f : 0.95f));
        }
    }
    box(ctx, {2.3f, 10.7f, -18}, {2.3f, 0.64f, 8.0f}, orange);
    box(ctx, {2.3f, 8.60f, -18}, {0.095f, 3.9f, 0.095f}, steel);
    box(ctx, {2.3f, 6.47f, -18}, {0.82f, 0.39f, 0.45f}, orange);
    for (const float x : {-11.5f, -4.3f, 4.3f, 11.5f}) {
        box(ctx, {x, 10.56f, -14.5f}, {1.1f, 0.1f, 0.33f}, lamp);
    }
}

} // namespace

void build_yard(Context& ctx) {
    const TextureHandle grain = surface_grain(ctx);
    const MaterialHandle concrete = paint(ctx, {0.24f, 0.26f, 0.25f, 1}, 0.94f, 0, {}, grain, 3.6f);
    const MaterialHandle asphalt = paint(ctx, {0.12f, 0.145f, 0.15f, 1}, 0.95f, 0, {}, grain, 2.1f);
    const MaterialHandle steel = paint(ctx, {0.075f, 0.10f, 0.11f, 1}, 0.62f, 0.42f);
    const MaterialHandle ivory = paint(ctx, {0.64f, 0.59f, 0.46f, 1});
    const MaterialHandle ochre = paint(ctx, {0.62f, 0.35f, 0.12f, 1}, 0.67f, 0.21f);
    const MaterialHandle oxide = paint(ctx, {0.42f, 0.12f, 0.075f, 1}, 0.75f, 0.18f, {}, grain);
    const MaterialHandle petrol = paint(ctx, {0.10f, 0.25f, 0.27f, 1}, 0.69f, 0.26f, {}, grain);
    const MaterialHandle amber = paint(ctx, {0.93f, 0.57f, 0.23f, 1}, 0.4f, 0, {1.0f, 0.24f, 0.02f});
    const MaterialHandle lamp = paint(ctx, {0.67f, 0.75f, 0.74f, 1}, 0.4f, 0, {0.44f, 0.62f, 0.68f});

    box(ctx, {0, -0.35f, 0}, {37, 0.70f, 52}, concrete, true);
    box(ctx, {0, 0.008f, 0}, {8.9f, 0.013f, 51.0f}, asphalt);
    for (const float x : {-18.4f, 18.4f}) {
        box(ctx, {x, 1.23f, 0}, {0.72f, 2.46f, 52.0f}, concrete, true);
        box(ctx, {x, 2.53f, 0}, {0.90f, 0.15f, 52.0f}, steel);
        for (int z = -22; z <= 22; z += 4) {
            box(ctx, {x, 1.10f, static_cast<float>(z)}, {0.88f, 2.20f, 0.35f}, steel);
        }
    }
    for (const float z : {-25.85f, 25.85f}) {
        box(ctx, {0, 1.28f, z}, {37, 2.56f, 0.7f}, concrete, true);
        box(ctx, {0, 2.63f, z}, {37, 0.14f, 0.82f}, steel);
    }
    for (float z = -23; z <= 24; z += 3.0f) {
        for (const float x : {-3.7f, 3.7f}) box(ctx, {x, 0.014f, z}, {0.10f, 0.016f, 1.62f}, ivory);
    }
    for (const float x : {-8.2f, 8.2f}) {
        box(ctx, {x, 0.01f, 0}, {0.095f, 0.019f, 50.0f}, ochre);
    }

    container(ctx, {-5.8f, 0, 9.1f}, 8.3f, petrol, steel, ochre);
    container(ctx, {-5.8f, 2.74f, 9.1f}, 8.3f, ivory, steel, ochre);
    container(ctx, {5.8f, 0, 9.1f}, 10.2f, oxide, steel, ochre);
    container(ctx, {5.8f, 0, -6.8f}, 9.2f, petrol, steel, ochre);
    container(ctx, {5.8f, 2.74f, -6.8f}, 8.4f, oxide, steel, ochre);
    container(ctx, {-5.8f, 0, -8.3f}, 9.2f, oxide, steel, ochre);
    container(ctx, {-11.8f, 0, -21.2f}, 5.5f, petrol, steel, ochre);
    container(ctx, {11.8f, 0, 20.5f}, 7.1f, ivory, steel, ochre);
    container(ctx, {5.7f, 0, -20.5f}, 5.5f, oxide, steel, ochre);
    container(ctx, {-5.7f, 0, -19.4f}, 6.2f, petrol, steel, ochre);

    crate(ctx, {5.8f, 0, 15.3f}, {2.4f, 1.32f, 2.8f}, ochre, steel);
    crate(ctx, {-2.7f, 0, 3.6f}, {1.4f, 1.16f, 2.35f}, ochre, steel);
    crate(ctx, {2.75f, 0, -8.0f}, {1.6f, 1.35f, 2.2f}, ivory, steel);
    crate(ctx, {-12.9f, 0, 5.0f}, {2.8f, 1.35f, 2.4f}, petrol, steel);
    crate(ctx, {12.5f, 0, -8.5f}, {2.4f, 1.45f, 2.7f}, ochre, steel);
    crate(ctx, {-13.0f, 0, 16.0f}, {2.2f, 1.7f, 2.6f}, oxide, steel);
    crate(ctx, {-2.2f, 0, -17.6f}, {3.1f, 1.3f, 1.8f}, petrol, steel);

    gantry(ctx, steel, ochre, lamp);
    if (ctx.device) {
        const MaterialHandle water = paint(ctx, {0.092f, 0.165f, 0.197f, 1}, 0.36f, 0.1f);
        box(ctx, {0, -0.87f, -29}, {280, 0.11f, 210}, water);
        for (const Vec3 building : std::array<Vec3, 5>{{{-39, 3, -43}, {-28, 5, -61}, {14, 4, -71}, {25, 5, -66}, {40, 8, -51}}}) {
            box(ctx, building, {7, 2 * building.y, 9}, steel);
            box(ctx, building + Vec3{0, building.y, 0}, {7.7f, 0.36f, 9.7f}, concrete);
        }
    }

    const int hp = ctx.singleton<Tuning>()->bot_health;
    sentinel(ctx, {0, 0.91f, -4.4f}, {-2.5f, 0.91f, -5.7f}, 0.48f, hp, oxide, steel, amber);
    sentinel(ctx, {-10.5f, 0.91f, -11.3f}, {-10.5f, 0.91f, 8.5f}, 0.75f, hp, oxide, steel, amber);
    sentinel(ctx, {10.5f, 0.91f, 5.5f}, {10.5f, 0.91f, -14.2f}, 0.85f, hp, oxide, steel, amber);
    sentinel(ctx, {2.4f, 0.91f, -23.4f}, {-2.2f, 0.91f, -21.1f}, 0.67f, hp, oxide, steel, amber);
    sentinel(ctx, {-16.8f, 0.91f, -3.2f}, {-16.8f, 0.91f, 13.2f}, 1.15f, hp, oxide, steel, amber);
}

} // namespace quay
