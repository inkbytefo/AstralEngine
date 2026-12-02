#include "astral/assets/importers.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace astral::assets {

void compute_mesh_bounds(MeshData& mesh) noexcept {
    mesh.bounds = math::AABB{};
    if (!mesh.vertices.empty()) {
        math::Vec3 mn{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                      std::numeric_limits<float>::max()};
        math::Vec3 mx{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                      std::numeric_limits<float>::lowest()};
        for (const auto& v : mesh.vertices) {
            mn.x = std::min(mn.x, v.position.x);
            mn.y = std::min(mn.y, v.position.y);
            mn.z = std::min(mn.z, v.position.z);
            mx.x = std::max(mx.x, v.position.x);
            mx.y = std::max(mx.y, v.position.y);
            mx.z = std::max(mx.z, v.position.z);
        }
        mesh.bounds = math::AABB{mn, mx};
    }
    for (auto& sm : mesh.submeshes) {
        math::Vec3 mn{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
                      std::numeric_limits<float>::max()};
        math::Vec3 mx{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
                      std::numeric_limits<float>::lowest()};
        const size_t end = std::min<size_t>(static_cast<size_t>(sm.first_index) + sm.index_count,
                                            mesh.indices.size());
        bool any = false;
        for (size_t i = sm.first_index; i < end; ++i) {
            const uint32_t vi = mesh.indices[i];
            if (vi >= mesh.vertices.size()) {
                continue;
            }
            const auto& p = mesh.vertices[vi].position;
            mn.x = std::min(mn.x, p.x);
            mn.y = std::min(mn.y, p.y);
            mn.z = std::min(mn.z, p.z);
            mx.x = std::max(mx.x, p.x);
            mx.y = std::max(mx.y, p.y);
            mx.z = std::max(mx.z, p.z);
            any = true;
        }
        sm.bounds = any ? math::AABB{mn, mx} : mesh.bounds;
    }
}

void compute_mesh_tangents(MeshData& mesh) noexcept {
    if (mesh.vertices.empty() || mesh.indices.size() < 3U) {
        return;
    }
    std::vector<math::Vec3> tan1(mesh.vertices.size(), math::Vec3::zero());
    std::vector<math::Vec3> tan2(mesh.vertices.size(), math::Vec3::zero());

    for (size_t i = 0U; i + 2U < mesh.indices.size(); i += 3U) {
        const uint32_t i0 = mesh.indices[i];
        const uint32_t i1 = mesh.indices[i + 1U];
        const uint32_t i2 = mesh.indices[i + 2U];
        if (i0 >= mesh.vertices.size() || i1 >= mesh.vertices.size() ||
            i2 >= mesh.vertices.size()) {
            continue;
        }
        const auto& v0 = mesh.vertices[i0];
        const auto& v1 = mesh.vertices[i1];
        const auto& v2 = mesh.vertices[i2];
        const math::Vec3 e1 = v1.position - v0.position;
        const math::Vec3 e2 = v2.position - v0.position;
        const float du1 = v1.uv.x - v0.uv.x;
        const float dv1 = v1.uv.y - v0.uv.y;
        const float du2 = v2.uv.x - v0.uv.x;
        const float dv2 = v2.uv.y - v0.uv.y;
        const float det = du1 * dv2 - du2 * dv1;
        if (std::abs(det) < 1e-8f) {
            continue;
        }
        const float inv = 1.0f / det;
        const math::Vec3 sdir = (e1 * dv2 - e2 * dv1) * inv;
        const math::Vec3 tdir = (e2 * du1 - e1 * du2) * inv;
        tan1[i0] = tan1[i0] + sdir;
        tan1[i1] = tan1[i1] + sdir;
        tan1[i2] = tan1[i2] + sdir;
        tan2[i0] = tan2[i0] + tdir;
        tan2[i1] = tan2[i1] + tdir;
        tan2[i2] = tan2[i2] + tdir;
    }

    for (size_t i = 0U; i < mesh.vertices.size(); ++i) {
        const math::Vec3 n = math::normalize(mesh.vertices[i].normal);
        const math::Vec3 t = tan1[i];
        math::Vec3 ortho = t - n * math::dot(n, t);
        if (math::length_sq(ortho) < 1e-10f) {
            const math::Vec3 ref =
                std::abs(n.y) < 0.99f ? math::Vec3{0.0f, 1.0f, 0.0f} : math::Vec3{1.0f, 0.0f, 0.0f};
            ortho = math::normalize(math::cross(ref, n));
            mesh.vertices[i].tangent = {ortho.x, ortho.y, ortho.z, 1.0f};
        } else {
            ortho = math::normalize(ortho);
            const float hand = math::dot(math::cross(n, ortho), tan2[i]) < 0.0f ? -1.0f : 1.0f;
            mesh.vertices[i].tangent = {ortho.x, ortho.y, ortho.z, hand};
        }
    }
}

