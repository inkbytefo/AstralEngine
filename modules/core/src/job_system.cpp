#include "astral/core/job_system.hpp"

#include "chase_lev_deque.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <vector>

namespace astral::core {

namespace {

thread_local uint32_t tls_worker_index = 0xFFFFFFFFU;
thread_local const void* tls_owner_impl = nullptr;
thread_local uint32_t tls_wait_depth = 0U;

[[nodiscard]] uint32_t resolve_compute_count(uint32_t requested) noexcept {
    if (requested != 0xFFFFFFFFU) {
        return requested;
    }
    const uint32_t hw = std::max(1U, std::thread::hardware_concurrency());
    return hw > 2U ? (hw - 2U) : 1U;
}

[[nodiscard]] uint32_t resolve_async_count(uint32_t requested) noexcept {
    if (requested != 0xFFFFFFFFU) {
        return requested;
    }
    const uint32_t hw = std::max(1U, std::thread::hardware_concurrency());
    return std::max(1U, hw / 4U);
}

struct MpmcQueue {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Job> queue;
    bool stopping = false;

    void push(const Job& job) {
        {
            std::scoped_lock lock(mutex);
            queue.push_back(job);
        }
        cv.notify_one();
    }

    bool try_pop(Job& out) {
        std::scoped_lock lock(mutex);
        if (queue.empty()) {
            return false;
        }
        out = queue.front();
        queue.pop_front();
        return true;
    }

    bool wait_pop(Job& out) {
        std::unique_lock lock(mutex);
        cv.wait(lock, [this]() { return stopping || !queue.empty(); });
        if (queue.empty()) {
            return false;
        }
        out = queue.front();
        queue.pop_front();
        return true;
    }

    void stop() {
        {
            std::scoped_lock lock(mutex);
            stopping = true;
        }
        cv.notify_all();
    }
};

} // namespace

struct JobSystem::Impl {
    struct ComputeWorker {
        detail::ChaseLevDeque<Job, 4096U> deque;
        std::thread thread;
    };

    uint32_t compute_count = 0;
    uint32_t async_count = 0;
    uint32_t io_count = 0;

    std::atomic<bool> stopping{false};
    std::atomic<uint64_t> compute_epoch{0};
    std::atomic<uint32_t> sleeping_workers{0};
    std::mutex wake_mutex;
    std::condition_variable wake_cv;

    std::vector<std::unique_ptr<ComputeWorker>> compute_workers;
    MpmcQueue compute_overflow;
    MpmcQueue async_queue;
    MpmcQueue io_queue;
    std::vector<std::thread> async_threads;
    std::vector<std::thread> io_threads;

    explicit Impl(const JobSystemDesc& desc) {
        compute_count = resolve_compute_count(desc.compute_workers);
        async_count = compute_count == 0U ? 0U : resolve_async_count(desc.async_workers);
        io_count = compute_count == 0U ? 0U : desc.io_workers;

        compute_workers.reserve(compute_count);
        for (uint32_t i = 0; i < compute_count; ++i) {
            compute_workers.push_back(std::make_unique<ComputeWorker>());
        }
        for (uint32_t i = 0; i < compute_count; ++i) {
            compute_workers[i]->thread = std::thread([this, i]() { run_compute_worker(i); });
        }
        for (uint32_t i = 0; i < async_count; ++i) {
            async_threads.emplace_back([this, i]() { run_simple_worker(async_queue, i); });
        }
        for (uint32_t i = 0; i < io_count; ++i) {
            io_threads.emplace_back([this, i]() { run_simple_worker(io_queue, i); });
        }
    }

    ~Impl() {
        {
            std::scoped_lock lock(wake_mutex);
            stopping.store(true, std::memory_order_release);
        }
        compute_overflow.stop();
        async_queue.stop();
        io_queue.stop();
        wake_cv.notify_all();

        for (auto& w : compute_workers) {
            if (w->thread.joinable()) {
                w->thread.join();
            }
        }
        for (auto& t : async_threads) {
            if (t.joinable()) {
                t.join();
            }
        }
        for (auto& t : io_threads) {
            if (t.joinable()) {
                t.join();
            }
        }
        // Release any unexecuted queued jobs that registered an on_discard() hook.
        auto discard_job = [](Job& j) noexcept {
            if (j.ops && j.ops->discard) {
                j.ops->discard(j.storage);
            }
        };
        for (auto& w : compute_workers) {
            while (auto j = w->deque.try_pop_bottom()) {
                discard_job(*j);
            }
        }
        Job leftover{};
        while (compute_overflow.try_pop(leftover)) {
            discard_job(leftover);
        }
        while (async_queue.try_pop(leftover)) {
            discard_job(leftover);
        }
        while (io_queue.try_pop(leftover)) {
            discard_job(leftover);
        }
    }

