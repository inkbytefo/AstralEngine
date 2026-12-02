#pragma once

#include "astral/core/clock.hpp"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace astral::core {

struct ProfileEvent {
    std::string_view name;
    std::string_view category;
    uint64_t start_ns = 0;
    uint64_t duration_ns = 0;
    uint32_t thread_id = 0;
};

class Profiler {
public:
    explicit Profiler(const ITimeSource& clock, size_t max_events = 16384U);

    void set_enabled(bool enabled) noexcept { enabled_.store(enabled, std::memory_order_relaxed); }
    [[nodiscard]] bool is_enabled() const noexcept {
        return enabled_.load(std::memory_order_relaxed);
    }

    void record(std::string_view name, std::string_view category, uint64_t start_ns,
                uint64_t duration_ns);

    [[nodiscard]] std::vector<ProfileEvent> snapshot() const;
    void clear();
    [[nodiscard]] std::string export_chrome_trace_json() const;
    [[nodiscard]] const ITimeSource& clock() const noexcept { return clock_; }

private:
    const ITimeSource& clock_;
    mutable std::mutex mutex_;
    std::vector<ProfileEvent> events_;
    size_t max_events_ = 16384U;
    std::atomic<bool> enabled_{true};
};

class ProfileScope {
public:
    ProfileScope(Profiler* profiler, std::string_view name,
                 std::string_view category = "engine") noexcept;
    ~ProfileScope();

    ProfileScope(const ProfileScope&) = delete;
    ProfileScope& operator=(const ProfileScope&) = delete;

private:
    Profiler* profiler_ = nullptr;
    std::string_view name_;
    std::string_view category_;
    uint64_t start_ns_ = 0;
};

} // namespace astral::core
