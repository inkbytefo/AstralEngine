#include "cornell_assets.hpp"

#include "astral/app/asset_render_bridge.hpp"
#include "astral/assets/importers.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace astral::cornell {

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

core::Result<void> add_cornell_walls_and_props(render::RenderScene& scene) {
    auto wall_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({1.5f, 1.5f, 0.05f}, "Wall"));
    auto panel_m = app::upload_mesh_to_scene(
        scene, assets::make_box_mesh({0.42f, 0.02f, 0.42f}, "LightPanel"));
    auto tall_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({0.45f, 0.85f, 0.45f}, "TallBox"));
    auto short_m =
        app::upload_mesh_to_scene(scene, assets::make_box_mesh({0.46f, 0.42f, 0.46f}, "ShortBox"));
    auto sphere_m =
        app::upload_mesh_to_scene(scene, assets::make_sphere_mesh(0.36f, 36U, 24U, "ChromeSphere"));
    if (!wall_m || !panel_m || !tall_m || !short_m || !sphere_m) {
        return core::Error::make(core::ErrorCode::DeviceError,
                                 "Failed uploading Cornell Box meshes");
    }

    auto make_matte = [&](math::Vec3 col, const char* nm) {
        render::MaterialDesc m{};
        m.base_color_factor = {col.x, col.y, col.z, 1.0f};
        m.roughness_factor = 0.88f;
        m.debug_name = nm;
        return scene.create_material(m);
    };
    const auto white_mat = make_matte({0.82f, 0.80f, 0.76f}, "MatteWhite");
    const auto red_mat = make_matte({0.74f, 0.09f, 0.07f}, "MatteRed");
    const auto green_mat = make_matte({0.09f, 0.66f, 0.13f}, "MatteGreen");
    const auto ivory_mat = make_matte({0.86f, 0.84f, 0.78f}, "TallBoxIvory");

    render::MaterialDesc emissive_desc{};
    emissive_desc.base_color_factor = {1.0f, 0.98f, 0.92f, 1.0f};
    emissive_desc.emissive_factor = {1.0f, 0.94f, 0.82f};
    emissive_desc.emissive_strength = 12.0f;
    emissive_desc.roughness_factor = 0.2f;
    emissive_desc.debug_name = "CeilingEmissive";
    const auto emissive_mat = scene.create_material(emissive_desc);

    render::MaterialDesc lacquer_desc{};
    lacquer_desc.base_color_factor = {0.10f, 0.26f, 0.72f, 1.0f};
    lacquer_desc.roughness_factor = 0.34f;
    lacquer_desc.clearcoat_factor = 1.0f;
    lacquer_desc.clearcoat_roughness = 0.05f;
    lacquer_desc.debug_name = "SapphireClearcoat";
    const auto lacquer_mat = scene.create_material(lacquer_desc);

    render::MaterialDesc chrome_desc{};
    chrome_desc.base_color_factor = {0.96f, 0.96f, 0.98f, 1.0f};
    chrome_desc.metallic_factor = 1.0f;
    chrome_desc.roughness_factor = 0.04f;
    chrome_desc.debug_name = "MirrorChrome";
    const auto chrome_mat = scene.create_material(chrome_desc);

    const math::Quat rx90 = math::Quat::from_axis_angle(math::Vec3::unit_x(), math::kHalfPi);
    const math::Quat ry90 = math::Quat::from_axis_angle(math::Vec3::unit_y(), math::kHalfPi);
    (void)scene.create_object(
        {wall_m.value(), white_mat, math::Mat4::translation({0.0f, 1.5f, -1.55f}), false, true});
    (void)scene.create_object({wall_m.value(), white_mat,
                               math::Mat4::trs({0.0f, -0.05f, 0.0f}, rx90, {1, 1, 1}), false,
                               true});
    (void)scene.create_object({wall_m.value(), white_mat,
                               math::Mat4::trs({0.0f, 3.05f, 0.0f}, rx90, {1, 1, 1}), false, true});
    (void)scene.create_object({wall_m.value(), red_mat,
                               math::Mat4::trs({-1.55f, 1.5f, 0.0f}, ry90, {1, 1, 1}), false,
                               true});
    (void)scene.create_object({wall_m.value(), green_mat,
                               math::Mat4::trs({1.55f, 1.5f, 0.0f}, ry90, {1, 1, 1}), false, true});
    (void)scene.create_object(
        {panel_m.value(), emissive_mat, math::Mat4::translation({0.0f, 2.97f, 0.0f}), false, true});

    const math::Quat q_tall =
        math::Quat::from_axis_angle(math::Vec3::unit_y(), math::radians(22.0f));
    const math::Quat q_short =
        math::Quat::from_axis_angle(math::Vec3::unit_y(), math::radians(-18.0f));
    (void)scene.create_object({tall_m.value(), ivory_mat,
                               math::Mat4::trs({-0.55f, 0.85f, -0.45f}, q_tall, {1, 1, 1}), true,
                               true});
    (void)scene.create_object({short_m.value(), lacquer_mat,
                               math::Mat4::trs({0.58f, 0.42f, 0.22f}, q_short, {1, 1, 1}), true,
                               true});
    (void)scene.create_object(
        {sphere_m.value(), chrome_mat, math::Mat4::translation({0.58f, 1.20f, 0.22f}), true, true});
    return core::Result<void>::success();
}

