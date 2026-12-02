#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <numbers>

namespace astral::math {

inline constexpr float kPi = std::numbers::pi_v<float>;
inline constexpr float kTwoPi = 2.0f * kPi;
inline constexpr float kHalfPi = 0.5f * kPi;
inline constexpr float kDegToRad = kPi / 180.0f;
inline constexpr float kRadToDeg = 180.0f / kPi;
inline constexpr float kEpsilon = 1.0e-6f;

[[nodiscard]] constexpr float radians(float deg) noexcept {
    return deg * kDegToRad;
}
[[nodiscard]] constexpr float degrees(float rad) noexcept {
    return rad * kRadToDeg;
}
[[nodiscard]] constexpr float lerp(float a, float b, float t) noexcept {
    return a + (b - a) * t;
}

struct Vec2 {
    float x = 0.0f;
    float y = 0.0f;

    [[nodiscard]] constexpr Vec2 operator+(const Vec2& r) const noexcept {
        return {x + r.x, y + r.y};
    }
    [[nodiscard]] constexpr Vec2 operator-(const Vec2& r) const noexcept {
        return {x - r.x, y - r.y};
    }
    [[nodiscard]] constexpr Vec2 operator*(float s) const noexcept { return {x * s, y * s}; }
    [[nodiscard]] constexpr Vec2 operator/(float s) const noexcept { return {x / s, y / s}; }
    [[nodiscard]] constexpr Vec2 operator-() const noexcept { return {-x, -y}; }
    [[nodiscard]] constexpr bool operator==(const Vec2&) const noexcept = default;
};

struct Vec3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;

    [[nodiscard]] static constexpr Vec3 zero() noexcept { return {0.0f, 0.0f, 0.0f}; }
    [[nodiscard]] static constexpr Vec3 one() noexcept { return {1.0f, 1.0f, 1.0f}; }
    [[nodiscard]] static constexpr Vec3 unit_x() noexcept { return {1.0f, 0.0f, 0.0f}; }
    [[nodiscard]] static constexpr Vec3 unit_y() noexcept { return {0.0f, 1.0f, 0.0f}; }
    [[nodiscard]] static constexpr Vec3 unit_z() noexcept { return {0.0f, 0.0f, 1.0f}; }

    [[nodiscard]] constexpr Vec3 operator+(const Vec3& r) const noexcept {
        return {x + r.x, y + r.y, z + r.z};
    }
    [[nodiscard]] constexpr Vec3 operator-(const Vec3& r) const noexcept {
        return {x - r.x, y - r.y, z - r.z};
    }
    [[nodiscard]] constexpr Vec3 operator*(float s) const noexcept { return {x * s, y * s, z * s}; }
    [[nodiscard]] constexpr Vec3 operator*(const Vec3& r) const noexcept {
        return {x * r.x, y * r.y, z * r.z};
    }
    [[nodiscard]] constexpr Vec3 operator/(float s) const noexcept { return {x / s, y / s, z / s}; }
    [[nodiscard]] constexpr Vec3 operator-() const noexcept { return {-x, -y, -z}; }
    constexpr Vec3& operator+=(const Vec3& r) noexcept {
        x += r.x;
        y += r.y;
        z += r.z;
        return *this;
    }
    constexpr Vec3& operator-=(const Vec3& r) noexcept {
        x -= r.x;
        y -= r.y;
        z -= r.z;
        return *this;
    }
    constexpr Vec3& operator*=(float s) noexcept {
        x *= s;
        y *= s;
        z *= s;
        return *this;
    }
    [[nodiscard]] constexpr bool operator==(const Vec3&) const noexcept = default;
};

struct DVec3 {
    double x = 0.0;
    double y = 0.0;
    double z = 0.0;

