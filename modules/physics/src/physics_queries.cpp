#include "physics_world_impl.hpp"

#include <Jolt/Physics/Body/BodyLock.h>
#include <Jolt/Physics/Collision/CastResult.h>
#include <Jolt/Physics/Collision/CollideShape.h>
#include <Jolt/Physics/Collision/CollisionCollectorImpl.h>
#include <Jolt/Physics/Collision/RayCast.h>
#include <Jolt/Physics/Collision/Shape/BoxShape.h>
#include <Jolt/Physics/Collision/Shape/SphereShape.h>
#include <Jolt/Physics/Collision/ShapeCast.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>

namespace astral::physics {

namespace {

class QueryObjectLayerFilter final : public JPH::ObjectLayerFilter {
public:
    QueryObjectLayerFilter(const detail::LayerFilterTables& tables, uint32_t mask,
                           bool include_sensors) noexcept
        : tables_(tables), mask_(mask), include_sensors_(include_sensors) {}

    bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
        return tables_.matches_query_mask(inLayer, mask_, include_sensors_);
    }

private:
    const detail::LayerFilterTables& tables_;
    uint32_t mask_ = kAllCollisionLayersMask;
    bool include_sensors_ = false;
};

class QueryBodyFilter final : public JPH::BodyFilter {
public:
    QueryBodyFilter(JPH::BodyID ignore_id, bool include_sensors) noexcept
        : ignore_id_(ignore_id), include_sensors_(include_sensors) {}

    bool ShouldCollide(const JPH::BodyID& inBodyID) const override {
        return inBodyID != ignore_id_;
    }
    bool ShouldCollideLocked(const JPH::Body& inBody) const override {
        return include_sensors_ || !inBody.IsSensor();
    }

private:
    JPH::BodyID ignore_id_;
    bool include_sensors_ = false;
};

class SensorSweepBroadPhaseFilter final : public JPH::BroadPhaseLayerFilter {
public:
    bool ShouldCollide(JPH::BroadPhaseLayer inLayer) const override {
        return static_cast<BroadPhaseLayer>(inLayer.GetValue()) ==
               BroadPhaseLayer::SensorDetectable;
    }
};

class SensorSweepObjectFilter final : public JPH::ObjectLayerFilter {
public:
    SensorSweepObjectFilter(const detail::LayerFilterTables& tables,
                            JPH::ObjectLayer mover_layer) noexcept
        : tables_(tables), mover_layer_(mover_layer) {}

    bool ShouldCollide(JPH::ObjectLayer inLayer) const override {
        return tables_.is_detectable_sensor_layer(inLayer) &&
               tables_.ShouldCollide(mover_layer_, inLayer);
    }

private:
    const detail::LayerFilterTables& tables_;
    JPH::ObjectLayer mover_layer_ = 0U;
};

class SensorSweepBodyFilter final : public JPH::BodyFilter {
public:
    SensorSweepBodyFilter(JPH::BodyID self_id, const JPH::CollisionGroup& self_group) noexcept
        : self_id_(self_id), self_group_(self_group) {}

    bool ShouldCollide(const JPH::BodyID& inBodyID) const override { return inBodyID != self_id_; }
    bool ShouldCollideLocked(const JPH::Body& inBody) const override {
        return inBody.IsSensor() && self_group_.CanCollide(inBody.GetCollisionGroup());
    }

private:
    JPH::BodyID self_id_;
    JPH::CollisionGroup self_group_;
};

class SingleBodyFilter final : public JPH::BodyFilter {
public:
    explicit SingleBodyFilter(JPH::BodyID target_id) noexcept : target_id_(target_id) {}
    bool ShouldCollide(const JPH::BodyID& inBodyID) const override {
        return inBodyID == target_id_;
    }

private:
    JPH::BodyID target_id_;
};

} // namespace

