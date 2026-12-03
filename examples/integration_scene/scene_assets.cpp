#include "scene_assets.hpp"

#include "astral/app/asset_render_bridge.hpp"
#include "astral/assets/importers.hpp"
#include "astral/world/components.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

namespace astral::integration {

namespace {

void append_u32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
}

void float_rgb_to_rgbe(float r, float g, float b, uint8_t out[4]) noexcept {
    const float v = std::max({r, g, b});
    if (v < 1e-32f) {
        out[0] = out[1] = out[2] = out[3] = 0U;
        return;
    }
    int e = 0;
    const float m = std::frexp(v, &e) * 256.0f / v;
    out[0] = static_cast<uint8_t>(std::clamp(r * m, 0.0f, 255.0f));
    out[1] = static_cast<uint8_t>(std::clamp(g * m, 0.0f, 255.0f));
    out[2] = static_cast<uint8_t>(std::clamp(b * m, 0.0f, 255.0f));
    out[3] = static_cast<uint8_t>(std::clamp(e + 128, 0, 255));
}

std::vector<uint8_t> build_studio_hdri_bytes() {
    constexpr uint32_t kW = 64U;
    constexpr uint32_t kH = 32U;
    const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 32 +X 64\n";
    std::vector<uint8_t> out(header.begin(), header.end());
    out.reserve(out.size() + kW * kH * 4U);
    for (uint32_t y = 0U; y < kH; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kH);
        const float theta = v * math::kPi;
        const float cy = std::cos(theta);
        const float sy = std::sin(theta);
        for (uint32_t x = 0U; x < kW; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kW);
            const float phi = (u - 0.5f) * 2.0f * math::kPi;
            const float dx = sy * std::cos(phi);
            const float dz = sy * std::sin(phi);
            const float overhead = std::pow(std::max(cy, 0.0f), 5.0f) * 4.5f;
            const float rim = std::pow(std::max(-dz, 0.0f), 3.0f) * 1.1f;
            float r = 0.24f + overhead * 1.02f + rim * 0.90f + std::max(dx, 0.0f) * 0.25f;
            float g = 0.26f + overhead * 0.98f + rim * 0.96f + std::max(-dx, 0.0f) * 0.20f;
            float b = 0.30f + overhead * 0.92f + rim * 1.12f;
            if (cy < 0.0f) {
                const float gnd = std::min(-cy, 1.0f);
                r *= (1.0f - 0.55f * gnd);
                g *= (1.0f - 0.55f * gnd);
                b *= (1.0f - 0.55f * gnd);
            }
            uint8_t rgbe[4]{};
            float_rgb_to_rgbe(r, g, b, rgbe);
            out.insert(out.end(), rgbe, rgbe + 4);
        }
    }
    return out;
}

