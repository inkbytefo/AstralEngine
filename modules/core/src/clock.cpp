#include "astral/core/clock.hpp"

#include <chrono>
#include <cmath>

namespace astral::core {

namespace {

[[nodiscard]] uint64_t steady_now_ns() noexcept {
    const auto now = std::chrono::steady_clock::now().time_since_epoch();
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

} // namespace

MonotonicClock::MonotonicClock() noexcept : start_ns_(steady_now_ns()) {}

uint64_t MonotonicClock::now_ns() const noexcept {
    const uint64_t current = steady_now_ns();
    return current >= start_ns_ ? (current - start_ns_) : 0ULL;
}

void VirtualClock::advance_seconds(double seconds) noexcept {
    if (seconds <= 0.0 || !std::isfinite(seconds)) {
        return;
    }
    now_ns_ += static_cast<uint64_t>(seconds * 1.0e9);
}

} // namespace astral::core
