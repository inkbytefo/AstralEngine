#pragma once

#include "astral/core/allocator.hpp"
#include "astral/core/job_system.hpp"
#include "astral/core/result.hpp"
#include "astral/physics/types.hpp"

// clang-format off
#include <Jolt/Jolt.h>
// clang-format on

#include <Jolt/Core/FixedSizeFreeList.h>
#include <Jolt/Core/JobSystemWithBarrier.h>
#include <Jolt/Core/TempAllocator.h>
#include <Jolt/Physics/Body/BodyID.h>
#include <Jolt/Physics/Collision/BroadPhase/BroadPhaseLayer.h>
#include <Jolt/Physics/Collision/ContactListener.h>
#include <Jolt/Physics/Collision/ObjectLayer.h>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace astral::physics::detail {

// 16-byte-aligned LIFO bump allocator with SystemAllocator fallback and one-time overflow warning.
class AstralJoltTempAllocator final : public JPH::TempAllocator {
public:
    explicit AstralJoltTempAllocator(uint32_t capacity_bytes);
    ~AstralJoltTempAllocator() override;

    AstralJoltTempAllocator(const AstralJoltTempAllocator&) = delete;
    AstralJoltTempAllocator& operator=(const AstralJoltTempAllocator&) = delete;

    void* Allocate(JPH::uint inSize) override;
    void Free(void* inAddress, JPH::uint inSize) override;

    [[nodiscard]] bool had_overflow() const noexcept { return overflow_warned_; }

private:
    core::SystemAllocator fallback_alloc_;
    uint8_t* base_ = nullptr;
    size_t capacity_ = 0U;
    size_t top_ = 0U;
    bool overflow_warned_ = false;
};

// Adapts JPH::JobSystemWithBarrier directly onto astral::core::JobSystem::Compute (ADR-009).
// Uses a ref-counted private ready queue so drain_dispatches() executes only physics jobs (never
// stealing unrelated engine jobs under the world lock) and never outlives job storage.
class AstralJoltJobSystem final : public JPH::JobSystemWithBarrier {
public:
    AstralJoltJobSystem(core::JobSystem* engine_jobs, uint32_t max_jobs, uint32_t max_barriers);
    ~AstralJoltJobSystem() override;

    void drain_dispatches();

    [[nodiscard]] int GetMaxConcurrency() const override;
    JobHandle CreateJob(const char* inName, JPH::ColorArg inColor, const JobFunction& inJobFunction,
                        JPH::uint32 inNumDependencies = 0U) override;

protected:
    void QueueJob(Job* inJob) override;
    void QueueJobs(Job** inJobs, JPH::uint inNumJobs) override;
    void FreeJob(Job* inJob) override;

private:
    struct QueueState {
        std::atomic<uint32_t> refs{1U};
        std::mutex mutex;
        std::condition_variable cv;
        std::deque<Job*> ready;
        uint32_t max_workers = 1U;
        uint32_t dispatched_workers = 0U;
        uint32_t running = 0U;
        uint32_t pending = 0U;
        bool alive = true;

        void add_ref() noexcept { refs.fetch_add(1U, std::memory_order_relaxed); }
        void release() noexcept {
            if (refs.fetch_sub(1U, std::memory_order_acq_rel) == 1U) {
                delete this;
            }
        }
    };

    static void run_worker_loop(QueueState* state);
    struct WakeTask {
        QueueState* state = nullptr;
        void operator()() const {
            run_worker_loop(state);
            state->release();
        }
        void on_discard() const noexcept {
            {
                std::scoped_lock lock(state->mutex);
                if (state->dispatched_workers > 0U) {
                    --state->dispatched_workers;
                }
            }
            state->release();
        }
    };

    using AvailableJobs = JPH::FixedSizeFreeList<Job>;
    core::JobSystem* engine_jobs_ = nullptr;
    QueueState* queue_state_ = nullptr;
    AvailableJobs jobs_;
};

struct ObjectLayerEntry {
    BroadPhaseLayer bp_layer = BroadPhaseLayer::Static;
    uint32_t collision_layer = 0U;
    uint32_t collision_mask = kAllCollisionLayersMask;
};