std::vector<uint8_t> build_gold_sculpture_glb() {
    struct Vert {
        float px, py, pz, nx, ny, nz, u, v;
    };
    const math::Vec3 top{0.0f, 0.34f, 0.0f};
    const math::Vec3 bot{0.0f, -0.34f, 0.0f};
    const math::Vec3 ring[4] = {
        {0.24f, 0.0f, 0.0f}, {0.0f, 0.0f, -0.24f}, {-0.24f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.24f}};
    std::vector<Vert> verts;
    std::vector<uint16_t> indices;
    auto push_tri = [&](math::Vec3 a, math::Vec3 b, math::Vec3 c) {
        const math::Vec3 n = math::normalize(math::cross(b - a, c - a));
        const auto base = static_cast<uint16_t>(verts.size());
        verts.push_back({a.x, a.y, a.z, n.x, n.y, n.z, 0.0f, 0.0f});
        verts.push_back({b.x, b.y, b.z, n.x, n.y, n.z, 1.0f, 0.0f});
        verts.push_back({c.x, c.y, c.z, n.x, n.y, n.z, 0.5f, 1.0f});
        indices.push_back(base);
        indices.push_back(static_cast<uint16_t>(base + 1U));
        indices.push_back(static_cast<uint16_t>(base + 2U));
    };
    for (int i = 0; i < 4; ++i) {
        push_tri(ring[i], ring[(i + 1) % 4], top);
        push_tri(ring[(i + 1) % 4], ring[i], bot);
    }
    const size_t vb_sz = verts.size() * sizeof(Vert);
    const size_t ib_sz = indices.size() * sizeof(uint16_t);
    std::vector<uint8_t> bin(vb_sz + ib_sz);
    std::memcpy(bin.data(), verts.data(), vb_sz);
    std::memcpy(bin.data() + vb_sz, indices.data(), ib_sz);
    while ((bin.size() % 4U) != 0U) {
        bin.push_back(0U);
    }
    const std::string json =
        R"({"asset":{"version":"2.0"},"extensionsUsed":["KHR_materials_clearcoat"],)"
        R"("buffers":[{"byteLength":)" +
        std::to_string(bin.size()) +
        R"(}],"bufferViews":[{"buffer":0,"byteOffset":0,"byteLength":)" + std::to_string(vb_sz) +
        R"(,"byteStride":32},{"buffer":0,"byteOffset":)" + std::to_string(vb_sz) +
        R"(,"byteLength":)" + std::to_string(ib_sz) +
        R"(}],"accessors":[)"
        R"({"bufferView":0,"byteOffset":0,"componentType":5126,"count":24,"type":"VEC3","min":[-0.24,-0.34,-0.24],"max":[0.24,0.34,0.24]},)"
        R"({"bufferView":0,"byteOffset":12,"componentType":5126,"count":24,"type":"VEC3"},)"
        R"({"bufferView":0,"byteOffset":24,"componentType":5126,"count":24,"type":"VEC2"},)"
        R"({"bufferView":1,"byteOffset":0,"componentType":5123,"count":24,"type":"SCALAR"}],)"
        R"("materials":[{"name":"BrushedGold","pbrMetallicRoughness":{"baseColorFactor":[1.0,0.78,0.34,1.0],"metallicFactor":1.0,"roughnessFactor":0.16},"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.6,"clearcoatRoughnessFactor":0.06}}}],)"
        R"("meshes":[{"name":"GoldOctahedron","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],)"
        R"("nodes":[{"name":"Sculpture","mesh":0,"translation":[0.0,0.34,0.0]}],)"
        R"("scenes":[{"nodes":[0]}],"scene":0})";
    std::vector<uint8_t> jbytes(json.begin(), json.end());
    while ((jbytes.size() % 4U) != 0U) {
        jbytes.push_back(0x20U);
    }
    const uint32_t total =
        12U + 8U + static_cast<uint32_t>(jbytes.size()) + 8U + static_cast<uint32_t>(bin.size());
    std::vector<uint8_t> glb;
    glb.reserve(total);
    append_u32(glb, 0x46546C67U);
    append_u32(glb, 2U);
    append_u32(glb, total);
    append_u32(glb, static_cast<uint32_t>(jbytes.size()));
    append_u32(glb, 0x4E4F534AU);
    glb.insert(glb.end(), jbytes.begin(), jbytes.end());
    append_u32(glb, static_cast<uint32_t>(bin.size()));
    append_u32(glb, 0x004E4942U);
    glb.insert(glb.end(), bin.begin(), bin.end());
    return glb;
}

