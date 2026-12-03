#include "physics_world_impl.hpp"

#include <Jolt/Physics/Body/BodyCreationSettings.h>
#include <Jolt/Physics/Body/BodyLock.h>
#include <algorithm>
#include <cmath>

namespace astral::physics {

namespace {

[[nodiscard]] JPH::EMotionType to_jph_motion(MotionType m) noexcept {
    switch (m) {
    case MotionType::Static:
        return JPH::EMotionType::Static;
    case MotionType::Kinematic:
        return JPH::EMotionType::Kinematic;
    case MotionType::Dynamic:
        return JPH::EMotionType::Dynamic;
    }
    return JPH::EMotionType::Static;
}

[[nodiscard]] JPH::EMotionQuality to_jph_quality(MotionQuality q) noexcept {
    return q == MotionQuality::LinearCast ? JPH::EMotionQuality::LinearCast
                                          : JPH::EMotionQuality::Discrete;
}

[[nodiscard]] BroadPhaseLayer infer_broad_phase_layer(const BodyDesc& desc) noexcept {
    if (desc.is_sensor) {
        return desc.broad_phase_layer == BroadPhaseLayer::SensorSilent
                   ? BroadPhaseLayer::SensorSilent
                   : BroadPhaseLayer::SensorDetectable;
    }
    if (desc.motion_type != MotionType::Static) {
        return BroadPhaseLayer::Dynamic;
    }
    if (desc.broad_phase_layer == BroadPhaseLayer::StaticLarge) {
        return BroadPhaseLayer::StaticLarge;
    }
    return BroadPhaseLayer::Static;
}

[[nodiscard]] core::Result<void> validate_body_desc(const BodyDesc& desc) {
    if (!detail::is_finite_vec3(desc.position) || !detail::is_finite_quat(desc.rotation) ||
        !detail::is_finite_vec3(desc.linear_velocity) ||
        !detail::is_finite_vec3(desc.angular_velocity)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "BodyDesc transform/velocity must be finite");
    }
    if (!std::isfinite(desc.friction) || desc.friction < 0.0f || !std::isfinite(desc.restitution) ||
        desc.restitution < 0.0f || desc.restitution > 1.0f || !std::isfinite(desc.linear_damping) ||
        desc.linear_damping < 0.0f || !std::isfinite(desc.angular_damping) ||
        desc.angular_damping < 0.0f || !std::isfinite(desc.gravity_factor) ||
        !std::isfinite(desc.mass_override) || desc.mass_override < 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "BodyDesc material/damping/mass parameters out of range");
    }
    if (desc.collision_layer >= kMaxCollisionLayers) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "BodyDesc collision_layer must be in [0, 31]");
    }
    return core::Result<void>::success();
}

} // namespace

void PhysicsWorld::Impl::flush_pending_bodies_locked() {
    if (!initialized || pending_add_handles.empty()) {
        return;
    }
    std::vector<JPH::BodyID> activate_ids;
    std::vector<JPH::BodyID> inactive_ids;
    activate_ids.reserve(pending_add_handles.size());

    for (const BodyHandle h : pending_add_handles) {
        BodyRecord* rec = bodies.get(h);
        if (!rec || rec->added_to_world) {
            continue;
        }
        if (rec->motion_type != MotionType::Static && rec->start_active) {
            activate_ids.push_back(rec->jolt_id);
        } else {
            inactive_ids.push_back(rec->jolt_id);
        }
        rec->added_to_world = true;
    }
    pending_add_handles.clear();

    JPH::BodyInterface& bi = physics_system->GetBodyInterface();
    auto submit_batch = [&](std::vector<JPH::BodyID>& ids, JPH::EActivation act) {
        if (ids.empty()) {
            return;
        }
        const int count = static_cast<int>(ids.size());
        const auto state = bi.AddBodiesPrepare(ids.data(), count);
        bi.AddBodiesFinalize(ids.data(), count, state, act);
    };
    submit_batch(activate_ids, JPH::EActivation::Activate);
    submit_batch(inactive_ids, JPH::EActivation::DontActivate);
    if (activate_ids.size() + inactive_ids.size() >= 16U) {
        physics_system->OptimizeBroadPhase();
    }
}

