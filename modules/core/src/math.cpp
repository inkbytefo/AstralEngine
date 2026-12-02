#include "astral/core/math.hpp"

#include <cmath>

namespace astral::math {

Quat Quat::from_axis_angle(const Vec3& axis, float angle_rad) noexcept {
    const Vec3 n = normalize(axis);
    const float half = angle_rad * 0.5f;
    const float s = std::sin(half);
    return Quat{n.x * s, n.y * s, n.z * s, std::cos(half)}.normalized();
}

Quat Quat::from_euler_yxz(float yaw_rad, float pitch_rad, float roll_rad) noexcept {
    const Quat qy = from_axis_angle(Vec3::unit_y(), yaw_rad);
    const Quat qx = from_axis_angle(Vec3::unit_x(), pitch_rad);
    const Quat qz = from_axis_angle(Vec3::unit_z(), roll_rad);
    return (qy * qx * qz).normalized();
}

Quat Quat::normalized() const noexcept {
    const float len = std::sqrt(x * x + y * y + z * z + w * w);
    if (len <= kEpsilon) {
        return identity();
    }
    const float inv = 1.0f / len;
    return {x * inv, y * inv, z * inv, w * inv};
}

Quat Quat::operator*(const Quat& r) const noexcept {
    return {
        w * r.x + x * r.w + y * r.z - z * r.y,
        w * r.y - x * r.z + y * r.w + z * r.x,
        w * r.z + x * r.y - y * r.x + z * r.w,
        w * r.w - x * r.x - y * r.y - z * r.z,
    };
}

Vec3 Quat::rotate(const Vec3& v) const noexcept {
    const Vec3 qv{x, y, z};
    const Vec3 t = 2.0f * cross(qv, v);
    return v + w * t + cross(qv, t);
}

Quat Quat::slerp(const Quat& a, const Quat& b, float t) noexcept {
    Quat end = b;
    float cos_theta = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (cos_theta < 0.0f) {
        cos_theta = -cos_theta;
        end = {-b.x, -b.y, -b.z, -b.w};
    }
    if (cos_theta > 0.9995f) {
        return Quat{lerp(a.x, end.x, t), lerp(a.y, end.y, t), lerp(a.z, end.z, t),
                    lerp(a.w, end.w, t)}
            .normalized();
    }
    const float theta = std::acos(std::clamp(cos_theta, -1.0f, 1.0f));
    const float sin_theta = std::sin(theta);
    const float wa = std::sin((1.0f - t) * theta) / sin_theta;
    const float wb = std::sin(t * theta) / sin_theta;
    return {a.x * wa + end.x * wb, a.y * wa + end.y * wb, a.z * wa + end.z * wb,
            a.w * wa + end.w * wb};
}

Mat3 Mat3::from_quat(const Quat& q) noexcept {
    const Quat n = q.normalized();
    const float xx = n.x * n.x;
    const float yy = n.y * n.y;
    const float zz = n.z * n.z;
    const float xy = n.x * n.y;
    const float xz = n.x * n.z;
    const float yz = n.y * n.z;
    const float wx = n.w * n.x;
    const float wy = n.w * n.y;
    const float wz = n.w * n.z;
    return Mat3{std::array<Vec3, 3>{{
        {1.0f - 2.0f * (yy + zz), 2.0f * (xy + wz), 2.0f * (xz - wy)},
        {2.0f * (xy - wz), 1.0f - 2.0f * (xx + zz), 2.0f * (yz + wx)},
        {2.0f * (xz + wy), 2.0f * (yz - wx), 1.0f - 2.0f * (xx + yy)},
    }}};
}

Vec3 Mat3::operator*(const Vec3& v) const noexcept {
    return cols[0] * v.x + cols[1] * v.y + cols[2] * v.z;
}

Mat3 Mat3::operator*(const Mat3& r) const noexcept {
    return Mat3{
        std::array<Vec3, 3>{{(*this) * r.cols[0], (*this) * r.cols[1], (*this) * r.cols[2]}}};
}

Mat3 Mat3::transposed() const noexcept {
    return Mat3{std::array<Vec3, 3>{{
        {cols[0].x, cols[1].x, cols[2].x},
        {cols[0].y, cols[1].y, cols[2].y},
        {cols[0].z, cols[1].z, cols[2].z},
    }}};
}

Mat4 Mat4::translation(const Vec3& t) noexcept {
    Mat4 m = identity();
    m.cols[3] = {t.x, t.y, t.z, 1.0f};
    return m;
}

Mat4 Mat4::scale(const Vec3& s) noexcept {
    Mat4 m = identity();
    m.cols[0].x = s.x;
    m.cols[1].y = s.y;
    m.cols[2].z = s.z;
    return m;
}

Mat4 Mat4::from_quat(const Quat& q) noexcept {
    const Mat3 r = Mat3::from_quat(q);
    Mat4 m = identity();
    m.cols[0] = {r.cols[0].x, r.cols[0].y, r.cols[0].z, 0.0f};
    m.cols[1] = {r.cols[1].x, r.cols[1].y, r.cols[1].z, 0.0f};
    m.cols[2] = {r.cols[2].x, r.cols[2].y, r.cols[2].z, 0.0f};
    return m;
}

Mat4 Mat4::trs(const Vec3& t, const Quat& r, const Vec3& s) noexcept {
    const Mat3 rot = Mat3::from_quat(r);
    Mat4 m = identity();
    const Vec3 c0 = rot.cols[0] * s.x;
    const Vec3 c1 = rot.cols[1] * s.y;
    const Vec3 c2 = rot.cols[2] * s.z;
    m.cols[0] = {c0.x, c0.y, c0.z, 0.0f};
    m.cols[1] = {c1.x, c1.y, c1.z, 0.0f};
    m.cols[2] = {c2.x, c2.y, c2.z, 0.0f};
    m.cols[3] = {t.x, t.y, t.z, 1.0f};
    return m;
}

Mat4 Mat4::look_at_rh(const Vec3& eye, const Vec3& target, const Vec3& up) noexcept {
    const Vec3 f = normalize(target - eye);
    const Vec3 s = normalize(cross(f, up));
    const Vec3 u = cross(s, f);
    Mat4 m = identity();
    m.cols[0] = {s.x, u.x, -f.x, 0.0f};
    m.cols[1] = {s.y, u.y, -f.y, 0.0f};
    m.cols[2] = {s.z, u.z, -f.z, 0.0f};
    m.cols[3] = {-dot(s, eye), -dot(u, eye), dot(f, eye), 1.0f};
    return m;
}

Mat4 Mat4::perspective_reverse_z_inf_rh(float fov_y_rad, float aspect, float near_plane,
                                        bool vulkan_y_flip) noexcept {
    const float f = 1.0f / std::tan(fov_y_rad * 0.5f);
    Mat4 m{};
    m.cols[0] = {f / aspect, 0.0f, 0.0f, 0.0f};
    m.cols[1] = {0.0f, vulkan_y_flip ? -f : f, 0.0f, 0.0f};
    m.cols[2] = {0.0f, 0.0f, 0.0f, -1.0f};
    m.cols[3] = {0.0f, 0.0f, near_plane, 0.0f};
    return m;
}

Mat4 Mat4::perspective_reverse_z_rh(float fov_y_rad, float aspect, float near_plane,
                                    float far_plane, bool vulkan_y_flip) noexcept {
    const float f = 1.0f / std::tan(fov_y_rad * 0.5f);
    const float inv_range = 1.0f / (far_plane - near_plane);
    Mat4 m{};
    m.cols[0] = {f / aspect, 0.0f, 0.0f, 0.0f};
    m.cols[1] = {0.0f, vulkan_y_flip ? -f : f, 0.0f, 0.0f};
    m.cols[2] = {0.0f, 0.0f, near_plane * inv_range, -1.0f};
    m.cols[3] = {0.0f, 0.0f, (far_plane * near_plane) * inv_range, 0.0f};
    return m;
}

Mat4 Mat4::ortho_reverse_z_rh(float left, float right, float bottom, float top, float near_plane,
                              float far_plane, bool vulkan_y_flip) noexcept {
    const float inv_rl = 1.0f / (right - left);
    const float inv_tb = 1.0f / (top - bottom);
    const float inv_fn = 1.0f / (far_plane - near_plane);
    const float y_sign = vulkan_y_flip ? -1.0f : 1.0f;
    Mat4 m = identity();
    m.cols[0].x = 2.0f * inv_rl;
    m.cols[1].y = y_sign * 2.0f * inv_tb;
    m.cols[2].z = inv_fn;
    m.cols[3].x = -(right + left) * inv_rl;
    m.cols[3].y = -y_sign * (top + bottom) * inv_tb;
    m.cols[3].z = far_plane * inv_fn;
    return m;
}

Vec4 Mat4::operator*(const Vec4& v) const noexcept {
    return cols[0] * v.x + cols[1] * v.y + cols[2] * v.z + cols[3] * v.w;
}

Mat4 Mat4::operator*(const Mat4& r) const noexcept {
    return Mat4{std::array<Vec4, 4>{
        {(*this) * r.cols[0], (*this) * r.cols[1], (*this) * r.cols[2], (*this) * r.cols[3]}}};
}

Vec3 Mat4::transform_point(const Vec3& p) const noexcept {
    const Vec4 res = (*this) * Vec4{p.x, p.y, p.z, 1.0f};
    return res.xyz();
}

Vec3 Mat4::transform_vector(const Vec3& v) const noexcept {
    const Vec4 res = (*this) * Vec4{v.x, v.y, v.z, 0.0f};
    return res.xyz();
}

Mat4 Mat4::transposed() const noexcept {
    return Mat4{std::array<Vec4, 4>{{
        {cols[0].x, cols[1].x, cols[2].x, cols[3].x},
        {cols[0].y, cols[1].y, cols[2].y, cols[3].y},
        {cols[0].z, cols[1].z, cols[2].z, cols[3].z},
        {cols[0].w, cols[1].w, cols[2].w, cols[3].w},
    }}};
}

Mat4 Mat4::inverse() const noexcept {
    const float c00 = cols[2].z * cols[3].w - cols[3].z * cols[2].w;
    const float c02 = cols[1].z * cols[3].w - cols[3].z * cols[1].w;
    const float c03 = cols[1].z * cols[2].w - cols[2].z * cols[1].w;

    const float c04 = cols[2].y * cols[3].w - cols[3].y * cols[2].w;
    const float c06 = cols[1].y * cols[3].w - cols[3].y * cols[1].w;
    const float c07 = cols[1].y * cols[2].w - cols[2].y * cols[1].w;

    const float c08 = cols[2].y * cols[3].z - cols[3].y * cols[2].z;
    const float c10 = cols[1].y * cols[3].z - cols[3].y * cols[1].z;
    const float c11 = cols[1].y * cols[2].z - cols[2].y * cols[1].z;

    const float c12 = cols[2].x * cols[3].w - cols[3].x * cols[2].w;
    const float c14 = cols[1].x * cols[3].w - cols[3].x * cols[1].w;
    const float c15 = cols[1].x * cols[2].w - cols[2].x * cols[1].w;

    const float c16 = cols[2].x * cols[3].z - cols[3].x * cols[2].z;
    const float c18 = cols[1].x * cols[3].z - cols[3].x * cols[1].z;
    const float c19 = cols[1].x * cols[2].z - cols[2].x * cols[1].z;

    const float c20 = cols[2].x * cols[3].y - cols[3].x * cols[2].y;
    const float c22 = cols[1].x * cols[3].y - cols[3].x * cols[1].y;
    const float c23 = cols[1].x * cols[2].y - cols[2].x * cols[1].y;

    const Vec4 fac0{c00, c00, c02, c03};
    const Vec4 fac1{c04, c04, c06, c07};
    const Vec4 fac2{c08, c08, c10, c11};
    const Vec4 fac3{c12, c12, c14, c15};
    const Vec4 fac4{c16, c16, c18, c19};
    const Vec4 fac5{c20, c20, c22, c23};

    const Vec4 vec0{cols[1].x, cols[0].x, cols[0].x, cols[0].x};
    const Vec4 vec1{cols[1].y, cols[0].y, cols[0].y, cols[0].y};
    const Vec4 vec2{cols[1].z, cols[0].z, cols[0].z, cols[0].z};
    const Vec4 vec3{cols[1].w, cols[0].w, cols[0].w, cols[0].w};

    auto mul_cw = [](const Vec4& a, const Vec4& b) {
        return Vec4{a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w};
    };

    const Vec4 inv0 = mul_cw(vec1, fac0) - mul_cw(vec2, fac1) + mul_cw(vec3, fac2);
    const Vec4 inv1 = mul_cw(vec0, fac0) - mul_cw(vec2, fac3) + mul_cw(vec3, fac4);
    const Vec4 inv2 = mul_cw(vec0, fac1) - mul_cw(vec1, fac3) + mul_cw(vec3, fac5);
    const Vec4 inv3 = mul_cw(vec0, fac2) - mul_cw(vec1, fac4) + mul_cw(vec2, fac5);

    const Vec4 sign_a{1.0f, -1.0f, 1.0f, -1.0f};
    const Vec4 sign_b{-1.0f, 1.0f, -1.0f, 1.0f};

    Mat4 inv{std::array<Vec4, 4>{
        {mul_cw(inv0, sign_a), mul_cw(inv1, sign_b), mul_cw(inv2, sign_a), mul_cw(inv3, sign_b)}}};
    const Vec4 row0{inv.cols[0].x, inv.cols[1].x, inv.cols[2].x, inv.cols[3].x};
    const float det = dot(cols[0], row0);
    if (std::fabs(det) <= 1.0e-12f) {
        return identity();
    }
    const float inv_det = 1.0f / det;
    for (Vec4& c : inv.cols) {
        c = c * inv_det;
    }
    return inv;
}

Transform Transform::combine(const Transform& child) const noexcept {
    Transform out;
    out.scale = scale * child.scale;
    out.rotation = (rotation * child.rotation).normalized();
    out.position = position + rotation.rotate(scale * child.position);
    return out;
}

Transform Transform::interpolate(const Transform& a, const Transform& b, float alpha) noexcept {
    return Transform{
        lerp(a.position, b.position, alpha),
        Quat::slerp(a.rotation, b.rotation, alpha),
        lerp(a.scale, b.scale, alpha),
    };
}

} // namespace astral::math