assets::TextureData make_checker_texture(uint32_t size, uint32_t cell) {
    assets::TextureData tex{};
    tex.name = "playfield_checker";
    tex.width = size;
    tex.height = size;
    tex.format = assets::TexturePixelFormat::RGBA8Srgb;
    tex.bytes.resize(static_cast<size_t>(size) * size * 4U);
    for (uint32_t y = 0U; y < size; ++y) {
        for (uint32_t x = 0U; x < size; ++x) {
            const bool odd = (((x / cell) + (y / cell)) & 1U) != 0U;
            const size_t idx = (static_cast<size_t>(y) * size + x) * 4U;
            tex.bytes[idx + 0U] = odd ? 34U : 20U;
            tex.bytes[idx + 1U] = odd ? 68U : 38U;
            tex.bytes[idx + 2U] = odd ? 128U : 76U;
            tex.bytes[idx + 3U] = 255U;
        }
    }
    return tex;
}

core::Result<void> add_static_arena_visuals_and_lights(render::RenderScene& scene,
                                                       IntegrationSceneHandles& out) {
    auto floor_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({2.0f, 0.08f, 1.8f}, "Playfield"));
    auto rail_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({0.07f, 0.16f, 1.8f}, "SideRail"));
    auto bumper_pad_m = app::upload_mesh_to_scene(
        scene, assets::make_cylinder_mesh(0.28f, 0.24f, 24U, "GlowingPost"));
    auto floor_tex = app::upload_texture_to_scene(scene, make_checker_texture(128U, 16U));
    if (!floor_m || !rail_m || !bumper_pad_m || !floor_tex) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Failed uploading static arena resources");
    }

    render::MaterialDesc floor_mat{};
    floor_mat.base_color_tex = floor_tex.value();
    floor_mat.roughness_factor = 0.26f;
    floor_mat.clearcoat_factor = 1.0f;
    floor_mat.clearcoat_roughness = 0.05f;
    floor_mat.debug_name = "ClearcoatPlayfield";
    const auto fmat = scene.create_material(floor_mat);

    render::MaterialDesc rail_mat{};
    rail_mat.base_color_factor = {0.72f, 0.76f, 0.82f, 1.0f};
    rail_mat.metallic_factor = 0.92f;
    rail_mat.roughness_factor = 0.18f;
    rail_mat.debug_name = "BrushedSteelRail";
    const auto rmat = scene.create_material(rail_mat);

    render::MaterialDesc glow_mat{};
    glow_mat.base_color_factor = {1.0f, 0.56f, 0.14f, 1.0f};
    glow_mat.emissive_factor = {1.0f, 0.45f, 0.08f};
    glow_mat.emissive_strength = 4.5f;
    glow_mat.roughness_factor = 0.22f;
    glow_mat.debug_name = "NeonBumperPost";
    const auto gmat = scene.create_material(glow_mat);

    (void)scene.create_object(
        {floor_m.value(), fmat, math::Mat4::translation({0.0f, -0.08f, -0.1f}), false, true});
    (void)scene.create_object(
        {rail_m.value(), rmat, math::Mat4::translation({-1.65f, 0.16f, -0.1f}), true, true});
    (void)scene.create_object(
        {rail_m.value(), rmat, math::Mat4::translation({1.65f, 0.16f, -0.1f}), true, true});
    (void)scene.create_object(
        {bumper_pad_m.value(), gmat, math::Mat4::translation({-0.65f, 0.12f, -0.92f}), true, true});
    (void)scene.create_object(
        {bumper_pad_m.value(), gmat, math::Mat4::translation({0.65f, 0.12f, -0.92f}), true, true});

    render::LightDesc key{};
    key.type = render::LightType::Directional;
    key.direction = math::normalize(math::Vec3{0.35f, -1.0f, -0.45f});
    key.color = {1.0f, 0.97f, 0.92f};
    key.intensity = 2.6f;
    key.cast_shadows = true;
    (void)scene.create_light(key);

    render::LightDesc spot{};
    spot.type = render::LightType::Spot;
    spot.position = {0.0f, 3.2f, 1.6f};
    spot.direction = math::normalize(math::Vec3{0.0f, -1.0f, -0.55f});
    spot.color = {0.88f, 0.94f, 1.0f};
    spot.intensity = 18.0f;
    spot.range = 14.0f;
    spot.cast_shadows = true;
    (void)scene.create_light(spot);

    render::LightDesc bumper_light{};
    bumper_light.type = render::LightType::Point;
    bumper_light.position = {0.0f, 0.65f, -0.85f};
    bumper_light.color = {1.0f, 0.56f, 0.16f};
    bumper_light.intensity = 3.0f;
    bumper_light.range = 5.5f;
    out.bumper_light = scene.create_light(bumper_light);
    return core::Result<void>::success();
}