JPH::BodyID PhysicsWorld::Impl::resolve_ignore_id_locked(BodyHandle ignore) const noexcept {
    if (const BodyRecord* rec = bodies.get(ignore)) {
        return rec->jolt_id;
    }
    return JPH::BodyID();
}

RayHit PhysicsWorld::Impl::run_single_raycast_locked(const Ray& ray,
                                                     const QueryFilter& filter) const {
    RayHit out{};
    if (!detail::is_finite_vec3(ray.origin) || !detail::is_finite_nonzero_dir(ray.direction) ||
        !std::isfinite(ray.max_distance) || ray.max_distance <= 0.0f) {
        return out;
    }
    const math::Vec3 dir = math::normalize(ray.direction);
    const JPH::RRayCast jray(detail::to_jph(ray.origin), detail::to_jph(dir * ray.max_distance));
    JPH::RayCastResult hit;
    const QueryObjectLayerFilter olf(*layer_tables, filter.layer_mask, filter.include_sensors);
    const QueryBodyFilter bf(resolve_ignore_id_locked(filter.ignore_body), filter.include_sensors);
    if (!physics_system->GetNarrowPhaseQuery().CastRay(jray, hit, JPH::BroadPhaseLayerFilter{}, olf,
                                                       bf)) {
        return out;
    }

    const JPH::BodyLockRead lock(physics_system->GetBodyLockInterface(), hit.mBodyID);
    if (!lock.Succeeded()) {
        return out;
    }
    const JPH::Body& body = lock.GetBody();
    const JPH::RVec3 pt = jray.GetPointOnRay(hit.mFraction);
    const JPH::Vec3 nrm = body.GetWorldSpaceSurfaceNormal(hit.mSubShapeID2, pt);

    out.hit = true;
    out.body = BodyHandle::unpack(body.GetUserData());
    if (auto it = handle_to_user_data.find(out.body.pack()); it != handle_to_user_data.end()) {
        out.user_data = it->second;
    }
    out.point = detail::from_jph(pt);
    out.normal = detail::from_jph(nrm);
    out.distance = hit.mFraction * ray.max_distance;
    return out;
}

SweepHit PhysicsWorld::Impl::run_shape_sweep_locked(const JPH::Shape& shape,
                                                    const math::Vec3& origin, const math::Quat& rot,
                                                    const math::Vec3& dir_unit, float max_dist,
                                                    const QueryFilter& filter) const {
    SweepHit out{};
    const JPH::RMat44 start =
        JPH::RMat44::sRotationTranslation(detail::to_jph(rot), detail::to_jph(origin));
    const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
        &shape, JPH::Vec3::sReplicate(1.0f), start, detail::to_jph(dir_unit * max_dist));

    JPH::ShapeCastSettings settings;
    JPH::ClosestHitCollisionCollector<JPH::CastShapeCollector> collector;
    const QueryObjectLayerFilter olf(*layer_tables, filter.layer_mask, filter.include_sensors);
    const QueryBodyFilter bf(resolve_ignore_id_locked(filter.ignore_body), filter.include_sensors);
    physics_system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(), collector,
                                                    JPH::BroadPhaseLayerFilter{}, olf, bf);
    if (!collector.HadHit()) {
        return out;
    }
    const JPH::ShapeCastResult& res = collector.mHit;
    const JPH::BodyLockRead lock(physics_system->GetBodyLockInterface(), res.mBodyID2);
    if (!lock.Succeeded()) {
        return out;
    }
    const JPH::Body& body = lock.GetBody();
    out.hit = true;
    out.body = BodyHandle::unpack(body.GetUserData());
    if (auto it = handle_to_user_data.find(out.body.pack()); it != handle_to_user_data.end()) {
        out.user_data = it->second;
    }
    out.point = detail::from_jph(res.mContactPointOn2);
    out.normal = detail::from_jph(-res.mPenetrationAxis.Normalized());
    out.fraction = res.mFraction;
    out.distance = res.mFraction * max_dist;
    return out;
}