void PhysicsWorld::Impl::ensure_flushed_for_query() const {
    {
        std::shared_lock rlock(rw_mutex);
        if (!initialized || pending_add_handles.empty()) {
            return;
        }
    }
    std::unique_lock wlock(rw_mutex);
    const_cast<Impl*>(this)->flush_pending_bodies_locked();
}

JPH::Body* PhysicsWorld::Impl::lock_body_for_constraint_locked(BodyHandle h) const {
    if (!h.is_valid()) {
        return &JPH::Body::sFixedToWorld;
    }
    const BodyRecord* rec = bodies.get(h);
    if (!rec) {
        return nullptr;
    }
    return physics_system->GetBodyLockInterfaceNoLock().TryGetBody(rec->jolt_id);
}

core::Result<BodyHandle> PhysicsWorld::create_body(const BodyDesc& desc) {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    if (auto v = validate_body_desc(desc); !v) {
        return v.error();
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const ShapeRecord* shape = impl_->shapes.get(desc.shape);
    if (!shape || !shape->shape) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid ShapeHandle for BodyDesc");
    }
    if (shape->type == ShapeType::Mesh && desc.motion_type != MotionType::Static) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Concave Mesh shapes are supported only on Static bodies");
    }

    const BroadPhaseLayer bp = infer_broad_phase_layer(desc);
    auto layer_res =
        impl_->layer_tables->resolve_layer(bp, desc.collision_layer, desc.collision_mask);
    if (!layer_res) {
        return layer_res.error();
    }

    JPH::BodyCreationSettings bcs(shape->shape, detail::to_jph(desc.position),
                                  detail::to_jph(desc.rotation), to_jph_motion(desc.motion_type),
                                  layer_res.value());
    bcs.mMotionQuality = to_jph_quality(desc.motion_quality);
    bcs.mLinearVelocity = detail::to_jph(desc.linear_velocity);
    bcs.mAngularVelocity = detail::to_jph(desc.angular_velocity);
    bcs.mFriction = desc.friction;
    bcs.mRestitution = desc.restitution;
    bcs.mLinearDamping = desc.linear_damping;
    bcs.mAngularDamping = desc.angular_damping;
    bcs.mGravityFactor = desc.gravity_factor;
    bcs.mIsSensor = desc.is_sensor;
    bcs.mAllowSleeping = desc.allow_sleeping;
    if (desc.motion_type == MotionType::Dynamic && desc.mass_override > 0.0f) {
        bcs.mOverrideMassProperties = JPH::EOverrideMassProperties::CalculateInertia;
        bcs.mMassPropertiesOverride.mMass = desc.mass_override;
    }
    if (desc.collision_group != 0U) {
        bcs.mCollisionGroup = JPH::CollisionGroup(impl_->group_filter, desc.collision_group, 0U);
    }

    JPH::BodyInterface& bi = impl_->physics_system->GetBodyInterface();
    JPH::Body* jbody = bi.CreateBody(bcs);
    if (jbody == nullptr) {
        return core::Error::make(
            core::ErrorCode::OutOfMemory,
            "Jolt body pool exhausted (increase PhysicsWorldDesc::max_bodies)");
    }

    BodyRecord rec{};
    rec.jolt_id = jbody->GetID();
    rec.shape = desc.shape;
    rec.object_layer = layer_res.value();
    rec.motion_type = desc.motion_type;
    rec.motion_quality = desc.motion_quality;
    rec.prev_transform = {desc.position, desc.rotation.normalized(), math::Vec3::one()};
    rec.curr_transform = rec.prev_transform;
    rec.user_data = desc.user_data;
    rec.added_to_world = false;
    rec.start_active = desc.start_active;
    rec.is_sensor = desc.is_sensor;

    const BodyHandle handle = impl_->bodies.emplace(rec);
    jbody->SetUserData(handle.pack());
    impl_->handle_to_user_data[handle.pack()] = desc.user_data;
    impl_->pending_add_handles.push_back(handle);
    return handle;
}

