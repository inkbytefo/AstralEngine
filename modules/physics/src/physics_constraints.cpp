#include "physics_world_impl.hpp"

#include <Jolt/Physics/Constraints/ConeConstraint.h>
#include <Jolt/Physics/Constraints/FixedConstraint.h>
#include <Jolt/Physics/Constraints/HingeConstraint.h>
#include <Jolt/Physics/Constraints/PointConstraint.h>
#include <Jolt/Physics/Constraints/SliderConstraint.h>
#include <algorithm>
#include <cmath>

namespace astral::physics {

namespace {

constexpr float kDefaultPositionSpringHz = 10.0f;

[[nodiscard]] JPH::EMotorState to_jph_motor(MotorMode m) noexcept {
    switch (m) {
    case MotorMode::Off:
        return JPH::EMotorState::Off;
    case MotorMode::Velocity:
        return JPH::EMotorState::Velocity;
    case MotorMode::Position:
        return JPH::EMotorState::Position;
    }
    return JPH::EMotorState::Off;
}

[[nodiscard]] math::Vec3 safe_orthogonal(const math::Vec3& axis,
                                         const math::Vec3& preferred) noexcept {
    const math::Vec3 a = math::normalize(axis);
    if (detail::is_finite_vec3(preferred)) {
        const math::Vec3 proj = preferred - a * math::dot(preferred, a);
        if (math::length_sq(proj) > 1.0e-6f) {
            return math::normalize(proj);
        }
    }
    const math::Vec3 fallback = std::abs(a.y) < 0.9f ? math::Vec3::unit_y() : math::Vec3::unit_x();
    return math::normalize(math::cross(a, fallback));
}

[[nodiscard]] core::Result<void> validate_endpoints(BodyHandle a, BodyHandle b, const char* kind) {
    if (!a.is_valid() && !b.is_valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 std::string(kind) + " requires at least one valid body");
    }
    if (a.is_valid() && a == b) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 std::string(kind) + " bodies must be distinct");
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> validate_limit_interval(float lo, float hi, bool hinge_bounds,
                                                         const char* kind) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || lo > 0.0f || hi < 0.0f || lo >= hi) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 std::string(kind) +
                                     " limits must be finite with min <= 0 <= max and min < max");
    }
    if (hinge_bounds && (lo < -math::kPi || hi > math::kPi)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Hinge limits must lie within [-pi, pi]");
    }
    return core::Result<void>::success();
}

[[nodiscard]] core::Result<void> validate_motor_params(float max_effort, float target_a,
                                                       float target_b, float freq, float damp) {
    if (!std::isfinite(max_effort) || max_effort < 0.0f || !std::isfinite(target_a) ||
        !std::isfinite(target_b) || !std::isfinite(freq) || freq < 0.0f || !std::isfinite(damp) ||
        damp < 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Constraint motor parameters must be finite and non-negative");
    }
    return core::Result<void>::success();
}

void ensure_position_spring(JPH::MotorSettings& ms) noexcept {
    if (ms.mSpringSettings.mFrequency <= 0.0f) {
        ms.mSpringSettings.mMode = JPH::ESpringMode::FrequencyAndDamping;
        ms.mSpringSettings.mFrequency = kDefaultPositionSpringHz;
        ms.mSpringSettings.mDamping = 1.0f;
    }
}

} // namespace

void PhysicsWorld::Impl::wake_constraint_bodies_locked(const ConstraintRecord& rec) {
    JPH::BodyInterface& bi = physics_system->GetBodyInterface();
    if (const BodyRecord* a = bodies.get(rec.body_a)) {
        bi.ActivateBody(a->jolt_id);
    }
    if (const BodyRecord* b = bodies.get(rec.body_b)) {
        bi.ActivateBody(b->jolt_id);
    }
}