void PhysicsWorld::Impl::sweep_ccd_sensors_locked() {
    const SensorSweepBroadPhaseFilter bpf;
    for (const BodyHandle bh : fti_active_handles) {
        const BodyRecord* rec = bodies.get(bh);
        if (!rec || rec->is_sensor || rec->motion_type != MotionType::Dynamic ||
            rec->motion_quality != MotionQuality::LinearCast) {
            continue;
        }
        const math::Vec3 delta = rec->curr_transform.position - rec->prev_transform.position;
        if (math::length_sq(delta) <= 1.0e-8f) {
            continue;
        }
        JPH::RefConst<JPH::Shape> shape_ref;
        JPH::CollisionGroup self_group;
        {
            const JPH::BodyLockRead lock(physics_system->GetBodyLockInterface(), rec->jolt_id);
            if (!lock.Succeeded()) {
                continue;
            }
            shape_ref = lock.GetBody().GetShape();
            self_group = lock.GetBody().GetCollisionGroup();
        }
        if (!shape_ref) {
            continue;
        }

        const JPH::RMat44 start =
            JPH::RMat44::sRotationTranslation(detail::to_jph(rec->prev_transform.rotation),
                                              detail::to_jph(rec->prev_transform.position));
        const JPH::RMat44 end_xf =
            JPH::RMat44::sRotationTranslation(detail::to_jph(rec->curr_transform.rotation),
                                              detail::to_jph(rec->curr_transform.position))
                .PreTranslated(shape_ref->GetCenterOfMass());
        const JPH::RShapeCast cast = JPH::RShapeCast::sFromWorldTransform(
            shape_ref.GetPtr(), JPH::Vec3::sReplicate(1.0f), start, detail::to_jph(delta));
        JPH::ShapeCastSettings settings;
        JPH::AllHitCollisionCollector<JPH::CastShapeCollector> collector;
        const SensorSweepObjectFilter olf(*layer_tables, rec->object_layer);
        const SensorSweepBodyFilter bf(rec->jolt_id, self_group);
        physics_system->GetNarrowPhaseQuery().CastShape(cast, settings, JPH::RVec3::sZero(),
                                                        collector, bpf, olf, bf);
        std::vector<uint64_t> emitted;
        for (const auto& hit : collector.mHits) {
            BodyHandle sh{};
            {
                const JPH::BodyLockRead slock(physics_system->GetBodyLockInterface(), hit.mBodyID2);
                if (!slock.Succeeded()) {
                    continue;
                }
                sh = BodyHandle::unpack(slock.GetBody().GetUserData());
            }
            if (std::find(emitted.begin(), emitted.end(), sh.pack()) != emitted.end() ||
                contact_listener->has_pending_or_active_sensor_contact(bh, sh)) {
                continue;
            }
            // Verify the ball is NOT still overlapping the sensor at curr_transform (slock already
            // released so CollideShape never reacquires the sensor's body lock).
            JPH::CollideShapeSettings cset;
            JPH::AnyHitCollisionCollector<JPH::CollideShapeCollector> end_ov;
            const SingleBodyFilter only_sensor(hit.mBodyID2);
            physics_system->GetNarrowPhaseQuery().CollideShape(
                shape_ref.GetPtr(), JPH::Vec3::sReplicate(1.0f), end_xf, cset, JPH::RVec3::sZero(),
                end_ov, bpf, olf, only_sensor);
            if (end_ov.HadHit()) {
                continue;
            }
            emitted.push_back(sh.pack());
            ContactEvent enter{};
            enter.type = ContactEventType::SensorEnter;
            enter.body_a = bh;
            enter.body_b = sh;
            enter.contact_point = detail::from_jph(hit.mContactPointOn2);
            enter.contact_normal = detail::from_jph(-hit.mPenetrationAxis.Normalized());
            contact_listener->append_synthetic_event(enter);

            ContactEvent exit_ev = enter;
            exit_ev.type = ContactEventType::SensorExit;
            contact_listener->append_synthetic_event(exit_ev);
        }
    }
}

