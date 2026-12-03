#include "jolt_adapters.hpp"

#include <Jolt/Physics/Body/Body.h>
#include <Jolt/Physics/Collision/EstimateCollisionResponse.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace astral::physics::detail {

namespace {

constexpr size_t kAlign = 16U;

[[nodiscard]] size_t align_up(size_t n) noexcept {
    return (n + kAlign - 1U) & ~(kAlign - 1U);
}

[[nodiscard]] uint64_t make_layer_key(BroadPhaseLayer bp, uint32_t layer, uint32_t mask) noexcept {
    const uint64_t b = static_cast<uint64_t>(static_cast<uint8_t>(bp)) & 0x7ULL;
    const uint64_t l = static_cast<uint64_t>(layer & 0x1FU);
    return (b << 37U) | (l << 32U) | static_cast<uint64_t>(mask);
}

[[nodiscard]] bool is_static_bp(BroadPhaseLayer bp) noexcept {
    return bp == BroadPhaseLayer::Static || bp == BroadPhaseLayer::StaticLarge;
}

[[nodiscard]] uint64_t lookup_user_data(uint64_t packed,
                                        const std::unordered_map<uint64_t, uint64_t>& live,
                                        const std::unordered_map<uint64_t, uint64_t>& retired) {
    if (auto it = live.find(packed); it != live.end()) {
        return it->second;
    }
    if (auto it = retired.find(packed); it != retired.end()) {
        return it->second;
    }
    return 0U;
}

} // namespace

AstralJoltTempAllocator::AstralJoltTempAllocator(uint32_t capacity_bytes)
    : capacity_(align_up(std::max<size_t>(capacity_bytes, 64U * 1024U))) {
    base_ = static_cast<uint8_t*>(fallback_alloc_.allocate(capacity_, kAlign));
}

AstralJoltTempAllocator::~AstralJoltTempAllocator() {
    if (base_ != nullptr) {
        fallback_alloc_.deallocate(base_, capacity_, kAlign);
        base_ = nullptr;
    }
}

void* AstralJoltTempAllocator::Allocate(JPH::uint inSize) {
    if (inSize == 0U) {
        return nullptr;
    }
    const size_t aligned = align_up(static_cast<size_t>(inSize));
    if (base_ != nullptr && top_ + aligned <= capacity_) {
        void* ptr = base_ + top_;
        top_ += aligned;
        return ptr;
    }
    if (!overflow_warned_) {
        overflow_warned_ = true;
        std::fprintf(stderr,
                     "[astral::physics] TempAllocator capacity (%zu bytes) exceeded; falling back "
                     "to heap allocator\n",
                     capacity_);
    }
    return fallback_alloc_.allocate(aligned, kAlign);
}

void AstralJoltTempAllocator::Free(void* inAddress, JPH::uint inSize) {
    if (inAddress == nullptr || inSize == 0U) {
        return;
    }
    const size_t aligned = align_up(static_cast<size_t>(inSize));
    auto* ptr = static_cast<uint8_t*>(inAddress);
    if (base_ != nullptr && ptr >= base_ && ptr < base_ + capacity_) {
        const size_t offset = static_cast<size_t>(ptr - base_);
        JPH_ASSERT(offset + aligned == top_);
        if (offset + aligned == top_) {
            top_ = offset;
        }
        return;
    }
    fallback_alloc_.deallocate(inAddress, aligned, kAlign);
}

AstralJoltJobSystem::AstralJoltJobSystem(core::JobSystem* engine_jobs, uint32_t max_jobs,
                                         uint32_t max_barriers)
    : engine_jobs_(engine_jobs), queue_state_(new QueueState()) {
    const uint32_t max_conc = static_cast<uint32_t>(GetMaxConcurrency());
    queue_state_->max_workers = max_conc > 1U ? (max_conc - 1U) : 0U;
    Init(max_barriers);
    jobs_.Init(max_jobs, max_jobs);
}

AstralJoltJobSystem::~AstralJoltJobSystem() {
    drain_dispatches();
    if (queue_state_ != nullptr) {
        {
            std::scoped_lock lock(queue_state_->mutex);
            queue_state_->alive = false;
        }
        queue_state_->release();
        queue_state_ = nullptr;
    }
}