struct ActorBodies {
    physics::BodyHandle wall{};
    physics::BodyHandle ball{};
    physics::BodyHandle paddle{};
    physics::BodyHandle slider{};
    render::RenderObjectHandle ball_ro{};
    render::RenderObjectHandle paddle_ro{};
    render::RenderObjectHandle slider_ro{};
    math::Vec3 wall_pos{};
    math::Vec3 ball_pos{};
    math::Vec3 pad_pos{};
    math::Vec3 sld_pos{};
};

core::Result<void> populate_actor_visuals(render::RenderScene& scene, ActorBodies& out) {
    auto wall_m = app::upload_mesh_to_scene(
        scene, assets::make_box_mesh({1.35f, 0.32f, 0.03f}, "BumperWall"));
    auto ball_m =
        app::upload_mesh_to_scene(scene, assets::make_sphere_mesh(0.20f, 36U, 24U, "ChromeBall"));
    auto pad_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({0.42f, 0.10f, 0.08f}, "Paddle"));
    auto sld_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({0.14f, 0.14f, 0.26f}, "Slider"));
    if (!wall_m || !ball_m || !pad_m || !sld_m) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Failed creating dynamic actor meshes");
    }

    auto make_mat = [](math::Vec3 c, float metal, float rough, float coat) {
        render::MaterialDesc m{};
        m.base_color_factor = {c.x, c.y, c.z, 1.0f};
        m.metallic_factor = metal;
        m.roughness_factor = rough;
        m.clearcoat_factor = coat;
        m.clearcoat_roughness = 0.05f;
        return m;
    };
    auto create_ro = [&](render::MeshProxyHandle mh, const render::MaterialDesc& md,
                         math::Vec3 pos) {
        return scene.create_object(
            {mh, scene.create_material(md), math::Mat4::translation(pos), true, true});
    };

    out.wall_pos = {0.0f, 0.32f, -1.20f};
    out.ball_pos = {0.0f, 0.22f, 0.65f};
    out.pad_pos = {-0.92f, 0.22f, 0.50f};
    out.sld_pos = {1.10f, 0.22f, 0.60f};

    (void)create_ro(wall_m.value(), make_mat({0.82f, 0.85f, 0.90f}, 0.88f, 0.20f, 0.0f),
                    out.wall_pos);
    out.ball_ro =
        create_ro(ball_m.value(), make_mat({0.97f, 0.97f, 0.99f}, 1.0f, 0.04f, 0.0f), out.ball_pos);
    out.paddle_ro =
        create_ro(pad_m.value(), make_mat({0.86f, 0.12f, 0.18f}, 0.0f, 0.28f, 1.0f), out.pad_pos);
    out.slider_ro =
        create_ro(sld_m.value(), make_mat({0.16f, 0.72f, 0.88f}, 0.65f, 0.22f, 0.0f), out.sld_pos);
    return core::Result<void>::success();
}