RayHit PhysicsWorld::raycast(const Ray& ray, const QueryFilter& filter) const {
    if (!impl_ || !detail::is_finite_vec3(ray.origin) ||
        !detail::is_finite_nonzero_dir(ray.direction) || !std::isfinite(ray.max_distance) ||
        ray.max_distance <= 0.0f) {
        return {};
    }
    impl_->ensure_flushed_for_query();
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return {};
    }
    return impl_->run_single_raycast_locked(ray, filter);
}

struct PhysicsWorld::Impl::RayBatchState {
    std::atomic<uint32_t> refs{1U};
    std::atomic<uint32_t> next_idx{0U};
    std::mutex mutex;
    std::condition_variable cv;
    uint32_t active_workers = 0U;
    bool finished = false;
    const PhysicsWorld::Impl* impl = nullptr;
    const Ray* rays = nullptr;
    RayHit* results = nullptr;
    uint32_t count = 0U;
    QueryFilter filter{};

    void add_ref() noexcept { refs.fetch_add(1U, std::memory_order_relaxed); }
    void release() noexcept {
        if (refs.fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
            delete this;
        }
    }
    void run_chunks(bool is_worker) {
        if (is_worker) {
            std::scoped_lock slock(mutex);
            if (finished) {
                return;
            }
            ++active_workers;
        }
        constexpr uint32_t kChunk = 8U;
        while (true) {
            const uint32_t begin = next_idx.fetch_add(kChunk, std::memory_order_relaxed);
            if (begin >= count) {
                break;
            }
            const uint32_t end = std::min(begin + kChunk, count);
            for (uint32_t i = begin; i < end; ++i) {
                results[i] = impl->run_single_raycast_locked(rays[i], filter);
            }
        }
        if (is_worker) {
            std::scoped_lock slock(mutex);
            --active_workers;
            if (active_workers == 0U) {
                cv.notify_all();
            }
        }
    }
};

std::vector<RayHit> PhysicsWorld::raycast_batch(std::span<const Ray> rays,
                                                const QueryFilter& filter) const {
    std::vector<RayHit> results(rays.size());
    if (!impl_ || rays.empty()) {
        return results;
    }
    impl_->ensure_flushed_for_query();
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return results;
    }
    const uint32_t count = static_cast<uint32_t>(rays.size());
    if (impl_->desc.job_system != nullptr && impl_->desc.job_system->compute_worker_count() > 0U &&
        count >= 16U) {
        auto* state = new PhysicsWorld::Impl::RayBatchState();
        state->impl = impl_.get();
        state->rays = rays.data();
        state->results = results.data();
        state->count = count;
        state->filter = filter;

        struct RayBatchTask {
            PhysicsWorld::Impl::RayBatchState* state = nullptr;
            void operator()() const {
                state->run_chunks(true);
                state->release();
            }
            void on_discard() const noexcept { state->release(); }
        };

        const uint32_t worker_tasks =
            std::min<uint32_t>(impl_->desc.job_system->compute_worker_count(), (count + 7U) / 8U);
        for (uint32_t w = 0U; w < worker_tasks; ++w) {
            state->add_ref();
            impl_->desc.job_system->dispatch(RayBatchTask{state}, nullptr, core::JobPool::Compute);
        }
        // Calling thread steals ONLY ray chunks from this batch (never unrelated engine jobs).
        state->run_chunks(false);
        {
            std::unique_lock wlock(state->mutex);
            state->finished = true;
            state->cv.wait(wlock, [state]() { return state->active_workers == 0U; });
        }
        state->release();
    } else {
        for (uint32_t i = 0U; i < count; ++i) {
            results[i] = impl_->run_single_raycast_locked(rays[i], filter);
        }
    }
    return results;
}

