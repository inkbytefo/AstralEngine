#pragma once

#include "astral/physics/physics_world.hpp"

#include "jolt_adapters.hpp"
#include "jolt_init.hpp"

// clang-format off
#include <Jolt/Jolt.h>
// clang-format on

#include <Jolt/Physics/Body/BodyInterface.h>
#include <Jolt/Physics/Collision/GroupFilter.h>
#include <Jolt/Physics/Collision/Shape/Shape.h>
#include <Jolt/Physics/Constraints/Constraint.h>
#include <Jolt/Physics/PhysicsSystem.h>
#include <cmath>
#include <memory>
#include <optional>
#include <shared_mutex>
#include <unordered_map>
#include <vector>

namespace astral::physics {

namespace detail {

[[nodiscard]] inline bool is_finite_vec3(const math::Vec3& v) noexcept {
    return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
}

[[nodiscard]] inline bool is_finite_quat(const math::Quat& q) noexcept {
    if (!std::isfinite(q.x) || !std::isfinite(q.y) || !std::isfinite(q.z) || !std::isfinite(q.w)) {
        return false;
    }
    const float len_sq = q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w;
    return std::isfinite(len_sq) && len_sq > 1.0e-12f;
}

[[nodiscard]] inline bool is_finite_nonzero_dir(const math::Vec3& v) noexcept {
    if (!is_finite_vec3(v)) {
        return false;
    }
    const float len_sq = math::length_sq(v);
    return std::isfinite(len_sq) && len_sq > 1.0e-8f;
}

[[nodiscard]] inline JPH::Vec3 to_jph(const math::Vec3& v) noexcept {
    return JPH::Vec3(v.x, v.y, v.z);
}

[[nodiscard]] inline JPH::Quat to_jph(const math::Quat& q) noexcept {
    const math::Quat n = q.normalized();
    return JPH::Quat(n.x, n.y, n.z, n.w);
}

[[nodiscard]] inline math::Vec3 from_jph(JPH::Vec3Arg v) noexcept {
    return {v.GetX(), v.GetY(), v.GetZ()};
}

[[nodiscard]] inline math::Quat from_jph(JPH::QuatArg q) noexcept {
    return {q.GetX(), q.GetY(), q.GetZ(), q.GetW()};
}

} // namespace detail

struct ShapeRecord {
    JPH::RefConst<JPH::Shape> shape;
    ShapeType type = ShapeType::Box;
};

struct BodyRecord {
    JPH::BodyID jolt_id;
    ShapeHandle shape{};
    JPH::ObjectLayer object_layer = 0U;
    MotionType motion_type = MotionType::Static;
    MotionQuality motion_quality = MotionQuality::Discrete;
    math::Transform prev_transform = math::Transform::identity();
    math::Transform curr_transform = math::Transform::identity();
    uint64_t user_data = 0U;
    bool added_to_world = false;
    bool start_active = true;
    bool is_sensor = false;
};

enum class ConstraintKind : uint8_t {
    Hinge = 0,
    Slider = 1,
    Fixed = 2,
    Point = 3,
    Cone = 4,
};

struct ConstraintRecord {
    JPH::Ref<JPH::Constraint> constraint;
    ConstraintKind kind = ConstraintKind::Fixed;
    BodyHandle body_a{};
    BodyHandle body_b{};
};

struct PhysicsWorld::Impl {
    mutable std::shared_mutex rw_mutex;
    std::optional<detail::JoltGlobalGuard> global_guard;
    PhysicsWorldDesc desc{};
    std::unique_ptr<detail::AstralJoltTempAllocator> temp_alloc;
    std::unique_ptr<detail::AstralJoltJobSystem> job_system;
    std::unique_ptr<detail::LayerFilterTables> layer_tables;
    std::unique_ptr<detail::AstralContactListener> contact_listener;
    std::unique_ptr<JPH::PhysicsSystem> physics_system;
    JPH::Ref<JPH::GroupFilter> group_filter;

    core::HandlePool<ShapeRecord, ShapeTag> shapes;
    core::HandlePool<BodyRecord, BodyTag> bodies;
    core::HandlePool<ConstraintRecord, ConstraintTag> constraints;
    std::vector<BodyHandle> pending_add_handles;
    std::vector<BodyHandle> fti_active_handles;
    std::vector<BodyHandle> newly_sleeping_handles;
    std::unordered_map<uint64_t, uint64_t> handle_to_user_data;
    std::unordered_map<uint64_t, uint64_t> retired_user_data;
    bool initialized = false;

    void flush_pending_bodies_locked();
    void ensure_flushed_for_query() const;
    [[nodiscard]] JPH::Body* lock_body_for_constraint_locked(BodyHandle h) const;
    void wake_constraint_bodies_locked(const ConstraintRecord& rec);
    [[nodiscard]] std::vector<BodyHandle> snapshot_fti_pre_step_locked();
    void refresh_fti_post_step_locked(const std::vector<BodyHandle>& pre_step_active);
    void sweep_ccd_sensors_locked();
    [[nodiscard]] JPH::BodyID resolve_ignore_id_locked(BodyHandle ignore) const noexcept;
    struct RayBatchState;
    [[nodiscard]] RayHit run_single_raycast_locked(const Ray& ray, const QueryFilter& filter) const;
    [[nodiscard]] SweepHit run_shape_sweep_locked(const JPH::Shape& shape, const math::Vec3& origin,
                                                  const math::Quat& rot, const math::Vec3& dir_unit,
                                                  float max_dist, const QueryFilter& filter) const;
};

} // namespace astral::physics