    [[nodiscard]] constexpr Vec3 to_vec3() const noexcept {
        return {static_cast<float>(x), static_cast<float>(y), static_cast<float>(z)};
    }
    [[nodiscard]] static constexpr DVec3 from_vec3(const Vec3& v) noexcept {
        return {static_cast<double>(v.x), static_cast<double>(v.y), static_cast<double>(v.z)};
    }
    [[nodiscard]] constexpr DVec3 operator+(const DVec3& r) const noexcept {
        return {x + r.x, y + r.y, z + r.z};
    }
    [[nodiscard]] constexpr DVec3 operator-(const DVec3& r) const noexcept {
        return {x - r.x, y - r.y, z - r.z};
    }
    [[nodiscard]] constexpr bool operator==(const DVec3&) const noexcept = default;
};

struct Vec4 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 0.0f;

    [[nodiscard]] constexpr Vec3 xyz() const noexcept { return {x, y, z}; }
    [[nodiscard]] constexpr Vec4 operator+(const Vec4& r) const noexcept {
        return {x + r.x, y + r.y, z + r.z, w + r.w};
    }
    [[nodiscard]] constexpr Vec4 operator-(const Vec4& r) const noexcept {
        return {x - r.x, y - r.y, z - r.z, w - r.w};
    }
    [[nodiscard]] constexpr Vec4 operator*(float s) const noexcept {
        return {x * s, y * s, z * s, w * s};
    }
    [[nodiscard]] constexpr bool operator==(const Vec4&) const noexcept = default;
};

struct Color {
    float r = 1.0f;
    float g = 1.0f;
    float b = 1.0f;
    float a = 1.0f;

    [[nodiscard]] constexpr Vec4 to_vec4() const noexcept { return {r, g, b, a}; }
    [[nodiscard]] constexpr bool operator==(const Color&) const noexcept = default;
};

[[nodiscard]] constexpr Vec2 operator*(float s, const Vec2& v) noexcept {
    return v * s;
}
[[nodiscard]] constexpr Vec3 operator*(float s, const Vec3& v) noexcept {
    return v * s;
}
[[nodiscard]] constexpr Vec4 operator*(float s, const Vec4& v) noexcept {
    return v * s;
}

