#include "physics_world_impl.hpp"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/PhysicsSettings.h>
#include <algorithm>
#include <cmath>

namespace astral::physics {

namespace {

// Bodies sharing the same non-zero collision_group do not collide with each other.
class SameGroupIgnoreFilter final : public JPH::GroupFilter {
public:
    bool CanCollide(const JPH::CollisionGroup& inGroup1,
                    const JPH::CollisionGroup& inGroup2) const override {
        const auto g1 = inGroup1.GetGroupID();
        const auto g2 = inGroup2.GetGroupID();
        if (g1 == JPH::CollisionGroup::cInvalidGroup || g2 == JPH::CollisionGroup::cInvalidGroup) {
            return true;
        }
        return g1 != g2;
    }
};

template <typename T, typename Tag, typename Fn>
void drain_pool(core::HandlePool<T, Tag>& pool, Fn&& fn) {
    std::vector<core::Handle<Tag>> handles;
    pool.for_each([&](core::Handle<Tag> h, T& item) {
        fn(item);
        handles.push_back(h);
    });
    for (const auto h : handles) {
        (void)pool.destroy(h);
    }
}

[[nodiscard]] core::Result<void> validate_world_desc(const PhysicsWorldDesc& desc) {
    constexpr uint32_t kMaxPairCapacity = 1048576U;
    if (desc.max_bodies == 0U || desc.max_bodies > JPH::PhysicsSystem::cMaxBodiesLimit ||
        desc.max_body_pairs == 0U || desc.max_body_pairs > kMaxPairCapacity ||
        desc.max_contact_constraints == 0U || desc.max_contact_constraints > kMaxPairCapacity) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "PhysicsWorldDesc capacity fields out of supported range");
    }
    if (desc.collision_steps == 0U || desc.collision_steps > 8U || desc.velocity_steps == 0U ||
        desc.velocity_steps > 255U || desc.position_steps == 0U || desc.position_steps > 255U) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Solver step counts out of supported range");
    }
    if (!detail::is_finite_vec3(desc.gravity) || !std::isfinite(desc.fixed_dt) ||
        desc.fixed_dt <= 0.0f || !std::isfinite(desc.speculative_contact_distance) ||
        desc.speculative_contact_distance < 0.0f || !std::isfinite(desc.linear_cast_threshold) ||
        desc.linear_cast_threshold < 0.05f || desc.linear_cast_threshold > 1.0f ||
        !std::isfinite(desc.linear_cast_max_penetration) ||
        desc.linear_cast_max_penetration < 0.05f || desc.linear_cast_max_penetration > 1.0f ||
        !std::isfinite(desc.baumgarte) || desc.baumgarte < 0.01f || desc.baumgarte > 1.0f ||
        !std::isfinite(desc.min_velocity_for_restitution) ||
        desc.min_velocity_for_restitution < 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "PhysicsWorldDesc tuning parameters must be finite and in range");
    }
    return core::Result<void>::success();
}

} // namespace

PhysicsWorld::PhysicsWorld() : impl_(std::make_unique<Impl>()) {}

PhysicsWorld::~PhysicsWorld() {
    shutdown();
}

PhysicsWorld::PhysicsWorld(PhysicsWorld&&) noexcept = default;
PhysicsWorld& PhysicsWorld::operator=(PhysicsWorld&&) noexcept = default;

core::Result<std::unique_ptr<PhysicsWorld>> PhysicsWorld::create(const PhysicsWorldDesc& desc) {
    auto world = std::make_unique<PhysicsWorld>();
    if (auto r = world->init(desc); !r) {
        return r.error();
    }
    return world;
}