core::Result<ConstraintHandle> PhysicsWorld::create_hinge(const HingeConstraintDesc& desc) {
    if (auto r = validate_endpoints(desc.body_a, desc.body_b, "Hinge"); !r) {
        return r.error();
    }
    if (!detail::is_finite_vec3(desc.pivot) || !detail::is_finite_nonzero_dir(desc.hinge_axis)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Hinge pivot and non-zero axis must be finite");
    }
    if (auto r = validate_limit_interval(desc.min_angle_rad, desc.max_angle_rad, true, "Hinge");
        !r) {
        return r.error();
    }
    if (auto r = validate_motor_params(desc.max_torque, desc.target_angular_velocity,
                                       desc.target_angle_rad, desc.spring_frequency,
                                       desc.spring_damping);
        !r) {
        return r.error();
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    JPH::Body* b1 = impl_->lock_body_for_constraint_locked(desc.body_a);
    JPH::Body* b2 = impl_->lock_body_for_constraint_locked(desc.body_b);
    if (!b1 || !b2) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle in Hinge");
    }

    const math::Vec3 axis = math::normalize(desc.hinge_axis);
    const math::Vec3 normal = safe_orthogonal(axis, desc.normal_axis);
    JPH::HingeConstraintSettings s;
    s.mSpace = JPH::EConstraintSpace::WorldSpace;
    s.mPoint1 = s.mPoint2 = detail::to_jph(desc.pivot);
    s.mHingeAxis1 = s.mHingeAxis2 = detail::to_jph(axis);
    s.mNormalAxis1 = s.mNormalAxis2 = detail::to_jph(normal);
    s.mLimitsMin = desc.min_angle_rad;
    s.mLimitsMax = desc.max_angle_rad;
    s.mMotorSettings = JPH::MotorSettings(desc.spring_frequency, desc.spring_damping);
    s.mMotorSettings.SetTorqueLimit(desc.max_torque);
    if (desc.motor_mode == MotorMode::Position) {
        ensure_position_spring(s.mMotorSettings);
    }

    auto* hinge = static_cast<JPH::HingeConstraint*>(s.Create(*b1, *b2));
    hinge->SetMotorState(to_jph_motor(desc.motor_mode));
    if (desc.motor_mode == MotorMode::Velocity) {
        hinge->SetTargetAngularVelocity(desc.target_angular_velocity);
    } else if (desc.motor_mode == MotorMode::Position) {
        hinge->SetTargetAngle(desc.target_angle_rad);
    }
    impl_->physics_system->AddConstraint(hinge);
    return impl_->constraints.emplace(
        ConstraintRecord{hinge, ConstraintKind::Hinge, desc.body_a, desc.body_b});
}

core::Result<ConstraintHandle> PhysicsWorld::create_slider(const SliderConstraintDesc& desc) {
    if (auto r = validate_endpoints(desc.body_a, desc.body_b, "Slider"); !r) {
        return r.error();
    }
    if (!detail::is_finite_vec3(desc.anchor) || !detail::is_finite_nonzero_dir(desc.slider_axis)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Slider anchor and non-zero axis must be finite");
    }
    if (auto r = validate_limit_interval(desc.min_limit, desc.max_limit, false, "Slider"); !r) {
        return r.error();
    }
    if (auto r = validate_motor_params(desc.max_force, desc.target_velocity, desc.target_position,
                                       desc.spring_frequency, desc.spring_damping);
        !r) {
        return r.error();
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    JPH::Body* b1 = impl_->lock_body_for_constraint_locked(desc.body_a);
    JPH::Body* b2 = impl_->lock_body_for_constraint_locked(desc.body_b);
    if (!b1 || !b2) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle in Slider");
    }

    const math::Vec3 axis = math::normalize(desc.slider_axis);
    const math::Vec3 normal = safe_orthogonal(axis, desc.normal_axis);
    JPH::SliderConstraintSettings s;
    s.mSpace = JPH::EConstraintSpace::WorldSpace;
    s.mPoint1 = s.mPoint2 = detail::to_jph(desc.anchor);
    s.mSliderAxis1 = s.mSliderAxis2 = detail::to_jph(axis);
    s.mNormalAxis1 = s.mNormalAxis2 = detail::to_jph(normal);
    s.mLimitsMin = desc.min_limit;
    s.mLimitsMax = desc.max_limit;
    if (desc.spring_frequency > 0.0f) {
        s.mLimitsSpringSettings = JPH::SpringSettings(JPH::ESpringMode::FrequencyAndDamping,
                                                      desc.spring_frequency, desc.spring_damping);
    }
    s.mMotorSettings = JPH::MotorSettings(desc.spring_frequency, desc.spring_damping);
    s.mMotorSettings.SetForceLimit(desc.max_force);
    if (desc.motor_mode == MotorMode::Position) {
        ensure_position_spring(s.mMotorSettings);
    }

    auto* slider = static_cast<JPH::SliderConstraint*>(s.Create(*b1, *b2));
    slider->SetMotorState(to_jph_motor(desc.motor_mode));
    if (desc.motor_mode == MotorMode::Velocity) {
        slider->SetTargetVelocity(desc.target_velocity);
    } else if (desc.motor_mode == MotorMode::Position) {
        slider->SetTargetPosition(desc.target_position);
    }
    impl_->physics_system->AddConstraint(slider);
    return impl_->constraints.emplace(
        ConstraintRecord{slider, ConstraintKind::Slider, desc.body_a, desc.body_b});
}