core::Result<ActorBodies> create_physics_bodies_and_visuals(physics::PhysicsWorld& pw,
                                                            render::RenderScene& scene) {
    ActorBodies out{};
    if (auto r = populate_actor_visuals(scene, out); !r) {
        return r.error();
    }

    auto wall_sh = pw.create_shape(physics::ShapeDesc::box({1.35f, 0.32f, 0.03f}));
    auto ball_sh = pw.create_shape(physics::ShapeDesc::sphere(0.20f));
    auto pad_sh = pw.create_shape(physics::ShapeDesc::box({0.42f, 0.10f, 0.08f}));
    auto sld_sh = pw.create_shape(physics::ShapeDesc::box({0.14f, 0.14f, 0.26f}));
    if (!wall_sh || !ball_sh || !pad_sh || !sld_sh) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Failed creating dynamic actor shapes");
    }

    physics::BodyDesc wd{};
    wd.shape = wall_sh.value();
    wd.motion_type = physics::MotionType::Static;
    wd.position = out.wall_pos;
    wd.restitution = 0.85f;

    physics::BodyDesc bd{};
    bd.shape = ball_sh.value();
    bd.motion_type = physics::MotionType::Dynamic;
    bd.motion_quality = physics::MotionQuality::LinearCast;
    bd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    bd.position = out.ball_pos;
    bd.linear_velocity = {0.0f, 0.0f, -16.0f};
    bd.restitution = 0.85f;
    bd.friction = 0.0f;
    bd.linear_damping = 0.0f;
    bd.gravity_factor = 0.0f;

    physics::BodyDesc pd{};
    pd.shape = pad_sh.value();
    pd.motion_type = physics::MotionType::Dynamic;
    pd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    pd.position = out.pad_pos;
    pd.gravity_factor = 0.0f;

    physics::BodyDesc sd{};
    sd.shape = sld_sh.value();
    sd.motion_type = physics::MotionType::Dynamic;
    sd.broad_phase_layer = physics::BroadPhaseLayer::Dynamic;
    sd.position = out.sld_pos;
    sd.gravity_factor = 0.0f;

    auto wb = pw.create_body(wd);
    auto bb = pw.create_body(bd);
    auto pb_h = pw.create_body(pd);
    auto sb = pw.create_body(sd);
    if (!wb || !bb || !pb_h || !sb) {
        return core::Error::make(core::ErrorCode::DeviceError, "Failed creating physics bodies");
    }
    out.wall = wb.value();
    out.ball = bb.value();
    out.paddle = pb_h.value();
    out.slider = sb.value();
    return out;
}

core::Result<void> add_dynamic_physics_actors(app::EngineServices& s, render::RenderScene& scene,
                                              IntegrationSceneHandles& out) {
    auto* pw = s.physics();
    auto* pb = s.physics_bridge();
    if (!pw || !pb) {
        return core::Error::make(core::ErrorCode::InternalError, "Physics bridge unavailable");
    }
    auto bodies_res = create_physics_bodies_and_visuals(*pw, scene);
    if (!bodies_res) {
        return bodies_res.error();
    }
    const ActorBodies& ab = bodies_res.value();

    physics::HingeConstraintDesc hd{};
    hd.body_b = ab.paddle;
    hd.pivot = {-1.34f, 0.22f, 0.50f};
    hd.hinge_axis = math::Vec3::unit_y();
    hd.normal_axis = math::Vec3::unit_x();
    hd.min_angle_rad = -0.55f;
    hd.max_angle_rad = 0.80f;
    hd.motor_mode = physics::MotorMode::Position;
    hd.max_torque = 140.0f;
    auto hh = pw->create_hinge(hd);

    physics::SliderConstraintDesc sld{};
    sld.body_b = ab.slider;
    sld.anchor = ab.sld_pos;
    sld.slider_axis = math::Vec3::unit_z();
    sld.normal_axis = math::Vec3::unit_y();
    sld.min_limit = -0.40f;
    sld.max_limit = 0.40f;
    sld.motor_mode = physics::MotorMode::Position;
    sld.max_force = 80.0f;
    sld.target_position = -0.20f;
    auto sh = pw->create_slider(sld);
    if (!hh || !sh) {
        return core::Error::make(core::ErrorCode::DeviceError, "Failed creating constraints");
    }
    (void)pw->set_hinge_motor_target_angle(hh.value(), -0.35f);
    out.hinge = hh.value();
    out.slider = sh.value();

    auto& w = s.world();
    auto spawn_bound = [&](physics::BodyHandle bh, physics::MotionType mt, math::Vec3 pos,
                           render::RenderObjectHandle ro, bool sync_ecs, const char* nm) {
        world::Entity e = w.spawn();
        if (nm) {
            w.add<world::Name>(e, {nm});
        }
        w.add<world::LocalTransform>(
            e, {math::Transform{pos, math::Quat::identity(), math::Vec3::one()}});
        w.add<world::WorldTransform>(e);
        if (ro.is_valid()) {
            w.add<app::RenderObjectBinding>(e, {ro, math::Vec3::one()});
        }
        pb->bind_entity_body(e, bh, mt, sync_ecs);
        return e;
    };

    out.wall_entity =
        spawn_bound(ab.wall, physics::MotionType::Static, ab.wall_pos, {}, false, "BumperWall");
    out.ball_entity = spawn_bound(ab.ball, physics::MotionType::Dynamic, ab.ball_pos, ab.ball_ro,
                                  true, "IntegrationBall");
    out.paddle_entity = spawn_bound(ab.paddle, physics::MotionType::Dynamic, ab.pad_pos,
                                    ab.paddle_ro, true, "IntegrationPaddle");
    pb->bind_entity_hinge(out.paddle_entity, out.hinge);
    out.slider_entity = spawn_bound(ab.slider, physics::MotionType::Dynamic, ab.sld_pos,
                                    ab.slider_ro, true, "IntegrationSlider");
    pb->bind_entity_slider(out.slider_entity, out.slider);
    return core::Result<void>::success();
}

} // namespace