    static void execute_job(Job& job, uint32_t worker_idx) {
        if (job.ops && job.ops->invoke) {
            job.ops->invoke(job.storage, worker_idx);
        }
        if (job.counter) {
            job.counter->remaining.fetch_sub(1, std::memory_order_release);
        }
    }

    void notify_compute_worker() {
        compute_epoch.fetch_add(1U, std::memory_order_seq_cst);
        if (sleeping_workers.load(std::memory_order_seq_cst) > 0U) {
            {
                std::scoped_lock lock(wake_mutex);
            }
            wake_cv.notify_one();
        }
    }

    bool try_acquire_compute_job(Job& out, uint32_t self_idx) {
        if (self_idx < compute_count) {
            if (auto local = compute_workers[self_idx]->deque.try_pop_bottom()) {
                out = *local;
                return true;
            }
        }
        if (compute_overflow.try_pop(out)) {
            return true;
        }
        for (uint32_t offset = 1; offset <= compute_count; ++offset) {
            const uint32_t victim = (self_idx + offset) % compute_count;
            if (victim == self_idx) {
                continue;
            }
            if (auto stolen = compute_workers[victim]->deque.try_steal_top()) {
                out = *stolen;
                return true;
            }
        }
        return false;
    }

    void run_compute_worker(uint32_t idx) {
        tls_worker_index = idx;
        tls_owner_impl = this;
        Job job{};
        while (!stopping.load(std::memory_order_acquire)) {
            const uint64_t seen = compute_epoch.load(std::memory_order_acquire);
            if (try_acquire_compute_job(job, idx)) {
                execute_job(job, idx);
                continue;
            }
            std::unique_lock lock(wake_mutex);
            sleeping_workers.fetch_add(1U, std::memory_order_seq_cst);
            wake_cv.wait(lock, [this, seen]() {
                return stopping.load(std::memory_order_acquire) ||
                       compute_epoch.load(std::memory_order_seq_cst) != seen;
            });
            sleeping_workers.fetch_sub(1U, std::memory_order_relaxed);
        }
        tls_owner_impl = nullptr;
        tls_worker_index = 0xFFFFFFFFU;
    }

    void run_simple_worker(MpmcQueue& q, uint32_t idx) {
        Job job{};
        while (q.wait_pop(job)) {
            execute_job(job, idx);
        }
    }
};

JobSystem::JobSystem(const JobSystemDesc& desc) : impl_(std::make_unique<Impl>(desc)) {}
JobSystem::~JobSystem() = default;

void JobSystem::submit(Job job, JobPool pool) {
    if (job.counter) {
        job.counter->remaining.fetch_add(1, std::memory_order_relaxed);
    }

    // Deterministic single-thread inline mode (compute_workers == 0).
    if (impl_->compute_count == 0U) {
        Impl::execute_job(job, 0U);
        return;
    }

    if (pool == JobPool::AsyncCompute && impl_->async_count > 0U) {
        impl_->async_queue.push(job);
        return;
    }
    if (pool == JobPool::Io && impl_->io_count > 0U) {
        impl_->io_queue.push(job);
        return;
    }

    // Compute pool (also fallback when AsyncCompute/Io have 0 dedicated workers).
    if (tls_owner_impl == impl_.get() && tls_worker_index < impl_->compute_count) {
        if (impl_->compute_workers[tls_worker_index]->deque.try_push_bottom(job)) {
            impl_->notify_compute_worker();
            return;
        }
    }
    impl_->compute_overflow.push(job);
    impl_->notify_compute_worker();
}

void JobSystem::wait(JobCounter& counter) {
    constexpr uint32_t kMaxCooperativeDepth = 8U;
    if (counter.is_done()) {
        return;
    }
    const uint32_t self_idx = current_worker_index();

    ++tls_wait_depth;
    Job job{};
    while (!counter.is_done()) {
        if (tls_wait_depth <= kMaxCooperativeDepth && impl_->compute_count > 0U &&
            impl_->try_acquire_compute_job(job, self_idx)) {
            Impl::execute_job(job, self_idx);
        } else {
            std::this_thread::yield();
        }
    }
    --tls_wait_depth;
}

uint32_t JobSystem::current_worker_index() const noexcept {
    if (tls_owner_impl == impl_.get() && tls_worker_index < impl_->compute_count) {
        return tls_worker_index;
    }
    return impl_->compute_count;
}

uint32_t JobSystem::compute_worker_count() const noexcept {
    return impl_->compute_count;
}
uint32_t JobSystem::async_worker_count() const noexcept {
    return impl_->async_count;
}
uint32_t JobSystem::io_worker_count() const noexcept {
    return impl_->io_count;
}

} // namespace astral::core