void AstralJoltJobSystem::run_worker_loop(QueueState* state) {
    while (true) {
        Job* job = nullptr;
        {
            std::scoped_lock lock(state->mutex);
            if (!state->alive || state->ready.empty()) {
                if (state->dispatched_workers > 0U) {
                    --state->dispatched_workers;
                }
                return;
            }
            job = state->ready.front();
            state->ready.pop_front();
            ++state->running;
        }
        job->Execute();
        job->Release();
        {
            std::scoped_lock lock(state->mutex);
            --state->running;
            --state->pending;
            if (state->pending == 0U || state->running == 0U) {
                state->cv.notify_all();
            }
        }
    }
}

void AstralJoltJobSystem::drain_dispatches() {
    if (queue_state_ == nullptr) {
        return;
    }
    while (true) {
        Job* local_job = nullptr;
        {
            std::unique_lock lock(queue_state_->mutex);
            if (queue_state_->pending == 0U) {
                return;
            }
            if (!queue_state_->ready.empty()) {
                local_job = queue_state_->ready.front();
                queue_state_->ready.pop_front();
                ++queue_state_->running;
            } else {
                queue_state_->cv.wait(lock, [&]() {
                    return !queue_state_->ready.empty() || queue_state_->pending == 0U;
                });
                continue;
            }
        }
        local_job->Execute();
        local_job->Release();
        {
            std::scoped_lock lock(queue_state_->mutex);
            --queue_state_->running;
            --queue_state_->pending;
            if (queue_state_->pending == 0U || queue_state_->running == 0U) {
                queue_state_->cv.notify_all();
            }
        }
    }
}

int AstralJoltJobSystem::GetMaxConcurrency() const {
    if (engine_jobs_ == nullptr || engine_jobs_->compute_worker_count() == 0U) {
        return 1;
    }
    return static_cast<int>(std::min<uint32_t>(engine_jobs_->compute_worker_count() + 1U, 8U));
}

JPH::JobSystem::JobHandle AstralJoltJobSystem::CreateJob(const char* inName, JPH::ColorArg inColor,
                                                         const JobFunction& inJobFunction,
                                                         JPH::uint32 inNumDependencies) {
    JPH::uint32 idx =
        jobs_.ConstructObject(inName, inColor, this, inJobFunction, inNumDependencies);
    if (idx == AvailableJobs::cInvalidObjectIndex) {
        drain_dispatches();
        idx = jobs_.ConstructObject(inName, inColor, this, inJobFunction, inNumDependencies);
    }
    JPH_ASSERT(idx != AvailableJobs::cInvalidObjectIndex);
    Job* job = &jobs_.Get(idx);
    JobHandle handle(job);
    if (inNumDependencies == 0U) {
        QueueJob(job);
    }
    return handle;
}

void AstralJoltJobSystem::QueueJob(Job* inJob) {
    if (engine_jobs_ == nullptr || queue_state_->max_workers == 0U) {
        inJob->Execute();
        return;
    }
    inJob->AddRef();
    QueueState* state = queue_state_;
    bool should_dispatch = false;
    {
        std::scoped_lock lock(state->mutex);
        state->ready.push_back(inJob);
        ++state->pending;
        if (state->dispatched_workers < state->max_workers) {
            ++state->dispatched_workers;
            should_dispatch = true;
        }
    }
    if (should_dispatch) {
        state->add_ref();
        engine_jobs_->dispatch(WakeTask{state}, nullptr, core::JobPool::Compute);
    }
}

void AstralJoltJobSystem::QueueJobs(Job** inJobs, JPH::uint inNumJobs) {
    for (JPH::uint i = 0U; i < inNumJobs; ++i) {
        QueueJob(inJobs[i]);
    }
}

void AstralJoltJobSystem::FreeJob(Job* inJob) {
    jobs_.DestructObject(inJob);
}

LayerFilterTables::LayerFilterTables() {
    (void)resolve_layer(BroadPhaseLayer::Static, 0U, kAllCollisionLayersMask);
}

core::Result<JPH::ObjectLayer> LayerFilterTables::resolve_layer(BroadPhaseLayer bp_layer,
                                                                uint32_t collision_layer,
                                                                uint32_t collision_mask) {
    if (collision_layer >= kMaxCollisionLayers) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "collision_layer must be in [0, 31]");
    }
    const uint64_t key = make_layer_key(bp_layer, collision_layer, collision_mask);
    std::scoped_lock lock(mutex_);
    if (auto it = key_to_layer_.find(key); it != key_to_layer_.end()) {
        return it->second;
    }
    if (entries_.size() >= kMaxObjectLayers) {
        return core::Error::make(core::ErrorCode::OutOfMemory,
                                 "Physics ObjectLayer table capacity (65535) exhausted");
    }
    const auto id = static_cast<JPH::ObjectLayer>(entries_.size());
    entries_.push_back({bp_layer, collision_layer, collision_mask});
    key_to_layer_.emplace(key, id);
    return id;
}