core::Result<IntegrationSceneHandles> populate_integration_scene(app::EngineServices& s,
                                                                 render::RenderScene& scene) {
    IntegrationSceneHandles out{};

    const auto hdr_bytes = build_studio_hdri_bytes();
    auto hdr_img = assets::load_image_from_memory(hdr_bytes, "integration_studio.hdr", true, false);
    if (!hdr_img) {
        return hdr_img.error();
    }
    auto hdri_tex = app::upload_texture_to_scene(scene, hdr_img.value());
    if (!hdri_tex) {
        return hdri_tex.error();
    }
    render::EnvironmentDesc env{};
    env.hdri_texture = hdri_tex.value();
    env.intensity = 0.65f;
    scene.set_environment(env);

    if (auto r = add_static_arena_visuals_and_lights(scene, out); !r) {
        return r.error();
    }

    const auto glb = build_gold_sculpture_glb();
    auto sc_asset = assets::load_gltf_from_memory(glb, "gold_sculpture.glb");
    if (!sc_asset) {
        return sc_asset.error();
    }
    auto uploaded = app::upload_scene_asset(
        scene, sc_asset.value(),
        math::Mat4::trs({1.15f, 0.0f, -0.55f},
                        math::Quat::from_axis_angle(math::Vec3::unit_y(), math::radians(-25.0f)),
                        math::Vec3::one()));
    if (!uploaded) {
        return uploaded.error();
    }

    if (auto r = add_dynamic_physics_actors(s, scene, out); !r) {
        return r.error();
    }

    auto& w = s.world();
    out.bumper_entity = w.spawn();
    w.add<world::Name>(out.bumper_entity, {"IntegrationBumper"});
    out.score_entity = w.spawn();
    w.add<world::Name>(out.score_entity, {"IntegrationScore"});

    if (s.audio_bridge()) {
        s.audio_bridge()->register_default_synth_presets();
    }
    world::Entity listener = w.spawn();
    w.add<world::LocalTransform>(
        listener,
        {math::Transform{{0.0f, 2.35f, 2.95f}, math::Quat::identity(), math::Vec3::one()}});
    w.add<world::WorldTransform>(listener);
    w.add<app::AudioListenerComponent>(listener);
    return out;
}

} // namespace astral::integration