core::Result<ConstraintHandle> PhysicsWorld::create_fixed(const FixedConstraintDesc& desc) {
    if (auto r = validate_endpoints(desc.body_a, desc.body_b, "Fixed"); !r) {
        return r.error();
    }
    if (!detail::is_finite_vec3(desc.anchor)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Fixed anchor must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    JPH::Body* b1 = impl_->lock_body_for_constraint_locked(desc.body_a);
    JPH::Body* b2 = impl_->lock_body_for_constraint_locked(desc.body_b);
    if (!b1 || !b2) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle in Fixed");
    }
    JPH::FixedConstraintSettings s;
    s.mSpace = JPH::EConstraintSpace::WorldSpace;
    s.mPoint1 = s.mPoint2 = detail::to_jph(desc.anchor);
    s.mAutoDetectPoint = false;
    JPH::Constraint* c = s.Create(*b1, *b2);
    impl_->physics_system->AddConstraint(c);
    return impl_->constraints.emplace(
        ConstraintRecord{c, ConstraintKind::Fixed, desc.body_a, desc.body_b});
}

core::Result<ConstraintHandle> PhysicsWorld::create_point(const PointConstraintDesc& desc) {
    if (auto r = validate_endpoints(desc.body_a, desc.body_b, "Point"); !r) {
        return r.error();
    }
    if (!detail::is_finite_vec3(desc.pivot)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Point pivot must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    JPH::Body* b1 = impl_->lock_body_for_constraint_locked(desc.body_a);
    JPH::Body* b2 = impl_->lock_body_for_constraint_locked(desc.body_b);
    if (!b1 || !b2) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle in Point");
    }
    JPH::PointConstraintSettings s;
    s.mSpace = JPH::EConstraintSpace::WorldSpace;
    s.mPoint1 = s.mPoint2 = detail::to_jph(desc.pivot);
    JPH::Constraint* c = s.Create(*b1, *b2);
    impl_->physics_system->AddConstraint(c);
    return impl_->constraints.emplace(
        ConstraintRecord{c, ConstraintKind::Point, desc.body_a, desc.body_b});
}

core::Result<ConstraintHandle> PhysicsWorld::create_cone(const ConeConstraintDesc& desc) {
    if (auto r = validate_endpoints(desc.body_a, desc.body_b, "Cone"); !r) {
        return r.error();
    }
    if (!detail::is_finite_vec3(desc.pivot) || !detail::is_finite_nonzero_dir(desc.twist_axis) ||
        !std::isfinite(desc.half_cone_angle_rad) || desc.half_cone_angle_rad < 0.0f ||
        desc.half_cone_angle_rad > math::kPi) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Cone pivot, axis, and half_cone_angle must be valid");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    JPH::Body* b1 = impl_->lock_body_for_constraint_locked(desc.body_a);
    JPH::Body* b2 = impl_->lock_body_for_constraint_locked(desc.body_b);
    if (!b1 || !b2) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle in Cone");
    }
    JPH::ConeConstraintSettings s;
    s.mSpace = JPH::EConstraintSpace::WorldSpace;
    s.mPoint1 = s.mPoint2 = detail::to_jph(desc.pivot);
    s.mTwistAxis1 = s.mTwistAxis2 = detail::to_jph(math::normalize(desc.twist_axis));
    s.mHalfConeAngle = desc.half_cone_angle_rad;
    JPH::Constraint* c = s.Create(*b1, *b2);
    impl_->physics_system->AddConstraint(c);
    return impl_->constraints.emplace(
        ConstraintRecord{c, ConstraintKind::Cone, desc.body_a, desc.body_b});
}

