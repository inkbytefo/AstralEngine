#pragma once

#include "astral/core/handle.hpp"
#include "astral/core/math.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace astral::core {
class JobSystem;
} // namespace astral::core

namespace astral::physics {

struct ShapeTag {};
struct BodyTag {};
struct ConstraintTag {};

using ShapeHandle = core::Handle<ShapeTag>;
using BodyHandle = core::Handle<BodyTag>;
using ConstraintHandle = core::Handle<ConstraintTag>;

inline constexpr uint32_t kMaxCollisionLayers = 32U;
inline constexpr uint32_t kAllCollisionLayersMask = 0xFFFFFFFFU;

enum class BroadPhaseLayer : uint8_t {
    Static = 0,
    StaticLarge = 1,
    Dynamic = 2,
    SensorDetectable = 3,
    SensorSilent = 4,
};

enum class MotionType : uint8_t {
    Static = 0,
    Kinematic = 1,
    Dynamic = 2,
};

enum class MotionQuality : uint8_t {
    Discrete = 0,
    LinearCast = 1, // Continuous Collision Detection (CCD) for fast small bodies.
};

enum class ShapeType : uint8_t {
    Box = 0,
    Sphere = 1,
    Capsule = 2,
    Cylinder = 3,
    ConvexHull = 4,
    Mesh = 5,
};

struct ShapeDesc {
    ShapeType type = ShapeType::Box;
    math::Vec3 half_extents{0.5f, 0.5f, 0.5f}; // Box
    float radius = 0.5f;                       // Sphere, Capsule, Cylinder
    float half_height = 0.5f;                  // Capsule, Cylinder
    float convex_radius = 0.01f;               // Box, Cylinder, ConvexHull
    float density = 1000.0f;                   // kg/m^3
    std::vector<math::Vec3> vertices;          // ConvexHull, Mesh
    std::vector<uint32_t> indices;             // Mesh (triangle list, multiple of 3)

