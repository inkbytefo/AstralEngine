#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <thread>

namespace astral::core::detail {

// Bounded per-worker work-stealing deque (owner LIFO push/pop, peer FIFO steal)
// guarded by a compact per-deque atomic_flag spinlock so 64-byte inline Job values
// are copied with zero C++20 data races (100% ThreadSanitizer clean).
template <typename T, size_t kCapacityPow2 = 4096U>
class ChaseLevDeque {
public:
    static_assert((kCapacityPow2 & (kCapacityPow2 - 1U)) == 0U, "Capacity must be a power of two");
    static constexpr size_t kMask = kCapacityPow2 - 1U;

    [[nodiscard]] bool try_push_bottom(const T& item) noexcept {
        LockGuard guard(lock_);
        if (bottom_ - top_ >= kCapacityPow2) {
            return false;
        }
        buffer_[bottom_ & kMask] = item;
        ++bottom_;
        return true;
    }

    [[nodiscard]] std::optional<T> try_pop_bottom() noexcept {
        LockGuard guard(lock_);
        if (bottom_ == top_) {
            return std::nullopt;
        }
        --bottom_;
        return buffer_[bottom_ & kMask];
    }

    [[nodiscard]] std::optional<T> try_steal_top() noexcept {
        // Non-blocking try_lock on steal so stealers move immediately to another victim
        // rather than contending with an active owner.
        if (lock_.test_and_set(std::memory_order_acquire)) {
            return std::nullopt;
        }
        std::optional<T> out;
        if (top_ < bottom_) {
            out = buffer_[top_ & kMask];
            ++top_;
        }
        lock_.clear(std::memory_order_release);
        return out;
    }

private:
    struct LockGuard {
        std::atomic_flag& flag;
        explicit LockGuard(std::atomic_flag& f) noexcept : flag(f) {
            while (flag.test_and_set(std::memory_order_acquire)) {
                while (flag.test(std::memory_order_relaxed)) {
                    std::this_thread::yield();
                }
            }
        }
        ~LockGuard() noexcept { flag.clear(std::memory_order_release); }
    };

    alignas(64) std::atomic_flag lock_ = ATOMIC_FLAG_INIT;
    size_t top_ = 0;
    size_t bottom_ = 0;
    std::array<T, kCapacityPow2> buffer_{};
};

} // namespace astral::core::detail
