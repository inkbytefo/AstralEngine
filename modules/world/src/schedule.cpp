#include "astral/world/schedule.hpp"

#include <algorithm>

namespace astral::world {

namespace {

[[nodiscard]] bool shares_any(const std::vector<ComponentId>& a,
                              const std::vector<ComponentId>& b) noexcept {
    for (const ComponentId x : a) {
        if (std::find(b.begin(), b.end(), x) != b.end()) {
            return true;
        }
    }
    return false;
}

} // namespace

bool SystemAccess::conflicts_with(const SystemAccess& other) const noexcept {
    if (exclusive_world || other.exclusive_world) {
        return true;
    }
    return shares_any(writes, other.writes) || shares_any(writes, other.reads) ||
           shares_any(reads, other.writes);
}

void* Schedule::LockedAllocator::allocate(size_t bytes, size_t alignment) {
    std::scoped_lock lock(mutex);
    return backing ? backing->allocate(bytes, alignment) : nullptr;
}

void Schedule::LockedAllocator::deallocate(void* ptr, size_t bytes, size_t alignment) noexcept {
    std::scoped_lock lock(mutex);
    if (backing) {
        backing->deallocate(ptr, bytes, alignment);
    }
}

Schedule::Schedule(core::IAllocator* allocator)
    : locked_alloc_(std::make_unique<LockedAllocator>()) {
    if (allocator) {
        locked_alloc_->backing = allocator;
    } else {
        owned_allocator_ = std::make_unique<core::SystemAllocator>();
        locked_alloc_->backing = owned_allocator_.get();
    }
}

Schedule::~Schedule() {
    reusable_buffers_.clear();
}

void Schedule::add_system(std::string name, SystemAccess access, SystemFn fn) {
    systems_.push_back(SystemNode{std::move(name), std::move(access), std::move(fn)});
    dirty_ = true;
}

void Schedule::compile() {
    waves_.clear();
    const size_t n = systems_.size();
    std::vector<size_t> wave_of(n, 0U);
    size_t max_wave = 0U;

    for (size_t i = 0; i < n; ++i) {
        size_t w = 0U;
        for (size_t prev = 0; prev < i; ++prev) {
            if (systems_[prev].access.conflicts_with(systems_[i].access)) {
                w = std::max(w, wave_of[prev] + 1U);
            }
        }
        wave_of[i] = w;
        max_wave = std::max(max_wave, w);
    }

    if (n > 0U) {
        waves_.resize(max_wave + 1U);
        for (size_t i = 0; i < n; ++i) {
            waves_[wave_of[i]].push_back(i);
        }
    }
    dirty_ = false;
}

void Schedule::ensure_command_buffers(size_t needed) {
    while (reusable_buffers_.size() < needed) {
        reusable_buffers_.push_back(std::make_unique<CommandBuffer>(*locked_alloc_));
    }
}

void Schedule::run(World& world, core::JobSystem& jobs, double dt) {
    if (dirty_) {
        compile();
    }
    size_t max_width = 1U;
    for (const auto& wave : waves_) {
        max_width = std::max(max_width, wave.size());
    }
    ensure_command_buffers(max_width);

    for (const auto& wave : waves_) {
        if (wave.size() == 1U) {
            CommandBuffer& cmd = *reusable_buffers_[0];
            SystemContext ctx{world, cmd, dt};
            systems_[wave[0]].fn(ctx);
            cmd.flush(world);
            continue;
        }

        core::JobCounter counter;
        for (size_t i = 0; i < wave.size(); ++i) {
            SystemNode* node = &systems_[wave[i]];
            CommandBuffer* cmd = reusable_buffers_[i].get();
            jobs.dispatch(
                [node, &world, cmd, dt]() {
                    SystemContext ctx{world, *cmd, dt};
                    node->fn(ctx);
                },
                &counter, core::JobPool::Compute);
        }
        jobs.wait(counter);

        for (size_t i = 0; i < wave.size(); ++i) {
            reusable_buffers_[i]->flush(world);
        }
    }
}

} // namespace astral::world