core::Result<void> PhysicsWorld::init(const PhysicsWorldDesc& desc) {
    if (auto v = validate_world_desc(desc); !v) {
        return v.error();
    }
    if (!impl_) {
        impl_ = std::make_unique<Impl>();
    }
    if (impl_->initialized) {
        shutdown();
    }

    std::unique_lock lock(impl_->rw_mutex);
    impl_->global_guard.emplace();
    impl_->desc = desc;
    impl_->temp_alloc =
        std::make_unique<detail::AstralJoltTempAllocator>(desc.temp_allocator_bytes);
    impl_->job_system = std::make_unique<detail::AstralJoltJobSystem>(
        desc.job_system, JPH::cMaxPhysicsJobs * 2U, JPH::cMaxPhysicsBarriers * 2U);
    impl_->layer_tables = std::make_unique<detail::LayerFilterTables>();
    impl_->contact_listener = std::make_unique<detail::AstralContactListener>();
    impl_->physics_system = std::make_unique<JPH::PhysicsSystem>();

    impl_->physics_system->Init(desc.max_bodies, 0U, desc.max_body_pairs,
                                desc.max_contact_constraints, *impl_->layer_tables,
                                *impl_->layer_tables, *impl_->layer_tables);

    JPH::PhysicsSettings ps = impl_->physics_system->GetPhysicsSettings();
    ps.mNumVelocitySteps = desc.velocity_steps;
    ps.mNumPositionSteps = desc.position_steps;
    ps.mSpeculativeContactDistance = desc.speculative_contact_distance;
    ps.mLinearCastThreshold = desc.linear_cast_threshold;
    ps.mLinearCastMaxPenetration = desc.linear_cast_max_penetration;
    ps.mBaumgarte = desc.baumgarte;
    ps.mMinVelocityForRestitution = desc.min_velocity_for_restitution;
    impl_->physics_system->SetPhysicsSettings(ps);
    impl_->physics_system->SetGravity(detail::to_jph(desc.gravity));
    impl_->physics_system->SetContactListener(impl_->contact_listener.get());

    impl_->group_filter = new SameGroupIgnoreFilter();
    impl_->initialized = true;
    return core::Result<void>::success();
}

void PhysicsWorld::shutdown() noexcept {
    if (!impl_) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return;
    }
    if (impl_->job_system) {
        impl_->job_system->drain_dispatches();
    }
    drain_pool(impl_->constraints, [&](ConstraintRecord& rec) {
        if (rec.constraint && impl_->physics_system) {
            impl_->physics_system->RemoveConstraint(rec.constraint.GetPtr());
        }
    });
    if (impl_->physics_system) {
        JPH::BodyInterface& bi = impl_->physics_system->GetBodyInterface();
        drain_pool(impl_->bodies, [&](BodyRecord& rec) {
            if (rec.added_to_world) {
                bi.RemoveBody(rec.jolt_id);
            }
            bi.DestroyBody(rec.jolt_id);
        });
    } else {
        drain_pool(impl_->bodies, [](BodyRecord&) {});
    }
    drain_pool(impl_->shapes, [](ShapeRecord&) {});
    impl_->pending_add_handles.clear();
    impl_->fti_active_handles.clear();
    impl_->newly_sleeping_handles.clear();
    impl_->handle_to_user_data.clear();
    impl_->retired_user_data.clear();
    impl_->group_filter = nullptr;
    impl_->physics_system.reset();
    if (impl_->contact_listener) {
        impl_->contact_listener->clear();
        impl_->contact_listener.reset();
    }
    impl_->layer_tables.reset();
    impl_->job_system.reset();
    impl_->temp_alloc.reset();
    impl_->global_guard.reset();
    impl_->initialized = false;
}