MeshData make_box_mesh(math::Vec3 h, std::string_view name) {
    MeshData m;
    m.name = std::string(name);
    auto add_face = [&](math::Vec3 n, math::Vec3 p0, math::Vec3 p1, math::Vec3 p2, math::Vec3 p3) {
        const auto base = static_cast<uint32_t>(m.vertices.size());
        m.vertices.push_back({p0, n, {1, 0, 0, 1}, {0, 1}});
        m.vertices.push_back({p1, n, {1, 0, 0, 1}, {1, 1}});
        m.vertices.push_back({p2, n, {1, 0, 0, 1}, {1, 0}});
        m.vertices.push_back({p3, n, {1, 0, 0, 1}, {0, 0}});
        m.indices.insert(m.indices.end(), {base, base + 1U, base + 2U, base, base + 2U, base + 3U});
    };
    add_face({0, 0, 1}, {-h.x, -h.y, h.z}, {h.x, -h.y, h.z}, {h.x, h.y, h.z}, {-h.x, h.y, h.z});
    add_face({0, 0, -1}, {h.x, -h.y, -h.z}, {-h.x, -h.y, -h.z}, {-h.x, h.y, -h.z},
             {h.x, h.y, -h.z});
    add_face({1, 0, 0}, {h.x, -h.y, h.z}, {h.x, -h.y, -h.z}, {h.x, h.y, -h.z}, {h.x, h.y, h.z});
    add_face({-1, 0, 0}, {-h.x, -h.y, -h.z}, {-h.x, -h.y, h.z}, {-h.x, h.y, h.z},
             {-h.x, h.y, -h.z});
    add_face({0, 1, 0}, {-h.x, h.y, h.z}, {h.x, h.y, h.z}, {h.x, h.y, -h.z}, {-h.x, h.y, -h.z});
    add_face({0, -1, 0}, {-h.x, -h.y, -h.z}, {h.x, -h.y, -h.z}, {h.x, -h.y, h.z},
             {-h.x, -h.y, h.z});
    m.submeshes.push_back(Submesh{0U, static_cast<uint32_t>(m.indices.size()), 0, {}});
    compute_mesh_tangents(m);
    compute_mesh_bounds(m);
    return m;
}

MeshData make_sphere_mesh(float radius, uint32_t segments, uint32_t rings, std::string_view name) {
    MeshData m;
    m.name = std::string(name);
    segments = std::max(segments, 6U);
    rings = std::max(rings, 4U);
    for (uint32_t y = 0U; y <= rings; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(rings);
        const float phi = v * math::kPi;
        for (uint32_t x = 0U; x <= segments; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(segments);
            const float theta = u * 2.0f * math::kPi;
            const math::Vec3 n{std::sin(phi) * std::cos(theta), std::cos(phi),
                               std::sin(phi) * std::sin(theta)};
            const math::Vec3 t{-std::sin(theta), 0.0f, std::cos(theta)};
            m.vertices.push_back({n * radius, n, {t.x, t.y, t.z, 1.0f}, {u, v}});
        }
    }
    const uint32_t stride = segments + 1U;
    for (uint32_t y = 0U; y < rings; ++y) {
        for (uint32_t x = 0U; x < segments; ++x) {
            const uint32_t a = y * stride + x;
            const uint32_t b = (y + 1U) * stride + x;
            const uint32_t c = (y + 1U) * stride + (x + 1U);
            const uint32_t d = y * stride + (x + 1U);
            m.indices.insert(m.indices.end(), {a, c, b, a, d, c});
        }
    }
    m.submeshes.push_back(Submesh{0U, static_cast<uint32_t>(m.indices.size()), 0, {}});
    compute_mesh_bounds(m);
    return m;
}