[[nodiscard]] constexpr float dot(const Vec2& a, const Vec2& b) noexcept {
    return a.x * b.x + a.y * b.y;
}
[[nodiscard]] constexpr float dot(const Vec3& a, const Vec3& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}
[[nodiscard]] constexpr float dot(const Vec4& a, const Vec4& b) noexcept {
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}
[[nodiscard]] constexpr Vec3 cross(const Vec3& a, const Vec3& b) noexcept {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
[[nodiscard]] constexpr float length_sq(const Vec3& v) noexcept {
    return dot(v, v);
}
[[nodiscard]] inline float length(const Vec3& v) noexcept {
    return std::sqrt(length_sq(v));
}
[[nodiscard]] inline float length(const Vec2& v) noexcept {
    return std::sqrt(dot(v, v));
}

[[nodiscard]] inline Vec3 normalize(const Vec3& v) noexcept {
    const float len = length(v);
    return len > kEpsilon ? (v / len) : Vec3::zero();
}
[[nodiscard]] constexpr Vec3 lerp(const Vec3& a, const Vec3& b, float t) noexcept {
    return a + (b - a) * t;
}

struct Quat {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
    float w = 1.0f;

    [[nodiscard]] static constexpr Quat identity() noexcept { return {0.0f, 0.0f, 0.0f, 1.0f}; }
    [[nodiscard]] static Quat from_axis_angle(const Vec3& axis, float angle_rad) noexcept;
    [[nodiscard]] static Quat from_euler_yxz(float yaw_rad, float pitch_rad,
                                             float roll_rad) noexcept;

    [[nodiscard]] Quat normalized() const noexcept;
    [[nodiscard]] constexpr Quat conjugate() const noexcept { return {-x, -y, -z, w}; }
    [[nodiscard]] Quat operator*(const Quat& r) const noexcept;
    [[nodiscard]] Vec3 rotate(const Vec3& v) const noexcept;
    [[nodiscard]] static Quat slerp(const Quat& a, const Quat& b, float t) noexcept;
    [[nodiscard]] constexpr bool operator==(const Quat&) const noexcept = default;
};

// Column-major 3x3 matrix.
struct Mat3 {
    std::array<Vec3, 3> cols{{{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}};

    [[nodiscard]] static constexpr Mat3 identity() noexcept { return Mat3{}; }
    [[nodiscard]] static Mat3 from_quat(const Quat& q) noexcept;
    [[nodiscard]] Vec3 operator*(const Vec3& v) const noexcept;
    [[nodiscard]] Mat3 operator*(const Mat3& r) const noexcept;
    [[nodiscard]] Mat3 transposed() const noexcept;
};

// Column-major 4x4 matrix; right-handed, +Y up, -Z forward.
struct Mat4 {
    std::array<Vec4, 4> cols{{
        {1.0f, 0.0f, 0.0f, 0.0f},
        {0.0f, 1.0f, 0.0f, 0.0f},
        {0.0f, 0.0f, 1.0f, 0.0f},
        {0.0f, 0.0f, 0.0f, 1.0f},
    }};

    [[nodiscard]] static constexpr Mat4 identity() noexcept { return Mat4{}; }
    [[nodiscard]] static Mat4 translation(const Vec3& t) noexcept;
    [[nodiscard]] static Mat4 scale(const Vec3& s) noexcept;
    [[nodiscard]] static Mat4 from_quat(const Quat& q) noexcept;
    [[nodiscard]] static Mat4 trs(const Vec3& t, const Quat& r, const Vec3& s) noexcept;
    [[nodiscard]] static Mat4 look_at_rh(const Vec3& eye, const Vec3& target,
                                         const Vec3& up) noexcept;

    // Reverse-Z infinite perspective (Vulkan NDC Y-down optional via flip_y, depth 1=near, 0=inf).
    [[nodiscard]] static Mat4 perspective_reverse_z_inf_rh(float fov_y_rad, float aspect,
                                                           float near_plane,
                                                           bool vulkan_y_flip = true) noexcept;
    // Reverse-Z finite perspective (depth 1=near, 0=far).
    [[nodiscard]] static Mat4 perspective_reverse_z_rh(float fov_y_rad, float aspect,
                                                       float near_plane, float far_plane,
                                                       bool vulkan_y_flip = true) noexcept;
    // Reverse-Z orthographic (depth 1=near, 0=far) for shadow cascades.
    [[nodiscard]] static Mat4 ortho_reverse_z_rh(float left, float right, float bottom, float top,
                                                 float near_plane, float far_plane,
                                                 bool vulkan_y_flip = true) noexcept;

    [[nodiscard]] Vec4 operator*(const Vec4& v) const noexcept;
    [[nodiscard]] Mat4 operator*(const Mat4& r) const noexcept;
    [[nodiscard]] Vec3 transform_point(const Vec3& p) const noexcept;
    [[nodiscard]] Vec3 transform_vector(const Vec3& v) const noexcept;
    [[nodiscard]] Mat4 transposed() const noexcept;
    [[nodiscard]] Mat4 inverse() const noexcept;
};

struct Transform {
    Vec3 position = Vec3::zero();
    Quat rotation = Quat::identity();
    Vec3 scale = Vec3::one();

    [[nodiscard]] static constexpr Transform identity() noexcept { return Transform{}; }
    [[nodiscard]] Mat4 to_matrix() const noexcept { return Mat4::trs(position, rotation, scale); }
    [[nodiscard]] Transform combine(const Transform& child) const noexcept;
    [[nodiscard]] static Transform interpolate(const Transform& a, const Transform& b,
                                               float alpha) noexcept;
    [[nodiscard]] constexpr bool operator==(const Transform&) const noexcept = default;
};

} // namespace astral::math