bool LayerFilterTables::matches_query_mask(JPH::ObjectLayer obj_layer, uint32_t query_mask,
                                           bool include_sensors) const noexcept {
    std::scoped_lock lock(mutex_);
    if (obj_layer >= entries_.size()) {
        return false;
    }
    const auto& e = entries_[obj_layer];
    if (!include_sensors && (e.bp_layer == BroadPhaseLayer::SensorDetectable ||
                             e.bp_layer == BroadPhaseLayer::SensorSilent)) {
        return false;
    }
    return (query_mask & (1U << e.collision_layer)) != 0U;
}

bool LayerFilterTables::is_detectable_sensor_layer(JPH::ObjectLayer obj_layer) const noexcept {
    std::scoped_lock lock(mutex_);
    return obj_layer < entries_.size() &&
           entries_[obj_layer].bp_layer == BroadPhaseLayer::SensorDetectable;
}

JPH::BroadPhaseLayer LayerFilterTables::GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const {
    std::scoped_lock lock(mutex_);
    if (inLayer >= entries_.size()) {
        return JPH::BroadPhaseLayer(0U);
    }
    return JPH::BroadPhaseLayer(static_cast<JPH::uint8>(entries_[inLayer].bp_layer));
}

#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
const char* LayerFilterTables::GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const {
    switch (static_cast<BroadPhaseLayer>(inLayer.GetValue())) {
    case BroadPhaseLayer::Static:
        return "Static";
    case BroadPhaseLayer::StaticLarge:
        return "StaticLarge";
    case BroadPhaseLayer::Dynamic:
        return "Dynamic";
    case BroadPhaseLayer::SensorDetectable:
        return "SensorDetectable";
    case BroadPhaseLayer::SensorSilent:
        return "SensorSilent";
    }
    return "Unknown";
}
#endif

bool LayerFilterTables::ShouldCollide(JPH::ObjectLayer inLayer1,
                                      JPH::BroadPhaseLayer inLayer2) const {
    std::scoped_lock lock(mutex_);
    if (inLayer1 >= entries_.size()) {
        return false;
    }
    const BroadPhaseLayer bp1 = entries_[inLayer1].bp_layer;
    const auto bp2 = static_cast<BroadPhaseLayer>(inLayer2.GetValue());
    if (bp1 == BroadPhaseLayer::SensorSilent || bp2 == BroadPhaseLayer::SensorSilent) {
        return false;
    }
    if (is_static_bp(bp1) && is_static_bp(bp2)) {
        return false;
    }
    return true;
}

bool LayerFilterTables::ShouldCollide(JPH::ObjectLayer inObject1,
                                      JPH::ObjectLayer inObject2) const {
    std::scoped_lock lock(mutex_);
    if (inObject1 >= entries_.size() || inObject2 >= entries_.size()) {
        return false;
    }
    const auto& e1 = entries_[inObject1];
    const auto& e2 = entries_[inObject2];
    if (e1.bp_layer == BroadPhaseLayer::SensorSilent ||
        e2.bp_layer == BroadPhaseLayer::SensorSilent) {
        return false;
    }
    if (is_static_bp(e1.bp_layer) && is_static_bp(e2.bp_layer)) {
        return false;
    }
    const bool m12 = (e1.collision_mask & (1U << e2.collision_layer)) != 0U;
    const bool m21 = (e2.collision_mask & (1U << e1.collision_layer)) != 0U;
    return m12 && m21;
}

void AstralContactListener::append_synthetic_event(const ContactEvent& ev) {
    std::scoped_lock lock(mutex_);
    pending_.push_back(ev);
}

bool AstralContactListener::has_pending_or_active_sensor_contact(BodyHandle a, BodyHandle b) {
    std::scoped_lock lock(mutex_);
    auto same_pair = [&](BodyHandle x, BodyHandle y) {
        return (x == a && y == b) || (x == b && y == a);
    };
    for (const auto& [k, info] : active_pairs_) {
        if (info.is_sensor && same_pair(info.body_a, info.body_b)) {
            return true;
        }
    }
    for (const auto& ev : pending_) {
        if (ev.type == ContactEventType::SensorEnter && same_pair(ev.body_a, ev.body_b)) {
            return true;
        }
    }
    return false;
}

