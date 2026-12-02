#pragma once

#include "astral/core/allocator.hpp"
#include "astral/core/job_system.hpp"
#include "astral/world/commands.hpp"
#include "astral/world/entity.hpp"
#include "astral/world/world.hpp"

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace astral::world {

struct SystemAccess {
    std::vector<ComponentId> reads;
    std::vector<ComponentId> writes;
    bool exclusive_world = false;

    template <typename T>
    SystemAccess& read(World& world) {
        reads.push_back(world.component_id<std::remove_cvref_t<T>>());
        return *this;
    }

    template <typename T>
    SystemAccess& write(World& world) {
        writes.push_back(world.component_id<std::remove_cvref_t<T>>());
        return *this;
    }

    [[nodiscard]] bool conflicts_with(const SystemAccess& other) const noexcept;
};

struct SystemContext {
    World& world;
    CommandBuffer& commands;
    double dt = 0.0;
};

using SystemFn = std::function<void(SystemContext&)>;

// Auto-parallel conflict-DAG system scheduler with deterministic ApplyDeferred waves (ADR-005).
class Schedule {
public:
    explicit Schedule(core::IAllocator* allocator = nullptr);
    ~Schedule();

    Schedule(const Schedule&) = delete;
    Schedule& operator=(const Schedule&) = delete;

    void add_system(std::string name, SystemAccess access, SystemFn fn);
    void compile();
    void run(World& world, core::JobSystem& jobs, double dt);

    [[nodiscard]] size_t system_count() const noexcept { return systems_.size(); }
    [[nodiscard]] size_t wave_count() const noexcept { return waves_.size(); }

private:
    struct SystemNode {
        std::string name;
        SystemAccess access;
        SystemFn fn;
    };

    struct LockedAllocator final : core::IAllocator {
        std::mutex mutex;
        core::IAllocator* backing = nullptr;

        void* allocate(size_t bytes, size_t alignment) override;
        void deallocate(void* ptr, size_t bytes, size_t alignment) noexcept override;
    };

    void ensure_command_buffers(size_t needed);

    std::vector<SystemNode> systems_;
    std::vector<std::vector<size_t>> waves_;
    std::unique_ptr<core::SystemAllocator> owned_allocator_;
    std::unique_ptr<LockedAllocator> locked_alloc_;
    std::vector<std::unique_ptr<CommandBuffer>> reusable_buffers_;
    bool dirty_ = true;
};

} // namespace astral::world
