#include "astral/assets/importers.hpp"
#include "astral/core/math_geom.hpp"

#include "pinball_table.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace astral::pinball {

namespace {

void append_quad(std::vector<render::RenderVertex>& verts, std::vector<uint32_t>& indices,
                 const std::array<math::Vec3, 4>& p, const math::Vec3& n, const math::Vec3& t) {
    const auto base = static_cast<uint32_t>(verts.size());
    constexpr float kUv[4][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {1.0f, 1.0f}, {0.0f, 1.0f}};
    for (size_t i = 0U; i < 4U; ++i) {
        render::RenderVertex v{};
        v.position[0] = p[i].x;
        v.position[1] = p[i].y;
        v.position[2] = p[i].z;
        v.normal[0] = n.x;
        v.normal[1] = n.y;
        v.normal[2] = n.z;
        v.tangent[0] = t.x;
        v.tangent[1] = t.y;
        v.tangent[2] = t.z;
        v.tangent[3] = 1.0f;
        v.uv[0] = kUv[i][0];
        v.uv[1] = kUv[i][1];
        verts.push_back(v);
    }
    indices.insert(indices.end(), {base, base + 1U, base + 2U, base, base + 2U, base + 3U});
}

[[nodiscard]] core::Result<render::MeshProxyHandle> upload_box_mesh(render::RenderScene& scene) {
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> idx;
    verts.reserve(24U);
    idx.reserve(36U);
    constexpr float h = 0.5f;
    append_quad(verts, idx, {{{-h, -h, h}, {h, -h, h}, {h, h, h}, {-h, h, h}}}, {0.0f, 0.0f, 1.0f},
                {1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {{{h, -h, -h}, {-h, -h, -h}, {-h, h, -h}, {h, h, -h}}},
                {0.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {{{-h, h, h}, {h, h, h}, {h, h, -h}, {-h, h, -h}}}, {0.0f, 1.0f, 0.0f},
                {1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {{{-h, -h, h}, {-h, -h, -h}, {h, -h, -h}, {h, -h, h}}},
                {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {{{h, -h, h}, {h, -h, -h}, {h, h, -h}, {h, h, h}}}, {1.0f, 0.0f, 0.0f},
                {0.0f, 0.0f, -1.0f});
    append_quad(verts, idx, {{{-h, -h, -h}, {-h, -h, h}, {-h, h, h}, {-h, h, -h}}},
                {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    return scene.create_mesh({verts, idx, math::AABB{{-h, -h, -h}, {h, h, h}}, "PinballBox"});
}

[[nodiscard]] core::Result<render::MeshProxyHandle> upload_sphere_mesh(render::RenderScene& scene) {
    constexpr uint32_t kStacks = 18U;
    constexpr uint32_t kSlices = 28U;
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> idx;
    for (uint32_t y = 0U; y <= kStacks; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(kStacks);
        const float phi = v * math::kPi;
        const float sp = std::sin(phi);
        const float cp = std::cos(phi);
        for (uint32_t x = 0U; x <= kSlices; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(kSlices);
            const float th = u * math::kTwoPi;
            const float nx = sp * std::cos(th);
            const float ny = cp;
            const float nz = sp * std::sin(th);
            render::RenderVertex rv{};
            rv.position[0] = nx;
            rv.position[1] = ny;
            rv.position[2] = nz;
            rv.normal[0] = nx;
            rv.normal[1] = ny;
            rv.normal[2] = nz;
            rv.tangent[0] = -std::sin(th);
            rv.tangent[1] = 0.0f;
            rv.tangent[2] = std::cos(th);
            rv.tangent[3] = 1.0f;
            rv.uv[0] = u;
            rv.uv[1] = v;
            verts.push_back(rv);
        }
    }
    const uint32_t stride = kSlices + 1U;
    for (uint32_t y = 0U; y < kStacks; ++y) {
        for (uint32_t x = 0U; x < kSlices; ++x) {
            const uint32_t a = y * stride + x;
            const uint32_t b = a + 1U;
            const uint32_t c = (y + 1U) * stride + x;
            const uint32_t d = c + 1U;
            idx.insert(idx.end(), {a, c, b, b, c, d});
        }
    }
    return scene.create_mesh(
        {verts, idx, math::AABB{{-1.0f, -1.0f, -1.0f}, {1.0f, 1.0f, 1.0f}}, "PinballSphere"});
}

void append_cylinder_cap(std::vector<render::RenderVertex>& verts, std::vector<uint32_t>& idx,
                         uint32_t segs, float y, float ny) {
    const auto center_idx = static_cast<uint32_t>(verts.size());
    render::RenderVertex ctr{};
    ctr.position[1] = y;
    ctr.normal[1] = ny;
    ctr.tangent[0] = 1.0f;
    ctr.tangent[3] = 1.0f;
    ctr.uv[0] = 0.5f;
    ctr.uv[1] = 0.5f;
    verts.push_back(ctr);
    for (uint32_t i = 0U; i <= segs; ++i) {
        const float a = static_cast<float>(i) / static_cast<float>(segs) * math::kTwoPi;
        const float cx = std::cos(a);
        const float cz = std::sin(a);
        render::RenderVertex rv{};
        rv.position[0] = cx;
        rv.position[1] = y;
        rv.position[2] = cz;
        rv.normal[1] = ny;
        rv.tangent[0] = 1.0f;
        rv.tangent[3] = 1.0f;
        rv.uv[0] = 0.5f + 0.5f * cx;
        rv.uv[1] = 0.5f + 0.5f * cz;
        verts.push_back(rv);
    }
    for (uint32_t i = 0U; i < segs; ++i) {
        const uint32_t v0 = center_idx + 1U + i;
        const uint32_t v1 = center_idx + 2U + i;
        if (ny > 0.0f) {
            idx.insert(idx.end(), {center_idx, v1, v0});
        } else {
            idx.insert(idx.end(), {center_idx, v0, v1});
        }
    }
}

[[nodiscard]] core::Result<render::MeshProxyHandle>
upload_cylinder_mesh(render::RenderScene& scene) {
    constexpr uint32_t kSegs = 28U;
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> idx;

    for (uint32_t i = 0U; i <= kSegs; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(kSegs);
        const float a = u * math::kTwoPi;
        const float cx = std::cos(a);
        const float cz = std::sin(a);
        for (int row = 0; row < 2; ++row) {
            render::RenderVertex rv{};
            rv.position[0] = cx;
            rv.position[1] = (row == 0) ? -0.5f : 0.5f;
            rv.position[2] = cz;
            rv.normal[0] = cx;
            rv.normal[2] = cz;
            rv.tangent[0] = -cz;
            rv.tangent[2] = cx;
            rv.tangent[3] = 1.0f;
            rv.uv[0] = u;
            rv.uv[1] = static_cast<float>(row);
            verts.push_back(rv);
        }
    }
    for (uint32_t i = 0U; i < kSegs; ++i) {
        const uint32_t b = i * 2U;
        idx.insert(idx.end(), {b, b + 1U, b + 2U, b + 2U, b + 1U, b + 3U});
    }
    append_cylinder_cap(verts, idx, kSegs, 0.5f, 1.0f);
    append_cylinder_cap(verts, idx, kSegs, -0.5f, -1.0f);
    return scene.create_mesh(
        {verts, idx, math::AABB{{-1.0f, -0.5f, -1.0f}, {1.0f, 0.5f, 1.0f}}, "PinballCylinder"});
}

// Tapered arcade flipper wedge centered at origin (x in [-0.5, +0.5], wider at -0.5 pivot end).
[[nodiscard]] core::Result<render::MeshProxyHandle>
upload_flipper_mesh(render::RenderScene& scene) {
    std::vector<render::RenderVertex> verts;
    std::vector<uint32_t> idx;
    constexpr float y0 = -0.5f;
    constexpr float y1 = 0.5f;
    constexpr float z_base = 0.50f;
    constexpr float z_tip = 0.24f;
    const math::Vec3 p0{-0.5f, y0, z_base};
    const math::Vec3 p1{0.5f, y0, z_tip};
    const math::Vec3 p2{0.5f, y0, -z_tip};
    const math::Vec3 p3{-0.5f, y0, -z_base};
    const math::Vec3 q0{-0.5f, y1, z_base};
    const math::Vec3 q1{0.5f, y1, z_tip};
    const math::Vec3 q2{0.5f, y1, -z_tip};
    const math::Vec3 q3{-0.5f, y1, -z_base};

    append_quad(verts, idx, {q3, q0, q1, q2}, {0.0f, 1.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {p0, p3, p2, p1}, {0.0f, -1.0f, 0.0f}, {1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {p0, p1, q1, q0}, math::normalize({0.26f, 0.0f, 1.0f}),
                {1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {p2, p3, q3, q2}, math::normalize({0.26f, 0.0f, -1.0f}),
                {-1.0f, 0.0f, 0.0f});
    append_quad(verts, idx, {p3, p0, q0, q3}, {-1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f});
    append_quad(verts, idx, {p1, p2, q2, q1}, {1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, -1.0f});
    return scene.create_mesh(
        {verts, idx, math::AABB{{-0.5f, -0.5f, -0.5f}, {0.5f, 0.5f, 0.5f}}, "PinballFlipper"});
}

// Procedural 512x512 clearcoat varnished wood playfield art with retro arcade chevron decals.
[[nodiscard]] core::Result<render::TextureProxyHandle>
upload_painted_wood_texture(render::RenderScene& scene) {
    constexpr uint32_t kW = 512U;
    constexpr uint32_t kH = 512U;
    std::vector<uint8_t> rgba(kW * kH * 4U, 255U);

    for (uint32_t y = 0U; y < kH; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kH);
        const float tz = (0.5f - v) * 1.32f;
        for (uint32_t x = 0U; x < kW; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kW);
            const float tx = (u - 0.5f) * 0.72f;

            // Warm maple wood grain streaks running along the table length.
            const float wave = std::sin(tx * 42.0f + std::sin(tz * 6.5f) * 1.8f) * 0.5f + 0.5f;
            const float fine = std::sin(tx * 135.0f + tz * 3.0f) * 0.5f + 0.5f;
            const float grain = 0.72f + 0.18f * wave + 0.10f * fine;
            float r = 0.62f * grain;
            float g = 0.40f * grain;
            float b = 0.20f * grain;

            // Deep navy-indigo painted center playfield panel with crimson & gold trim.
            if (tx > -0.32f && tx < 0.22f && tz > -0.58f && tz < 0.52f) {
                const float cx = tx + 0.05f;
                const float cz = tz + 0.02f;
                const float radial = std::sqrt(cx * cx + cz * cz);
                const float ring = std::abs(std::fmod(radial * 12.0f, 1.0f) - 0.5f);
                if (radial < 0.24f) {
                    const float blend = ring < 0.08f ? 1.0f : 0.85f;
                    r = r * (1.0f - blend) + (ring < 0.08f ? 0.90f : 0.06f) * blend;
                    g = g * (1.0f - blend) + (ring < 0.08f ? 0.66f : 0.10f) * blend;
                    b = b * (1.0f - blend) + (ring < 0.08f ? 0.14f : 0.26f) * blend;
                }
                const float chevron = std::abs(std::abs(cx) * 1.4f - (0.48f - tz));
                if (tz > 0.10f && tz < 0.45f && chevron < 0.026f) {
                    r = 0.82f;
                    g = 0.14f;
                    b = 0.12f;
                }
            }
            // Shooter lane dark walnut track with gold launch ticks on right side (+X).
            if (tx >= 0.255f && tx <= 0.345f) {
                r *= 0.45f;
                g *= 0.42f;
                b *= 0.40f;
                if (std::fmod(std::abs(tz) * 14.0f, 1.0f) < 0.12f) {
                    r = 0.88f;
                    g = 0.68f;
                    b = 0.18f;
                }
            }
            if (std::abs(tx) > 0.335f || std::abs(tz) > 0.635f) {
                r *= 0.42f;
                g *= 0.36f;
                b *= 0.30f;
            }

            const size_t o = (static_cast<size_t>(y) * kW + x) * 4U;
            rgba[o + 0U] = static_cast<uint8_t>(std::clamp(r, 0.0f, 1.0f) * 255.0f);
            rgba[o + 1U] = static_cast<uint8_t>(std::clamp(g, 0.0f, 1.0f) * 255.0f);
            rgba[o + 2U] = static_cast<uint8_t>(std::clamp(b, 0.0f, 1.0f) * 255.0f);
            rgba[o + 3U] = 255U;
        }
    }
    return scene.create_texture(
        {kW, kH, rhi::Format::RGBA8Srgb, rgba, "PinballClearcoatWoodAlbedo"});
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

[[nodiscard]] core::Result<render::TextureProxyHandle>
upload_arcade_hdri(render::RenderScene& scene) {
    constexpr uint32_t kW = 64U;
    constexpr uint32_t kH = 32U;
    const std::string header = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 32 +X 64\n";
    std::vector<uint8_t> bytes(header.begin(), header.end());
    bytes.reserve(bytes.size() + kW * kH * 4U);
    for (uint32_t y = 0U; y < kH; ++y) {
        const float theta = (static_cast<float>(y) + 0.5f) / static_cast<float>(kH) * math::kPi;
        const float cy = std::cos(theta);
        const float sy = std::sin(theta);
        for (uint32_t x = 0U; x < kW; ++x) {
            const float phi =
                ((static_cast<float>(x) + 0.5f) / static_cast<float>(kW) - 0.5f) * math::kTwoPi;
            const float dx = sy * std::cos(phi);
            const float dz = sy * std::sin(phi);
            const float softbox = std::pow(std::max(cy, 0.0f), 8.0f) * 2.2f;
            const float neon_cyan = std::pow(std::max(-dx, 0.0f), 6.0f) * 0.65f;
            const float neon_warm = std::pow(std::max(dx, 0.0f), 6.0f) * 0.70f;
            const float backbox = std::pow(std::max(-dz, 0.0f), 5.0f) * 0.65f;
            float r = 0.035f + softbox * 1.05f + neon_warm * 1.15f + backbox * 0.90f;
            float g = 0.040f + softbox * 1.00f + neon_cyan * 0.95f + backbox * 0.60f;
            float b = 0.068f + softbox * 0.96f + neon_cyan * 1.25f + backbox * 1.10f;
            if (cy < 0.0f) {
                const float gnd = std::min(-cy, 1.0f);
                r *= (1.0f - 0.65f * gnd);
                g *= (1.0f - 0.65f * gnd);
                b *= (1.0f - 0.65f * gnd);
            }
            uint8_t rgbe[4]{};
            float_rgb_to_rgbe(r, g, b, rgbe);
            bytes.insert(bytes.end(), rgbe, rgbe + 4);
        }
    }
    auto env_img = assets::load_image_from_memory(bytes, "PinballArcadeHdri", true, false);
    if (!env_img) {
        return env_img.error();
    }
    const auto& img = env_img.value();
    return scene.create_texture(
        {img.width, img.height, rhi::Format::RGBA32Sfloat, img.bytes, "PinballArcadeHdri"});
}

} // namespace

core::Result<PinballMeshLibrary> upload_pinball_assets(render::RenderScene& scene) {
    PinballMeshLibrary lib{};
    auto b = upload_box_mesh(scene);
    if (!b) {
        return b.error();
    }
    lib.box = b.value();
    auto s = upload_sphere_mesh(scene);
    if (!s) {
        return s.error();
    }
    lib.sphere = s.value();
    auto c = upload_cylinder_mesh(scene);
    if (!c) {
        return c.error();
    }
    lib.cylinder = c.value();
    auto f = upload_flipper_mesh(scene);
    if (!f) {
        return f.error();
    }
    lib.flipper = f.value();
    auto w = upload_painted_wood_texture(scene);
    if (!w) {
        return w.error();
    }
    lib.wood_playfield_tex = w.value();
    auto h = upload_arcade_hdri(scene);
    if (!h) {
        return h.error();
    }
    lib.studio_hdri_tex = h.value();
    return lib;
}

} // namespace astral::pinball
