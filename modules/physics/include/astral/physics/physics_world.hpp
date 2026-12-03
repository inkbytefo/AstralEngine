#pragma once

#include "astral/core/result.hpp"
#include "astral/physics/types.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <vector>

namespace astral::physics {

// Handle-based Jolt Physics simulation world (Layer 1, zero Jolt headers in public API, ADR-009).
// Explicitly instantiated with zero global singleton; multiple independent worlds are supported.
// Threading contract: concurrent const queries are safe against each other and serialized against
// mutators/step() internally. Callers must externally synchronize access to contact_events() and
// its returned span against step() and shutdown().
class PhysicsWorld {
public:
    PhysicsWorld();
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;
    PhysicsWorld(PhysicsWorld&&) noexcept;
    PhysicsWorld& operator=(PhysicsWorld&&) noexcept;

    [[nodiscard]] static core::Result<std::unique_ptr<PhysicsWorld>>
    create(const PhysicsWorldDesc& desc = {});

    [[nodiscard]] core::Result<void> init(const PhysicsWorldDesc& desc = {});
    void shutdown() noexcept;
    [[nodiscard]] bool is_initialized() const noexcept;

    // Shapes
    [[nodiscard]] core::Result<ShapeHandle> create_shape(const ShapeDesc& desc);
    void destroy_shape(ShapeHandle handle);
    [[nodiscard]] bool shape_exists(ShapeHandle handle) const noexcept;

    // Bodies (batched via AddBodiesPrepare/Finalize before step or via flush_pending_bodies)
    [[nodiscard]] core::Result<BodyHandle> create_body(const BodyDesc& desc);
    void destroy_body(BodyHandle handle);
    void flush_pending_bodies();
    [[nodiscard]] bool body_exists(BodyHandle handle) const noexcept;
    [[nodiscard]] uint32_t body_count() const noexcept;
    [[nodiscard]] uint32_t active_body_count() const noexcept;

    // Transforms & Fixed Timestep Interpolation (FTI)
    [[nodiscard]] core::Result<math::Transform> get_transform(BodyHandle handle) const;
    [[nodiscard]] core::Result<math::Transform> get_interpolated_transform(BodyHandle handle,
                                                                           float alpha) const;
    [[nodiscard]] core::Result<void> set_transform(BodyHandle handle, const math::Vec3& position,
                                                   const math::Quat& rotation,
                                                   bool activate = true);
    [[nodiscard]] core::Result<void> move_kinematic(BodyHandle handle, const math::Vec3& target_pos,
                                                    const math::Quat& target_rot, float dt);

    // Dynamics
    [[nodiscard]] core::Result<math::Vec3> get_linear_velocity(BodyHandle handle) const;
    [[nodiscard]] core::Result<void> set_linear_velocity(BodyHandle handle,
                                                         const math::Vec3& velocity);
    [[nodiscard]] core::Result<math::Vec3> get_angular_velocity(BodyHandle handle) const;
    [[nodiscard]] core::Result<void> set_angular_velocity(BodyHandle handle,
                                                          const math::Vec3& velocity);
    [[nodiscard]] core::Result<void> add_force(BodyHandle handle, const math::Vec3& force);
    [[nodiscard]] core::Result<void> add_impulse(BodyHandle handle, const math::Vec3& impulse);
    [[nodiscard]] core::Result<void> add_impulse_at_point(BodyHandle handle,
                                                          const math::Vec3& impulse,
                                                          const math::Vec3& world_point);
    [[nodiscard]] core::Result<void> add_torque(BodyHandle handle, const math::Vec3& torque);
    [[nodiscard]] core::Result<void> add_angular_impulse(BodyHandle handle,
                                                         const math::Vec3& angular_impulse);
    void activate_body(BodyHandle handle);
    void deactivate_body(BodyHandle handle);
    [[nodiscard]] bool is_body_active(BodyHandle handle) const noexcept;
    void set_user_data(BodyHandle handle, uint64_t user_data);
    [[nodiscard]] uint64_t get_user_data(BodyHandle handle) const noexcept;

    void set_gravity(const math::Vec3& gravity);
    [[nodiscard]] math::Vec3 gravity() const noexcept;
    [[nodiscard]] float fixed_dt() const noexcept;

    // Constraints (flippers, plungers, joints)
    [[nodiscard]] core::Result<ConstraintHandle> create_hinge(const HingeConstraintDesc& desc);
    [[nodiscard]] core::Result<ConstraintHandle> create_slider(const SliderConstraintDesc& desc);
    [[nodiscard]] core::Result<ConstraintHandle> create_fixed(const FixedConstraintDesc& desc);
    [[nodiscard]] core::Result<ConstraintHandle> create_point(const PointConstraintDesc& desc);
    [[nodiscard]] core::Result<ConstraintHandle> create_cone(const ConeConstraintDesc& desc);
    void destroy_constraint(ConstraintHandle handle);

    [[nodiscard]] core::Result<void> set_hinge_motor_mode(ConstraintHandle handle, MotorMode mode);
    [[nodiscard]] core::Result<void> set_hinge_motor_target_velocity(ConstraintHandle handle,
                                                                     float rad_per_sec);
    [[nodiscard]] core::Result<void> set_hinge_motor_target_angle(ConstraintHandle handle,
                                                                  float angle_rad);
    [[nodiscard]] core::Result<float> get_hinge_angle(ConstraintHandle handle) const;

    [[nodiscard]] core::Result<void> set_slider_motor_mode(ConstraintHandle handle, MotorMode mode);
    [[nodiscard]] core::Result<void> set_slider_motor_target_velocity(ConstraintHandle handle,
                                                                      float velocity);
    [[nodiscard]] core::Result<void> set_slider_motor_target_position(ConstraintHandle handle,
                                                                      float position);
    [[nodiscard]] core::Result<float> get_slider_position(ConstraintHandle handle) const;

    // Simulation step & double-buffered ContactEvent stream
    [[nodiscard]] core::Result<void> step(float dt);
    [[nodiscard]] std::span<const ContactEvent> contact_events() const noexcept;

    // Queries
    [[nodiscard]] RayHit raycast(const Ray& ray, const QueryFilter& filter = {}) const;
    [[nodiscard]] std::vector<RayHit> raycast_batch(std::span<const Ray> rays,
                                                    const QueryFilter& filter = {}) const;
    [[nodiscard]] SweepHit sphere_cast(const math::Vec3& origin, float radius,
                                       const math::Vec3& direction, float max_distance,
                                       const QueryFilter& filter = {}) const;
    [[nodiscard]] SweepHit box_cast(const math::Vec3& origin, const math::Vec3& half_extents,
                                    const math::Quat& rotation, const math::Vec3& direction,
                                    float max_distance, const QueryFilter& filter = {}) const;
    [[nodiscard]] std::vector<OverlapHit> overlap_sphere(const math::Vec3& center, float radius,
                                                         const QueryFilter& filter = {}) const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::physics
