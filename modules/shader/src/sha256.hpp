#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace astral::shader::detail {

// Clean RFC-6234 SHA-256 implementation for content-addressed shader cache keys (ADR-007).
class Sha256 {
public:
    Sha256() noexcept;

    void update(std::span<const uint8_t> data) noexcept;
    void update(std::string_view text) noexcept;
    void update_u32(uint32_t value) noexcept;

    [[nodiscard]] std::array<uint8_t, 32> finish() noexcept;
    [[nodiscard]] static std::string to_hex(const std::array<uint8_t, 32>& digest);
    [[nodiscard]] static uint64_t to_u64(const std::array<uint8_t, 32>& digest) noexcept;

private:
    void transform(const uint8_t block[64]) noexcept;

    uint32_t state_[8]{};
    uint64_t bit_len_ = 0U;
    uint8_t buffer_[64]{};
    size_t buffer_len_ = 0U;
};

} // namespace astral::shader::detail