void AstralContactListener::finish_step_and_swap(
    const std::unordered_map<uint64_t, uint64_t>& live_user_data,
    const std::unordered_map<uint64_t, uint64_t>& retired_user_data) {
    std::scoped_lock lock(mutex_);
    for (auto& ev : pending_) {
        ev.user_data_a = lookup_user_data(ev.body_a.pack(), live_user_data, retired_user_data);
        ev.user_data_b = lookup_user_data(ev.body_b.pack(), live_user_data, retired_user_data);
    }
    published_.swap(pending_);
    pending_.clear();
}

void AstralContactListener::clear() {
    std::scoped_lock lock(mutex_);
    pending_.clear();
    published_.clear();
    active_pairs_.clear();
}

AstralContactListener::PairKey
AstralContactListener::make_pair_key(const JPH::SubShapeIDPair& pair) noexcept {
    return PairKey{pair.GetBody1ID().GetIndexAndSequenceNumber(), pair.GetSubShapeID1().GetValue(),
                   pair.GetBody2ID().GetIndexAndSequenceNumber(), pair.GetSubShapeID2().GetValue()};
}

JPH::ValidateResult AstralContactListener::OnContactValidate(const JPH::Body&, const JPH::Body&,
                                                             JPH::RVec3Arg,
                                                             const JPH::CollideShapeResult&) {
    return JPH::ValidateResult::AcceptAllContactsForThisBodyPair;
}

void AstralContactListener::push_contact(ContactEventType type, const JPH::Body& b1,
                                         const JPH::Body& b2, const JPH::ContactManifold& manifold,
                                         const JPH::ContactSettings& settings) {
    ContactEvent ev{};
    ev.type = type;
    ev.body_a = BodyHandle::unpack(b1.GetUserData());
    ev.body_b = BodyHandle::unpack(b2.GetUserData());
    const JPH::Vec3 pt = manifold.mRelativeContactPointsOn1.empty()
                             ? manifold.mBaseOffset
                             : manifold.GetWorldSpaceContactPointOn1(0U);
    ev.contact_point = {pt.GetX(), pt.GetY(), pt.GetZ()};
    ev.contact_normal = {manifold.mWorldSpaceNormal.GetX(), manifold.mWorldSpaceNormal.GetY(),
                         manifold.mWorldSpaceNormal.GetZ()};
    ev.penetration = manifold.mPenetrationDepth;
    if (!b1.IsSensor() && !b2.IsSensor()) {
        JPH::CollisionEstimationResult est{};
        JPH::EstimateCollisionResponse(b1, b2, manifold, est, settings.mCombinedFriction,
                                       settings.mCombinedRestitution, 1.0f, 1);
        float max_imp = 0.0f;
        for (const auto& imp : est.mImpulses) {
            max_imp = std::max(max_imp, std::abs(imp.mContactImpulse));
        }
        ev.impulse_magnitude = max_imp;
    }
    std::scoped_lock lock(mutex_);
    pending_.push_back(ev);
}

void AstralContactListener::OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2,
                                           const JPH::ContactManifold& inManifold,
                                           JPH::ContactSettings& ioSettings) {
    const bool is_sensor = inBody1.IsSensor() || inBody2.IsSensor();
    const JPH::SubShapeIDPair pair(inBody1.GetID(), inManifold.mSubShapeID1, inBody2.GetID(),
                                   inManifold.mSubShapeID2);
    {
        std::scoped_lock lock(mutex_);
        active_pairs_[make_pair_key(pair)] = {BodyHandle::unpack(inBody1.GetUserData()),
                                              BodyHandle::unpack(inBody2.GetUserData()), is_sensor};
    }
    push_contact(is_sensor ? ContactEventType::SensorEnter : ContactEventType::Added, inBody1,
                 inBody2, inManifold, ioSettings);
}

void AstralContactListener::OnContactPersisted(const JPH::Body& inBody1, const JPH::Body& inBody2,
                                               const JPH::ContactManifold& inManifold,
                                               JPH::ContactSettings& ioSettings) {
    if (inBody1.IsSensor() || inBody2.IsSensor()) {
        return;
    }
    push_contact(ContactEventType::Persisted, inBody1, inBody2, inManifold, ioSettings);
}

void AstralContactListener::OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair) {
    std::scoped_lock lock(mutex_);
    auto it = active_pairs_.find(make_pair_key(inSubShapePair));
    if (it == active_pairs_.end()) {
        return;
    }
    ContactEvent ev{};
    ev.type = it->second.is_sensor ? ContactEventType::SensorExit : ContactEventType::Removed;
    ev.body_a = it->second.body_a;
    ev.body_b = it->second.body_b;
    active_pairs_.erase(it);
    pending_.push_back(ev);
}

} // namespace astral::physics::detail