bool PhysicsWorld::is_initialized() const noexcept {
    if (!impl_) {
        return false;
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized;
}

void PhysicsWorld::set_gravity(const math::Vec3& gravity) {
    if (!impl_ || !detail::is_finite_vec3(gravity)) {
        return;
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (impl_->initialized) {
        impl_->desc.gravity = gravity;
        impl_->physics_system->SetGravity(detail::to_jph(gravity));
    }
}

math::Vec3 PhysicsWorld::gravity() const noexcept {
    if (!impl_) {
        return math::Vec3::zero();
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized ? impl_->desc.gravity : math::Vec3::zero();
}

float PhysicsWorld::fixed_dt() const noexcept {
    if (!impl_) {
        return 1.0f / 120.0f;
    }
    std::shared_lock lock(impl_->rw_mutex);
    return impl_->initialized ? impl_->desc.fixed_dt : (1.0f / 120.0f);
}

std::vector<BodyHandle> PhysicsWorld::Impl::snapshot_fti_pre_step_locked() {
    for (const BodyHandle h : newly_sleeping_handles) {
        if (BodyRecord* rec = bodies.get(h)) {
            rec->prev_transform = rec->curr_transform;
        }
    }
    newly_sleeping_handles.clear();

    std::vector<BodyHandle> pre_step_active = fti_active_handles;
    JPH::BodyIDVector active_ids;
    physics_system->GetActiveBodies(JPH::EBodyType::RigidBody, active_ids);
    const JPH::BodyLockInterfaceNoLock& lock_if = physics_system->GetBodyLockInterfaceNoLock();
    for (const JPH::BodyID id : active_ids) {
        if (const JPH::Body* b = lock_if.TryGetBody(id)) {
            pre_step_active.push_back(BodyHandle::unpack(b->GetUserData()));
        }
    }
    for (const BodyHandle h : pre_step_active) {
        if (BodyRecord* rec = bodies.get(h)) {
            rec->prev_transform = rec->curr_transform;
        }
    }
    return pre_step_active;
}

void PhysicsWorld::Impl::refresh_fti_post_step_locked(
    const std::vector<BodyHandle>& pre_step_active) {
    JPH::BodyInterface& bi = physics_system->GetBodyInterface();
    auto refresh_curr = [&](BodyHandle h) {
        if (BodyRecord* rec = bodies.get(h)) {
            JPH::RVec3 pos;
            JPH::Quat rot;
            bi.GetPositionAndRotation(rec->jolt_id, pos, rot);
            rec->curr_transform = {detail::from_jph(pos), detail::from_jph(rot), math::Vec3::one()};
        }
    };
    JPH::BodyIDVector active_ids;
    physics_system->GetActiveBodies(JPH::EBodyType::RigidBody, active_ids);
    const JPH::BodyLockInterfaceNoLock& lock_if = physics_system->GetBodyLockInterfaceNoLock();
    fti_active_handles.clear();
    fti_active_handles.reserve(active_ids.size());
    for (const JPH::BodyID id : active_ids) {
        if (const JPH::Body* b = lock_if.TryGetBody(id)) {
            const BodyHandle h = BodyHandle::unpack(b->GetUserData());
            refresh_curr(h);
            fti_active_handles.push_back(h);
        }
    }
    for (const BodyHandle h : pre_step_active) {
        if (std::find(fti_active_handles.begin(), fti_active_handles.end(), h) ==
            fti_active_handles.end()) {
            refresh_curr(h);
            newly_sleeping_handles.push_back(h);
        }
    }
}

core::Result<void> PhysicsWorld::step(float dt) {
    if (!std::isfinite(dt) || dt <= 0.0f) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "step dt must be finite and > 0");
    }
    if (!impl_) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    std::unique_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return core::Error::make(core::ErrorCode::NotFound, "PhysicsWorld is not initialized");
    }
    impl_->flush_pending_bodies_locked();

    const std::vector<BodyHandle> pre_step_active = impl_->snapshot_fti_pre_step_locked();
    const int csteps = static_cast<int>(impl_->desc.collision_steps);
    const JPH::EPhysicsUpdateError err =
        impl_->physics_system->Update(dt, csteps, impl_->temp_alloc.get(), impl_->job_system.get());
    impl_->job_system->drain_dispatches();

    impl_->refresh_fti_post_step_locked(pre_step_active);
    impl_->sweep_ccd_sensors_locked();
    impl_->contact_listener->finish_step_and_swap(impl_->handle_to_user_data,
                                                  impl_->retired_user_data);
    impl_->retired_user_data.clear();

    if (err != JPH::EPhysicsUpdateError::None) {
        return core::Error::make(core::ErrorCode::OutOfMemory,
                                 "Jolt PhysicsSystem::Update reported capacity/manifold overflow");
    }
    return core::Result<void>::success();
}

std::span<const ContactEvent> PhysicsWorld::contact_events() const noexcept {
    if (!impl_ || !impl_->initialized || !impl_->contact_listener) {
        return {};
    }
    return impl_->contact_listener->events();
}

} // namespace astral::physics
