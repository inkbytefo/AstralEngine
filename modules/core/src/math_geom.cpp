#include "astral/core/math_geom.hpp"

#include <algorithm>
#include <cmath>

namespace astral::math {

AABB AABB::transformed(const Mat4& m) const noexcept {
    if (!is_valid()) {
        return empty();
    }
    const Vec3 c = center();
    const Vec3 e = extents();
    const Vec3 new_c = m.transform_point(c);
    const Vec3 new_e{
        std::fabs(m.cols[0].x) * e.x + std::fabs(m.cols[1].x) * e.y + std::fabs(m.cols[2].x) * e.z,
        std::fabs(m.cols[0].y) * e.x + std::fabs(m.cols[1].y) * e.y + std::fabs(m.cols[2].y) * e.z,
        std::fabs(m.cols[0].z) * e.x + std::fabs(m.cols[1].z) * e.y + std::fabs(m.cols[2].z) * e.z,
    };
    return AABB{new_c - new_e, new_c + new_e};
}

Frustum Frustum::from_view_proj(const Mat4& vp, bool vulkan_y_flip) noexcept {
    const Mat4 r = vp.transposed();
    const Vec4& r0 = r.cols[0];
    const Vec4& r1 = r.cols[1];
    const Vec4& r2 = r.cols[2];
    const Vec4& r3 = r.cols[3];

    auto make_plane = [](const Vec4& v) { return Plane{v.xyz(), v.w}.normalized(); };

    Frustum f;
    f.planes[0] = make_plane(r3 + r0);                           // Left
    f.planes[1] = make_plane(r3 - r0);                           // Right
    f.planes[2] = make_plane(vulkan_y_flip ? r3 - r1 : r3 + r1); // Bottom
    f.planes[3] = make_plane(vulkan_y_flip ? r3 + r1 : r3 - r1); // Top
    f.planes[4] = make_plane(r3 - r2);                           // Near (reverse-Z: z <= w)
    f.planes[5] = make_plane(r2);                                // Far  (reverse-Z: z >= 0)
    return f;
}

bool Frustum::intersects_aabb(const AABB& box) const noexcept {
    if (!box.is_valid()) {
        return false;
    }
    for (const Plane& p : planes) {
        const Vec3 positive{
            p.normal.x >= 0.0f ? box.max.x : box.min.x,
            p.normal.y >= 0.0f ? box.max.y : box.min.y,
            p.normal.z >= 0.0f ? box.max.z : box.min.z,
        };
        if (p.signed_distance(positive) < 0.0f) {
            return false;
        }
    }
    return true;
}

bool Frustum::intersects_sphere(const Sphere& sphere) const noexcept {
    for (const Plane& p : planes) {
        if (p.signed_distance(sphere.center) < -sphere.radius) {
            return false;
        }
    }
    return true;
}

std::optional<float> Ray::intersect_aabb(const AABB& box) const noexcept {
    if (!box.is_valid()) {
        return std::nullopt;
    }
    float tmin = 0.0f;
    float tmax = std::numeric_limits<float>::max();

    const float orig[3] = {origin.x, origin.y, origin.z};
    const float dir[3] = {direction.x, direction.y, direction.z};
    const float bmin[3] = {box.min.x, box.min.y, box.min.z};
    const float bmax[3] = {box.max.x, box.max.y, box.max.z};

    for (int i = 0; i < 3; ++i) {
        if (std::fabs(dir[i]) < kEpsilon) {
            if (orig[i] < bmin[i] || orig[i] > bmax[i]) {
                return std::nullopt;
            }
        } else {
            const float inv = 1.0f / dir[i];
            float t1 = (bmin[i] - orig[i]) * inv;
            float t2 = (bmax[i] - orig[i]) * inv;
            if (t1 > t2) {
                std::swap(t1, t2);
            }
            tmin = std::max(tmin, t1);
            tmax = std::min(tmax, t2);
            if (tmin > tmax) {
                return std::nullopt;
            }
        }
    }
    return tmin;
}

std::optional<float> Ray::intersect_sphere(const Sphere& sphere) const noexcept {
    const Vec3 oc = origin - sphere.center;
    const float a = dot(direction, direction);
    const float half_b = dot(oc, direction);
    const float c = dot(oc, oc) - sphere.radius * sphere.radius;
    const float disc = half_b * half_b - a * c;
    if (disc < 0.0f || a <= kEpsilon) {
        return std::nullopt;
    }
    const float root = std::sqrt(disc);
    const float t0 = (-half_b - root) / a;
    if (t0 >= 0.0f) {
        return t0;
    }
    const float t1 = (-half_b + root) / a;
    if (t1 >= 0.0f) {
        return t1;
    }
    return std::nullopt;
}

} // namespace astral::math