void PhysicsWorld::destroy_constraint(ConstraintHandle handle) {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return;
    }
    if (ConstraintRecord* rec = impl_->constraints.get(handle)) {
        if (rec->constraint) {
            impl_->physics_system->RemoveConstraint(rec->constraint.GetPtr());
        }
        (void)impl_->constraints.destroy(handle);
    }
}

core::Result<void> PhysicsWorld::set_hinge_motor_mode(ConstraintHandle handle, MotorMode mode) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Hinge) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Hinge ConstraintHandle");
    }
    auto* hinge = static_cast<JPH::HingeConstraint*>(rec->constraint.GetPtr());
    if (mode == MotorMode::Position) {
        ensure_position_spring(hinge->GetMotorSettings());
    }
    hinge->SetMotorState(to_jph_motor(mode));
    impl_->wake_constraint_bodies_locked(*rec);
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::set_hinge_motor_target_velocity(ConstraintHandle handle,
                                                                 float rad_per_sec) {
    if (!std::isfinite(rad_per_sec)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Motor velocity must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Hinge) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Hinge ConstraintHandle");
    }
    auto* hinge = static_cast<JPH::HingeConstraint*>(rec->constraint.GetPtr());
    hinge->SetMotorState(JPH::EMotorState::Velocity);
    hinge->SetTargetAngularVelocity(rad_per_sec);
    impl_->wake_constraint_bodies_locked(*rec);
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::set_hinge_motor_target_angle(ConstraintHandle handle,
                                                              float angle_rad) {
    if (!std::isfinite(angle_rad)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Target angle must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Hinge) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Hinge ConstraintHandle");
    }
    auto* hinge = static_cast<JPH::HingeConstraint*>(rec->constraint.GetPtr());
    ensure_position_spring(hinge->GetMotorSettings());
    hinge->SetMotorState(JPH::EMotorState::Position);
    hinge->SetTargetAngle(angle_rad);
    impl_->wake_constraint_bodies_locked(*rec);
    return core::Result<void>::success();
}

core::Result<float> PhysicsWorld::get_hinge_angle(ConstraintHandle handle) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Hinge) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Hinge ConstraintHandle");
    }
    return static_cast<const JPH::HingeConstraint*>(rec->constraint.GetPtr())->GetCurrentAngle();
}

core::Result<void> PhysicsWorld::set_slider_motor_mode(ConstraintHandle handle, MotorMode mode) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Slider) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Slider ConstraintHandle");
    }
    auto* slider = static_cast<JPH::SliderConstraint*>(rec->constraint.GetPtr());
    if (mode == MotorMode::Position) {
        ensure_position_spring(slider->GetMotorSettings());
    }
    slider->SetMotorState(to_jph_motor(mode));
    impl_->wake_constraint_bodies_locked(*rec);
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::set_slider_motor_target_velocity(ConstraintHandle handle,
                                                                  float velocity) {
    if (!std::isfinite(velocity)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Motor velocity must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Slider) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Slider ConstraintHandle");
    }
    auto* slider = static_cast<JPH::SliderConstraint*>(rec->constraint.GetPtr());
    slider->SetMotorState(JPH::EMotorState::Velocity);
    slider->SetTargetVelocity(velocity);
    impl_->wake_constraint_bodies_locked(*rec);
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::set_slider_motor_target_position(ConstraintHandle handle,
                                                                  float position) {
    if (!std::isfinite(position)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Target position must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Slider) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Slider ConstraintHandle");
    }
    auto* slider = static_cast<JPH::SliderConstraint*>(rec->constraint.GetPtr());
    ensure_position_spring(slider->GetMotorSettings());
    slider->SetMotorState(JPH::EMotorState::Position);
    slider->SetTargetPosition(position);
    impl_->wake_constraint_bodies_locked(*rec);
    return core::Result<void>::success();
}

core::Result<float> PhysicsWorld::get_slider_position(ConstraintHandle handle) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const ConstraintRecord* rec = impl_->constraints.get(handle);
    if (!rec || rec->kind != ConstraintKind::Slider) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid Slider ConstraintHandle");
    }
    return static_cast<const JPH::SliderConstraint*>(rec->constraint.GetPtr())
        ->GetCurrentPosition();
}

} // namespace astral::physics