    [[nodiscard]] static ShapeDesc box(const math::Vec3& he, float dens = 1000.0f) {
        ShapeDesc d{};
        d.type = ShapeType::Box;
        d.half_extents = he;
        d.density = dens;
        return d;
    }
    [[nodiscard]] static ShapeDesc sphere(float r, float dens = 1000.0f) {
        ShapeDesc d{};
        d.type = ShapeType::Sphere;
        d.radius = r;
        d.density = dens;
        return d;
    }
    [[nodiscard]] static ShapeDesc capsule(float r, float hh, float dens = 1000.0f) {
        ShapeDesc d{};
        d.type = ShapeType::Capsule;
        d.radius = r;
        d.half_height = hh;
        d.density = dens;
        return d;
    }
    [[nodiscard]] static ShapeDesc cylinder(float r, float hh, float dens = 1000.0f) {
        ShapeDesc d{};
        d.type = ShapeType::Cylinder;
        d.radius = r;
        d.half_height = hh;
        d.density = dens;
        return d;
    }
};

struct BodyDesc {
    ShapeHandle shape{};
    MotionType motion_type = MotionType::Static;
    MotionQuality motion_quality = MotionQuality::Discrete;
    BroadPhaseLayer broad_phase_layer = BroadPhaseLayer::Static;
    math::Vec3 position = math::Vec3::zero();
    math::Quat rotation = math::Quat::identity();
    math::Vec3 linear_velocity = math::Vec3::zero();
    math::Vec3 angular_velocity = math::Vec3::zero();
    float friction = 0.35f;
    float restitution = 0.2f;
    float linear_damping = 0.02f;
    float angular_damping = 0.05f;
    float gravity_factor = 1.0f;
    float mass_override = 0.0f; // > 0 overrides shape-computed mass for Dynamic bodies
    uint32_t collision_layer = 0U;
    uint32_t collision_mask = kAllCollisionLayersMask;
    uint32_t collision_group = 0U; // 0 = no group filter; >0 can ignore same sub-group
    bool is_sensor = false;
    bool allow_sleeping = true;
    bool start_active = true;
    uint64_t user_data = 0U;
};

enum class MotorMode : uint8_t {
    Off = 0,
    Velocity = 1,
    Position = 2,
};

struct HingeConstraintDesc {
    BodyHandle body_a{}; // Invalid handle = fixed world anchor
    BodyHandle body_b{};
    math::Vec3 pivot = math::Vec3::zero();
    math::Vec3 hinge_axis = math::Vec3::unit_y();
    math::Vec3 normal_axis = math::Vec3::unit_x();
    float min_angle_rad = -math::kPi;
    float max_angle_rad = math::kPi;
    MotorMode motor_mode = MotorMode::Off;
    float max_torque = 100.0f;
    float target_angular_velocity = 0.0f;
    float target_angle_rad = 0.0f;
    float spring_frequency = 0.0f; // > 0 enables spring-damper for position motor
    float spring_damping = 1.0f;
};

struct SliderConstraintDesc {
    BodyHandle body_a{}; // Invalid handle = fixed world anchor
    BodyHandle body_b{};
    math::Vec3 anchor = math::Vec3::zero();
    math::Vec3 slider_axis = math::Vec3::unit_z();
    math::Vec3 normal_axis = math::Vec3::unit_y();
    float min_limit = -1.0f;
    float max_limit = 1.0f;
    MotorMode motor_mode = MotorMode::Off;
    float max_force = 100.0f;
    float target_velocity = 0.0f;
    float target_position = 0.0f;
    float spring_frequency = 0.0f; // > 0 enables spring-damper for position motor / limits
    float spring_damping = 0.5f;
};

struct FixedConstraintDesc {
    BodyHandle body_a{};
    BodyHandle body_b{};
    math::Vec3 anchor = math::Vec3::zero();
};

struct PointConstraintDesc {
    BodyHandle body_a{};
    BodyHandle body_b{};
    math::Vec3 pivot = math::Vec3::zero();
};

struct ConeConstraintDesc {
    BodyHandle body_a{};
    BodyHandle body_b{};
    math::Vec3 pivot = math::Vec3::zero();
    math::Vec3 twist_axis = math::Vec3::unit_y();
    float half_cone_angle_rad = math::radians(30.0f);
};

enum class ContactEventType : uint8_t {
    Added = 0,
    Persisted = 1,
    Removed = 2,
    SensorEnter = 3,
    SensorExit = 4,
};

struct ContactEvent {
    ContactEventType type = ContactEventType::Added;
    BodyHandle body_a{};
    BodyHandle body_b{};
    uint64_t user_data_a = 0U;
    uint64_t user_data_b = 0U;
    math::Vec3 contact_point = math::Vec3::zero();
    math::Vec3 contact_normal = math::Vec3::unit_y();
    float penetration = 0.0f;
    float impulse_magnitude = 0.0f;
};

struct QueryFilter {
    uint32_t layer_mask = kAllCollisionLayersMask;
    BodyHandle ignore_body{};
    bool include_sensors = false;
};

struct Ray {
    math::Vec3 origin = math::Vec3::zero();
    math::Vec3 direction = {0.0f, 0.0f, -1.0f};
    float max_distance = 100.0f;
};

struct RayHit {
    bool hit = false;
    BodyHandle body{};
    uint64_t user_data = 0U;
    math::Vec3 point = math::Vec3::zero();
    math::Vec3 normal = math::Vec3::unit_y();
    float distance = 0.0f;
};

struct SweepHit {
    bool hit = false;
    BodyHandle body{};
    uint64_t user_data = 0U;
    math::Vec3 point = math::Vec3::zero();
    math::Vec3 normal = math::Vec3::unit_y();
    float distance = 0.0f;
    float fraction = 1.0f;
};

struct OverlapHit {
    BodyHandle body{};
    uint64_t user_data = 0U;
};

struct PhysicsWorldDesc {
    uint32_t max_bodies = 4096U;
    uint32_t max_body_pairs = 8192U;
    uint32_t max_contact_constraints = 4096U;
    uint32_t temp_allocator_bytes = 16U * 1024U * 1024U;
    math::Vec3 gravity{0.0f, -9.81f, 0.0f};
    float fixed_dt = 1.0f / 120.0f; // Reference fixed step (ADR-009)
    uint32_t collision_steps = 1U;  // [1, 8]
    uint32_t velocity_steps = 10U;  // [1, 255]
    uint32_t position_steps = 2U;   // [1, 255]
    float speculative_contact_distance = 0.02f;
    float linear_cast_threshold = 0.75f;
    float linear_cast_max_penetration = 0.25f;
    float baumgarte = 0.2f;
    float min_velocity_for_restitution = 0.2f;
    core::JobSystem* job_system = nullptr; // Non-owning optional Compute job pool
};

} // namespace astral::physics