SweepHit PhysicsWorld::sphere_cast(const math::Vec3& origin, float radius,
                                   const math::Vec3& direction, float max_distance,
                                   const QueryFilter& filter) const {
    if (!impl_ || !detail::is_finite_vec3(origin) || !detail::is_finite_nonzero_dir(direction) ||
        !std::isfinite(radius) || radius <= 0.0f || !std::isfinite(max_distance) ||
        max_distance <= 0.0f) {
        return {};
    }
    impl_->ensure_flushed_for_query();
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return {};
    }
    const JPH::SphereShape sphere(radius);
    return impl_->run_shape_sweep_locked(sphere, origin, math::Quat::identity(),
                                         math::normalize(direction), max_distance, filter);
}

SweepHit PhysicsWorld::box_cast(const math::Vec3& origin, const math::Vec3& half_extents,
                                const math::Quat& rotation, const math::Vec3& direction,
                                float max_distance, const QueryFilter& filter) const {
    if (!impl_ || !detail::is_finite_vec3(origin) || !detail::is_finite_vec3(half_extents) ||
        !detail::is_finite_quat(rotation) || !detail::is_finite_nonzero_dir(direction) ||
        half_extents.x <= 0.0f || half_extents.y <= 0.0f || half_extents.z <= 0.0f ||
        !std::isfinite(max_distance) || max_distance <= 0.0f) {
        return {};
    }
    impl_->ensure_flushed_for_query();
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return {};
    }
    const float min_h = std::min({half_extents.x, half_extents.y, half_extents.z});
    const JPH::BoxShape box(detail::to_jph(half_extents), std::min(0.01f, min_h * 0.5f));
    return impl_->run_shape_sweep_locked(box, origin, rotation, math::normalize(direction),
                                         max_distance, filter);
}

std::vector<OverlapHit> PhysicsWorld::overlap_sphere(const math::Vec3& center, float radius,
                                                     const QueryFilter& filter) const {
    std::vector<OverlapHit> out;
    if (!impl_ || !detail::is_finite_vec3(center) || !std::isfinite(radius) || radius <= 0.0f) {
        return out;
    }
    impl_->ensure_flushed_for_query();
    std::shared_lock lock(impl_->rw_mutex);
    if (!impl_->initialized) {
        return out;
    }
    const JPH::SphereShape sphere(radius);
    const JPH::RMat44 xform = JPH::RMat44::sTranslation(detail::to_jph(center));
    JPH::CollideShapeSettings settings;
    JPH::AllHitCollisionCollector<JPH::CollideShapeCollector> collector;
    const QueryObjectLayerFilter olf(*impl_->layer_tables, filter.layer_mask,
                                     filter.include_sensors);
    const QueryBodyFilter bf(impl_->resolve_ignore_id_locked(filter.ignore_body),
                             filter.include_sensors);
    impl_->physics_system->GetNarrowPhaseQuery().CollideShape(
        &sphere, JPH::Vec3::sReplicate(1.0f), xform, settings, JPH::RVec3::sZero(), collector,
        JPH::BroadPhaseLayerFilter{}, olf, bf);

    std::vector<uint64_t> seen;
    seen.reserve(collector.mHits.size());
    for (const auto& h : collector.mHits) {
        const JPH::BodyLockRead rlock(impl_->physics_system->GetBodyLockInterface(), h.mBodyID2);
        if (!rlock.Succeeded()) {
            continue;
        }
        const uint64_t packed = rlock.GetBody().GetUserData();
        if (std::find(seen.begin(), seen.end(), packed) != seen.end()) {
            continue;
        }
        seen.push_back(packed);
        OverlapHit oh{};
        oh.body = BodyHandle::unpack(packed);
        if (auto it = impl_->handle_to_user_data.find(packed);
            it != impl_->handle_to_user_data.end()) {
            oh.user_data = it->second;
        }
        out.push_back(oh);
    }
    return out;
}

} // namespace astral::physics
