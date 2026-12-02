#include "astral/core/asset_id.hpp"

#include <array>
#include <cstdio>

namespace astral::core {

namespace {

[[nodiscard]] int hex_digit(char c) noexcept {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return 10 + (c - 'a');
    }
    if (c >= 'A' && c <= 'F') {
        return 10 + (c - 'A');
    }
    return -1;
}

} // namespace

Uuid128 Uuid128::from_name_v5(std::string_view name) noexcept {
    // Deterministic 128-bit UUID derived via two independent salted FNV-1a 64-bit hashes,
    // stamped with RFC 4122 version 5 and variant 1 bits.
    uint64_t hi = fnv1a_64(name, 0xcbf29ce484222325ULL);
    uint64_t lo = fnv1a_64(name, 0x84222325cbf29ce4ULL ^ 0x9e3779b97f4a7c15ULL);
    hi = (hi & 0xFFFFFFFFFFFF0FFFULL) | 0x0000000000005000ULL;
    lo = (lo & 0x3FFFFFFFFFFFFFFFULL) | 0x8000000000000000ULL;
    return Uuid128{hi, lo};
}

Result<Uuid128> Uuid128::parse(std::string_view text) {
    uint64_t hi = 0;
    uint64_t lo = 0;
    int nibbles = 0;
    for (const char c : text) {
        if (c == '-') {
            continue;
        }
        const int val = hex_digit(c);
        if (val < 0) {
            return Error::make(ErrorCode::ParseError, "Invalid hex digit in UUID");
        }
        if (nibbles < 16) {
            hi = (hi << 4U) | static_cast<uint64_t>(val);
        } else if (nibbles < 32) {
            lo = (lo << 4U) | static_cast<uint64_t>(val);
        } else {
            return Error::make(ErrorCode::ParseError, "UUID exceeds 32 hex digits");
        }
        ++nibbles;
    }
    if (nibbles != 32) {
        return Error::make(ErrorCode::ParseError, "UUID must contain exactly 32 hex digits");
    }
    return Uuid128{hi, lo};
}

std::string Uuid128::to_string() const {
    std::array<char, 37> buf{};
    std::snprintf(buf.data(), buf.size(), "%08x-%04x-%04x-%04x-%012llx",
                  static_cast<unsigned>((high >> 32U) & 0xFFFFFFFFULL),
                  static_cast<unsigned>((high >> 16U) & 0xFFFFULL),
                  static_cast<unsigned>(high & 0xFFFFULL),
                  static_cast<unsigned>((low >> 48U) & 0xFFFFULL),
                  static_cast<unsigned long long>(low & 0x0000FFFFFFFFFFFFULL));
    return std::string(buf.data());
}

std::string AssetId::to_string() const {
    if (sub_id == 0U) {
        return guid.to_string();
    }
    return guid.to_string() + ":" + std::to_string(sub_id);
}

} // namespace astral::core