void add_cornell_lights(render::RenderScene& scene) {
    render::LightDesc ceiling{};
    ceiling.type = render::LightType::Spot;
    ceiling.position = {0.0f, 2.90f, 0.08f};
    ceiling.direction = {0.0f, -1.0f, 0.0f};
    ceiling.color = {1.0f, 0.95f, 0.86f};
    ceiling.intensity = 34.0f;
    ceiling.range = 9.0f;
    ceiling.inner_cone_rad = math::radians(46.0f);
    ceiling.outer_cone_rad = math::radians(76.0f);
    ceiling.cast_shadows = true;
    ceiling.shadow_bias = 0.0006f;
    ceiling.normal_bias = 0.012f;
    (void)scene.create_light(ceiling);

    render::LightDesc red_bounce{};
    red_bounce.type = render::LightType::Point;
    red_bounce.position = {-1.25f, 1.35f, 0.0f};
    red_bounce.color = {0.95f, 0.22f, 0.16f};
    red_bounce.intensity = 1.6f;
    red_bounce.range = 4.5f;
    (void)scene.create_light(red_bounce);

    render::LightDesc green_bounce{};
    green_bounce.type = render::LightType::Point;
    green_bounce.position = {1.25f, 1.35f, 0.0f};
    green_bounce.color = {0.18f, 0.92f, 0.24f};
    green_bounce.intensity = 1.6f;
    green_bounce.range = 4.5f;
    (void)scene.create_light(green_bounce);
}

} // namespace

std::vector<uint8_t> build_gold_sculpture_glb() {
    struct Vert {
        float px, py, pz, nx, ny, nz, u, v;
    };
    const math::Vec3 top{0.0f, 0.38f, 0.0f};
    const math::Vec3 bot{0.0f, -0.38f, 0.0f};
    const math::Vec3 ring[4] = {
        {0.28f, 0.0f, 0.0f},
        {0.0f, 0.0f, -0.28f},
        {-0.28f, 0.0f, 0.0f},
        {0.0f, 0.0f, 0.28f},
    };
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
        const math::Vec3 p0 = ring[i];
        const math::Vec3 p1 = ring[(i + 1) % 4];
        push_tri(p0, p1, top);
        push_tri(p1, p0, bot);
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
        R"({"bufferView":0,"byteOffset":0,"componentType":5126,"count":24,"type":"VEC3","min":[-0.28,-0.38,-0.28],"max":[0.28,0.38,0.28]},)"
        R"({"bufferView":0,"byteOffset":12,"componentType":5126,"count":24,"type":"VEC3"},)"
        R"({"bufferView":0,"byteOffset":24,"componentType":5126,"count":24,"type":"VEC2"},)"
        R"({"bufferView":1,"byteOffset":0,"componentType":5123,"count":24,"type":"SCALAR"}],)"
        R"("materials":[{"name":"BrushedGold","pbrMetallicRoughness":{"baseColorFactor":[1.0,0.78,0.34,1.0],"metallicFactor":1.0,"roughnessFactor":0.16},"extensions":{"KHR_materials_clearcoat":{"clearcoatFactor":0.6,"clearcoatRoughnessFactor":0.06}}}],)"
        R"("meshes":[{"name":"GoldOctahedron","primitives":[{"attributes":{"POSITION":0,"NORMAL":1,"TEXCOORD_0":2},"indices":3,"material":0}]}],)"
        R"("nodes":[{"name":"Sculpture","mesh":0,"translation":[0.0,0.38,0.0]}],)"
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
            const float softbox = std::pow(std::max(cy, 0.0f), 6.0f) * 4.2f;
            const float studio_fill = std::pow(std::max(dz, 0.0f), 3.0f) * 0.65f;
            float r = 0.36f + softbox * 1.05f + studio_fill + std::max(-dx, 0.0f) * 0.28f;
            float g = 0.35f + softbox * 0.98f + studio_fill + std::max(dx, 0.0f) * 0.26f;
            float b = 0.34f + softbox * 0.88f + studio_fill * 1.05f;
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

core::Result<void> populate_cornell_box_scene(render::RenderScene& scene) {
    const auto hdr_bytes = build_studio_hdri_bytes();
    auto hdr_img = assets::load_image_from_memory(hdr_bytes, "cornell_studio.hdr", true, false);
    if (!hdr_img) {
        return hdr_img.error();
    }
    auto hdri_tex = app::upload_texture_to_scene(scene, hdr_img.value());
    if (!hdri_tex) {
        return hdri_tex.error();
    }
    render::EnvironmentDesc env{};
    env.hdri_texture = hdri_tex.value();
    env.intensity = 0.55f;
    scene.set_environment(env);

    if (auto r = add_cornell_walls_and_props(scene); !r) {
        return r.error();
    }

    const auto glb = build_gold_sculpture_glb();
    auto sc_asset = assets::load_gltf_from_memory(glb, "gold_sculpture.glb");
    if (!sc_asset) {
        return sc_asset.error();
    }
    auto uploaded = app::upload_scene_asset(
        scene, sc_asset.value(),
        math::Mat4::trs({-0.58f, 0.0f, 0.55f},
                        math::Quat::from_axis_angle(math::Vec3::unit_y(), math::radians(30.0f)),
                        {1.0f, 1.0f, 1.0f}));
    if (!uploaded) {
        return uploaded.error();
    }
    add_cornell_lights(scene);
    return core::Result<void>::success();
}

} // namespace astral::cornell
