#pragma once

#include <cstdint>

namespace astral::core {

class ITimeSource {
public:
    virtual ~ITimeSource() = default;
    [[nodiscard]] virtual uint64_t now_ns() const noexcept = 0;
};

class MonotonicClock final : public ITimeSource {
public:
    MonotonicClock() noexcept;
    [[nodiscard]] uint64_t now_ns() const noexcept override;

private:
    uint64_t start_ns_ = 0;
};

class VirtualClock final : public ITimeSource {
public:
    explicit VirtualClock(uint64_t initial_ns = 0) noexcept : now_ns_(initial_ns) {}

    [[nodiscard]] uint64_t now_ns() const noexcept override { return now_ns_; }
    void advance_ns(uint64_t delta_ns) noexcept { now_ns_ += delta_ns; }
    void advance_seconds(double seconds) noexcept;
    void set_ns(uint64_t ns) noexcept { now_ns_ = ns; }

private:
    uint64_t now_ns_ = 0;
};

[[nodiscard]] constexpr double ns_to_seconds(uint64_t ns) noexcept {
    return static_cast<double>(ns) * 1.0e-9;
}

[[nodiscard]] constexpr double ns_to_ms(uint64_t ns) noexcept {
    return static_cast<double>(ns) * 1.0e-6;
}

} // namespace astral::core