void PhysicsWorld::destroy_body(BodyHandle handle) {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return;
    }
    BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return;
    }
    std::vector<ConstraintHandle> to_remove;
    impl_->constraints.for_each([&](ConstraintHandle ch, const ConstraintRecord& cr) {
        if (cr.body_a == handle || cr.body_b == handle) {
            to_remove.push_back(ch);
        }
    });
    for (const ConstraintHandle ch : to_remove) {
        if (ConstraintRecord* cr = impl_->constraints.get(ch)) {
            if (cr->constraint) {
                impl_->physics_system->RemoveConstraint(cr->constraint.GetPtr());
            }
            (void)impl_->constraints.destroy(ch);
        }
    }

    // Retain last gameplay user_data until the next step publishes Removed/SensorExit events.
    impl_->retired_user_data[handle.pack()] = rec->user_data;
    impl_->handle_to_user_data.erase(handle.pack());

    JPH::BodyInterface& bi = impl_->physics_system->GetBodyInterface();
    if (rec->added_to_world) {
        bi.RemoveBody(rec->jolt_id);
    }
    bi.DestroyBody(rec->jolt_id);
    (void)impl_->bodies.destroy(handle);
}

void PhysicsWorld::flush_pending_bodies() {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    impl_->flush_pending_bodies_locked();
}

bool PhysicsWorld::body_exists(BodyHandle handle) const noexcept {
    if (!impl_) {
        return false;
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized && impl_->bodies.get(handle) != nullptr;
}

uint32_t PhysicsWorld::body_count() const noexcept {
    if (!impl_) {
        return 0U;
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized ? impl_->bodies.size() : 0U;
}

uint32_t PhysicsWorld::active_body_count() const noexcept {
    if (!impl_) {
        return 0U;
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized ? impl_->physics_system->GetNumActiveBodies(JPH::EBodyType::RigidBody)
                              : 0U;
}

core::Result<math::Transform> PhysicsWorld::get_transform(BodyHandle handle) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    JPH::RVec3 pos;
    JPH::Quat rot;
    impl_->physics_system->GetBodyInterface().GetPositionAndRotation(rec->jolt_id, pos, rot);
    return math::Transform{detail::from_jph(pos), detail::from_jph(rot), math::Vec3::one()};
}

core::Result<math::Transform> PhysicsWorld::get_interpolated_transform(BodyHandle handle,
                                                                       float alpha) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    const float t = std::isfinite(alpha) ? std::clamp(alpha, 0.0f, 1.0f) : 1.0f;
    return math::Transform::interpolate(rec->prev_transform, rec->curr_transform, t);
}

core::Result<void> PhysicsWorld::set_transform(BodyHandle handle, const math::Vec3& position,
                                               const math::Quat& rotation, bool activate) {
    if (!detail::is_finite_vec3(position) || !detail::is_finite_quat(rotation)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Transform position and rotation must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    const math::Quat norm_rot = rotation.normalized();
    impl_->physics_system->GetBodyInterface().SetPositionAndRotation(
        rec->jolt_id, detail::to_jph(position), detail::to_jph(norm_rot),
        activate ? JPH::EActivation::Activate : JPH::EActivation::DontActivate);
    rec->prev_transform = {position, norm_rot, math::Vec3::one()};
    rec->curr_transform = rec->prev_transform;
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::move_kinematic(BodyHandle handle, const math::Vec3& target_pos,
                                                const math::Quat& target_rot, float dt) {
    if (!detail::is_finite_vec3(target_pos) || !detail::is_finite_quat(target_rot) ||
        !std::isfinite(dt) || dt <= 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "move_kinematic requires finite target transform and dt > 0");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    if (rec->motion_type != MotionType::Kinematic) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "move_kinematic requires a Kinematic body");
    }
    impl_->flush_pending_bodies_locked();
    impl_->physics_system->GetBodyInterface().MoveKinematic(
        rec->jolt_id, detail::to_jph(target_pos), detail::to_jph(target_rot), dt);
    return core::Result<void>::success();
}

core::Result<math::Vec3> PhysicsWorld::get_linear_velocity(BodyHandle handle) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    return detail::from_jph(
        impl_->physics_system->GetBodyInterface().GetLinearVelocity(rec->jolt_id));
}

