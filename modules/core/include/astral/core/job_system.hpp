#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>
#include <utility>

namespace astral::core {

enum class JobPool : uint8_t {
    Compute = 0,      // High-priority intra-frame work (ECS, physics, culling)
    AsyncCompute = 1, // Multi-frame background work (shader/PSO compile, decoding)
    Io = 2,           // Sleeping disk / archive / transport I/O
};

// Cache-line-aligned atomic counter preventing false sharing (OGRE-Next / Lumix pattern).
struct alignas(64) JobCounter {
    std::atomic<int32_t> remaining{0};

    [[nodiscard]] bool is_done() const noexcept {
        return remaining.load(std::memory_order_acquire) == 0;
    }
};

// Fixed 64-byte inline SBO job (zero heap allocation per dispatch).
// `worker_index` passed to InvokeFn lies in [0, compute_worker_count()]:
//   - [0, compute_worker_count() - 1] for dedicated Compute workers
//   - compute_worker_count() for non-worker cooperative callers (e.g. main thread)
struct alignas(64) Job {
    static constexpr size_t kInlineBytes = 48;

    using InvokeFn = void (*)(void* storage, uint32_t worker_index);
    using DiscardFn = void (*)(void* storage) noexcept;

    struct Ops {
        InvokeFn invoke = nullptr;
        DiscardFn discard = nullptr;
    };

    const Ops* ops = nullptr;
    JobCounter* counter = nullptr;
    alignas(8) unsigned char storage[kInlineBytes]{};

    template <typename Fn>
    static Job make(Fn&& fn, JobCounter* ctr = nullptr) noexcept(
        std::is_nothrow_constructible_v<std::decay_t<Fn>, Fn&&>) {
        using Decayed = std::decay_t<Fn>;
        static_assert(sizeof(Decayed) <= kInlineBytes,
                      "Job callable exceeds 48-byte SBO; store large state in LinearArena");
        static_assert(alignof(Decayed) <= 8, "Job callable alignment exceeds 8 bytes");
        static_assert(std::is_trivially_copyable_v<Decayed>,
                      "Job callable must be trivially copyable for zero-overhead value SBO");

        static constexpr Ops kOps{
            [](void* raw, uint32_t worker_idx) {
                auto* callable = static_cast<Decayed*>(raw);
                if constexpr (std::is_invocable_v<Decayed&, uint32_t>) {
                    (*callable)(worker_idx);
                } else {
                    (*callable)();
                }
            },
            []() constexpr -> DiscardFn {
                if constexpr (requires(Decayed& d) { d.on_discard(); }) {
                    return [](void* raw) noexcept { static_cast<Decayed*>(raw)->on_discard(); };
                } else {
                    return nullptr;
                }
            }(),
        };

        Job job;
        job.ops = &kOps;
        job.counter = ctr;
        ::new (job.storage) Decayed(std::forward<Fn>(fn));
        return job;
    }
};

static_assert(sizeof(Job) == 64, "Job must fit in a single 64-byte cache line");

struct JobSystemDesc {
    // 0 = single-threaded deterministic inline mode; UINT32_MAX = auto hardware count.
    uint32_t compute_workers = 0xFFFFFFFFU;
    uint32_t async_workers = 0xFFFFFFFFU;
    uint32_t io_workers = 2U;
};

// 3-tier work-stealing JobSystem (Bevy + WickedEngine + Lumix synthesis, ADR-003).
class JobSystem {
public:
    explicit JobSystem(const JobSystemDesc& desc = {});
    ~JobSystem();

    JobSystem(const JobSystem&) = delete;
    JobSystem& operator=(const JobSystem&) = delete;

    void submit(Job job, JobPool pool = JobPool::Compute);

    template <typename Fn>
    void dispatch(Fn&& fn, JobCounter* counter = nullptr, JobPool pool = JobPool::Compute) {
        submit(Job::make(std::forward<Fn>(fn), counter), pool);
    }

    // Cooperative work-stealing wait (deadlock-free nested waits on Compute pool).
    void wait(JobCounter& counter);

    template <typename Fn>
    void parallel_for(uint32_t count, uint32_t grain_size, Fn&& fn) {
        if (count == 0U) {
            return;
        }
        const uint32_t step = grain_size == 0U ? 1U : grain_size;
        if (compute_worker_count() == 0U || count <= step) {
            fn(0U, count, current_worker_index());
            return;
        }

        JobCounter counter;
        const auto* fn_ptr = &fn;
        uint32_t begin = 0U;
        while (begin < count) {
            const uint32_t rem = count - begin;
            const uint32_t chunk = rem < step ? rem : step;
            const uint32_t end = begin + chunk;
            dispatch(
                [fn_ptr, begin, end](uint32_t worker_idx) { (*fn_ptr)(begin, end, worker_idx); },
                &counter, JobPool::Compute);
            begin = end;
        }
        wait(counter);
    }

    [[nodiscard]] uint32_t current_worker_index() const noexcept;
    [[nodiscard]] uint32_t compute_worker_count() const noexcept;
    [[nodiscard]] uint32_t async_worker_count() const noexcept;
    [[nodiscard]] uint32_t io_worker_count() const noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace astral::core
