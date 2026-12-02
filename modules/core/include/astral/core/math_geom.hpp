#pragma once

#include "astral/core/math.hpp"

#include <array>
#include <limits>
#include <optional>

namespace astral::math {

struct AABB {
    Vec3 min{std::numeric_limits<float>::max(), std::numeric_limits<float>::max(),
             std::numeric_limits<float>::max()};
    Vec3 max{std::numeric_limits<float>::lowest(), std::numeric_limits<float>::lowest(),
             std::numeric_limits<float>::lowest()};

    [[nodiscard]] static constexpr AABB empty() noexcept { return AABB{}; }
    [[nodiscard]] bool is_valid() const noexcept {
        return min.x <= max.x && min.y <= max.y && min.z <= max.z;
    }

    void expand(const Vec3& p) noexcept {
        min.x = std::min(min.x, p.x);
        min.y = std::min(min.y, p.y);
        min.z = std::min(min.z, p.z);
        max.x = std::max(max.x, p.x);
        max.y = std::max(max.y, p.y);
        max.z = std::max(max.z, p.z);
    }

    void expand(const AABB& other) noexcept {
        if (!other.is_valid()) {
            return;
        }
        expand(other.min);
        expand(other.max);
    }

    [[nodiscard]] Vec3 center() const noexcept { return (min + max) * 0.5f; }
    [[nodiscard]] Vec3 extents() const noexcept { return (max - min) * 0.5f; }
    [[nodiscard]] bool contains(const Vec3& p) const noexcept {
        return p.x >= min.x && p.x <= max.x && p.y >= min.y && p.y <= max.y && p.z >= min.z &&
               p.z <= max.z;
    }
    [[nodiscard]] bool intersects(const AABB& o) const noexcept {
        return min.x <= o.max.x && max.x >= o.min.x && min.y <= o.max.y && max.y >= o.min.y &&
               min.z <= o.max.z && max.z >= o.min.z;
    }
    [[nodiscard]] AABB transformed(const Mat4& m) const noexcept;
};

struct Sphere {
    Vec3 center = Vec3::zero();
    float radius = 0.0f;

    [[nodiscard]] bool contains(const Vec3& p) const noexcept {
        return length_sq(p - center) <= radius * radius;
    }
    [[nodiscard]] bool intersects(const Sphere& o) const noexcept {
        const float r = radius + o.radius;
        return length_sq(o.center - center) <= r * r;
    }
};

struct Plane {
    Vec3 normal = Vec3::unit_y();
    float distance = 0.0f; // dot(normal, p) + distance >= 0 is inside.

    [[nodiscard]] float signed_distance(const Vec3& p) const noexcept {
        return dot(normal, p) + distance;
    }
    [[nodiscard]] Plane normalized() const noexcept {
        const float len = length(normal);
        if (len <= kEpsilon) {
            return *this;
        }
        return Plane{normal / len, distance / len};
    }
};

struct Frustum {
    // Planes ordered: Left(0), Right(1), Bottom(2), Top(3), Near(4), Far(5).
    std::array<Plane, 6> planes{};

    [[nodiscard]] static Frustum from_view_proj(const Mat4& vp, bool vulkan_y_flip = true) noexcept;
    [[nodiscard]] bool intersects_aabb(const AABB& box) const noexcept;
    [[nodiscard]] bool intersects_sphere(const Sphere& sphere) const noexcept;
};

struct Ray {
    Vec3 origin = Vec3::zero();
    Vec3 direction = {0.0f, 0.0f, -1.0f};

    [[nodiscard]] Vec3 at(float t) const noexcept { return origin + direction * t; }
    [[nodiscard]] std::optional<float> intersect_aabb(const AABB& box) const noexcept;
    [[nodiscard]] std::optional<float> intersect_sphere(const Sphere& sphere) const noexcept;
};

} // namespace astral::math