core::Result<void> PhysicsWorld::set_linear_velocity(BodyHandle handle,
                                                     const math::Vec3& velocity) {
    if (!detail::is_finite_vec3(velocity)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Velocity must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().SetLinearVelocity(rec->jolt_id,
                                                                detail::to_jph(velocity));
    return core::Result<void>::success();
}

core::Result<math::Vec3> PhysicsWorld::get_angular_velocity(BodyHandle handle) const {
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    return detail::from_jph(
        impl_->physics_system->GetBodyInterface().GetAngularVelocity(rec->jolt_id));
}

core::Result<void> PhysicsWorld::set_angular_velocity(BodyHandle handle,
                                                      const math::Vec3& velocity) {
    if (!detail::is_finite_vec3(velocity)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Velocity must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().SetAngularVelocity(rec->jolt_id,
                                                                 detail::to_jph(velocity));
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::add_force(BodyHandle handle, const math::Vec3& force) {
    if (!detail::is_finite_vec3(force)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Force must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().AddForce(rec->jolt_id, detail::to_jph(force));
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::add_impulse(BodyHandle handle, const math::Vec3& impulse) {
    if (!detail::is_finite_vec3(impulse)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Impulse must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().AddImpulse(rec->jolt_id, detail::to_jph(impulse));
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::add_impulse_at_point(BodyHandle handle, const math::Vec3& impulse,
                                                      const math::Vec3& world_point) {
    if (!detail::is_finite_vec3(impulse) || !detail::is_finite_vec3(world_point)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Impulse and point must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().AddImpulse(rec->jolt_id, detail::to_jph(impulse),
                                                         detail::to_jph(world_point));
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::add_torque(BodyHandle handle, const math::Vec3& torque) {
    if (!detail::is_finite_vec3(torque)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Torque must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().AddTorque(rec->jolt_id, detail::to_jph(torque));
    return core::Result<void>::success();
}

core::Result<void> PhysicsWorld::add_angular_impulse(BodyHandle handle,
                                                     const math::Vec3& angular_impulse) {
    if (!detail::is_finite_vec3(angular_impulse)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Angular impulse must be finite");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();
    const BodyRecord* rec = impl_->bodies.get(handle);
    if (!rec) {
        return core::Error::make(core::ErrorCode::NotFound, "Invalid BodyHandle");
    }
    impl_->physics_system->GetBodyInterface().AddAngularImpulse(rec->jolt_id,
                                                                detail::to_jph(angular_impulse));
    return core::Result<void>::success();
}

void PhysicsWorld::activate_body(BodyHandle handle) {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return;
    }
    impl_->flush_pending_bodies_locked();
    if (const BodyRecord* rec = impl_->bodies.get(handle)) {
        impl_->physics_system->GetBodyInterface().ActivateBody(rec->jolt_id);
    }
}

void PhysicsWorld::deactivate_body(BodyHandle handle) {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return;
    }
    impl_->flush_pending_bodies_locked();
    if (const BodyRecord* rec = impl_->bodies.get(handle)) {
        impl_->physics_system->GetBodyInterface().DeactivateBody(rec->jolt_id);
    }
}

bool PhysicsWorld::is_body_active(BodyHandle handle) const noexcept {
    if (!impl_) {
        return false;
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return false;
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    return rec && impl_->physics_system->GetBodyInterface().IsActive(rec->jolt_id);
}

void PhysicsWorld::set_user_data(BodyHandle handle, uint64_t user_data) {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return;
    }
    if (BodyRecord* rec = impl_->bodies.get(handle)) {
        rec->user_data = user_data;
        impl_->handle_to_user_data[handle.pack()] = user_data;
    }
}

uint64_t PhysicsWorld::get_user_data(BodyHandle handle) const noexcept {
    if (!impl_) {
        return 0U;
    }
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return 0U;
    }
    const BodyRecord* rec = impl_->bodies.get(handle);
    return rec ? rec->user_data : 0U;
}

} // namespace astral::physics