// 5 BroadPhaseLayer + dynamic 32-bit (layer, mask) ObjectLayer pair table (Godot Jolt pattern).
class LayerFilterTables final : public JPH::BroadPhaseLayerInterface,
                                public JPH::ObjectVsBroadPhaseLayerFilter,
                                public JPH::ObjectLayerPairFilter {
public:
    LayerFilterTables();

    [[nodiscard]] core::Result<JPH::ObjectLayer>
    resolve_layer(BroadPhaseLayer bp_layer, uint32_t collision_layer, uint32_t collision_mask);

    [[nodiscard]] bool matches_query_mask(JPH::ObjectLayer obj_layer, uint32_t query_mask,
                                          bool include_sensors) const noexcept;
    [[nodiscard]] bool is_detectable_sensor_layer(JPH::ObjectLayer obj_layer) const noexcept;

    [[nodiscard]] JPH::uint GetNumBroadPhaseLayers() const override { return 5U; }
    [[nodiscard]] JPH::BroadPhaseLayer GetBroadPhaseLayer(JPH::ObjectLayer inLayer) const override;
#if defined(JPH_EXTERNAL_PROFILE) || defined(JPH_PROFILE_ENABLED)
    [[nodiscard]] const char* GetBroadPhaseLayerName(JPH::BroadPhaseLayer inLayer) const override;
#endif
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer inLayer1,
                                     JPH::BroadPhaseLayer inLayer2) const override;
    [[nodiscard]] bool ShouldCollide(JPH::ObjectLayer inObject1,
                                     JPH::ObjectLayer inObject2) const override;

private:
    static constexpr uint32_t kMaxObjectLayers = 65535U;
    mutable std::mutex mutex_;
    std::vector<ObjectLayerEntry> entries_;
    std::unordered_map<uint64_t, JPH::ObjectLayer> key_to_layer_;
};

// Double-buffered thread-safe contact event collector with impulse estimation (ADR-009).
class AstralContactListener final : public JPH::ContactListener {
public:
    struct ActivePairInfo {
        BodyHandle body_a{};
        BodyHandle body_b{};
        bool is_sensor = false;
    };

    void append_synthetic_event(const ContactEvent& ev);
    [[nodiscard]] bool has_pending_or_active_sensor_contact(BodyHandle a, BodyHandle b);
    void finish_step_and_swap(const std::unordered_map<uint64_t, uint64_t>& live_user_data,
                              const std::unordered_map<uint64_t, uint64_t>& retired_user_data);
    void clear();

    [[nodiscard]] std::span<const ContactEvent> events() const noexcept { return published_; }

    JPH::ValidateResult
    OnContactValidate(const JPH::Body& inBody1, const JPH::Body& inBody2,
                      JPH::RVec3Arg inBaseOffset,
                      const JPH::CollideShapeResult& inCollisionResult) override;
    void OnContactAdded(const JPH::Body& inBody1, const JPH::Body& inBody2,
                        const JPH::ContactManifold& inManifold,
                        JPH::ContactSettings& ioSettings) override;
    void OnContactPersisted(const JPH::Body& inBody1, const JPH::Body& inBody2,
                            const JPH::ContactManifold& inManifold,
                            JPH::ContactSettings& ioSettings) override;
    void OnContactRemoved(const JPH::SubShapeIDPair& inSubShapePair) override;

private:
    struct PairKey {
        uint32_t body1 = 0U;
        uint32_t sub1 = 0U;
        uint32_t body2 = 0U;
        uint32_t sub2 = 0U;
        [[nodiscard]] bool operator==(const PairKey&) const noexcept = default;
    };
    struct PairKeyHash {
        [[nodiscard]] size_t operator()(const PairKey& k) const noexcept {
            const uint64_t h1 = (static_cast<uint64_t>(k.body1) << 32U) | k.body2;
            const uint64_t h2 = (static_cast<uint64_t>(k.sub1) << 32U) | k.sub2;
            return static_cast<size_t>(h1 ^ (h2 * 0x9E3779B97F4A7C15ULL));
        }
    };
    static PairKey make_pair_key(const JPH::SubShapeIDPair& pair) noexcept;
    void push_contact(ContactEventType type, const JPH::Body& b1, const JPH::Body& b2,
                      const JPH::ContactManifold& manifold, const JPH::ContactSettings& settings);

    std::mutex mutex_;
    std::vector<ContactEvent> pending_;
    std::vector<ContactEvent> published_;
    std::unordered_map<PairKey, ActivePairInfo, PairKeyHash> active_pairs_;
};

} // namespace astral::physics::detail