MeshData make_plane_mesh(float width, float depth, std::string_view name) {
    MeshData m;
    m.name = std::string(name);
    const float hx = width * 0.5f;
    const float hz = depth * 0.5f;
    m.vertices = {
        {{-hx, 0.0f, hz}, {0, 1, 0}, {1, 0, 0, 1}, {0, 1}},
        {{hx, 0.0f, hz}, {0, 1, 0}, {1, 0, 0, 1}, {1, 1}},
        {{hx, 0.0f, -hz}, {0, 1, 0}, {1, 0, 0, 1}, {1, 0}},
        {{-hx, 0.0f, -hz}, {0, 1, 0}, {1, 0, 0, 1}, {0, 0}},
    };
    m.indices = {0U, 1U, 2U, 0U, 2U, 3U};
    m.submeshes.push_back(Submesh{0U, 6U, 0, {}});
    compute_mesh_bounds(m);
    return m;
}

MeshData make_cylinder_mesh(float radius, float height, uint32_t segments, std::string_view name) {
    MeshData m;
    m.name = std::string(name);
    segments = std::max(segments, 6U);
    const float hy = height * 0.5f;
    // Side wall
    for (uint32_t i = 0U; i <= segments; ++i) {
        const float u = static_cast<float>(i) / static_cast<float>(segments);
        const float a = u * 2.0f * math::kPi;
        const float cx = std::cos(a);
        const float sz = std::sin(a);
        const math::Vec3 n{cx, 0.0f, sz};
        const math::Vec4 t{-sz, 0.0f, cx, 1.0f};
        m.vertices.push_back({{cx * radius, -hy, sz * radius}, n, t, {u, 1.0f}});
        m.vertices.push_back({{cx * radius, hy, sz * radius}, n, t, {u, 0.0f}});
    }
    for (uint32_t i = 0U; i < segments; ++i) {
        const uint32_t b = i * 2U;
        m.indices.insert(m.indices.end(), {b, b + 1U, b + 3U, b, b + 3U, b + 2U});
    }
    // Top & bottom caps
    for (int cap = 0; cap < 2; ++cap) {
        const bool top = (cap == 0);
        const float y = top ? hy : -hy;
        const math::Vec3 n{0.0f, top ? 1.0f : -1.0f, 0.0f};
        const auto center_idx = static_cast<uint32_t>(m.vertices.size());
        m.vertices.push_back({{0.0f, y, 0.0f}, n, {1, 0, 0, 1}, {0.5f, 0.5f}});
        for (uint32_t i = 0U; i <= segments; ++i) {
            const float a = static_cast<float>(i) / static_cast<float>(segments) * 2.0f * math::kPi;
            const float cx = std::cos(a);
            const float sz = std::sin(a);
            m.vertices.push_back({{cx * radius, y, sz * radius},
                                  n,
                                  {1, 0, 0, 1},
                                  {0.5f + 0.5f * cx, 0.5f + 0.5f * sz}});
        }
        for (uint32_t i = 0U; i < segments; ++i) {
            if (top) {
                m.indices.insert(m.indices.end(),
                                 {center_idx, center_idx + 1U + i + 1U, center_idx + 1U + i});
            } else {
                m.indices.insert(m.indices.end(),
                                 {center_idx, center_idx + 1U + i, center_idx + 1U + i + 1U});
            }
        }
    }
    m.submeshes.push_back(Submesh{0U, static_cast<uint32_t>(m.indices.size()), 0, {}});
    compute_mesh_bounds(m);
    return m;
}

} // namespace astral::assets
