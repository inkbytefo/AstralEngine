#pragma once

#include "astral/core/result.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace astral::core {

struct Uuid128 {
    uint64_t high = 0;
    uint64_t low = 0;

    [[nodiscard]] constexpr bool is_null() const noexcept { return high == 0 && low == 0; }
    [[nodiscard]] constexpr bool operator==(const Uuid128&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const Uuid128&) const noexcept = default;

    [[nodiscard]] static Uuid128 from_name_v5(std::string_view name) noexcept;
    [[nodiscard]] static Result<Uuid128> parse(std::string_view text);
    [[nodiscard]] std::string to_string() const;
};

struct AssetId {
    Uuid128 guid{};
    uint32_t sub_id = 0;

    [[nodiscard]] constexpr bool is_valid() const noexcept { return !guid.is_null(); }
    [[nodiscard]] constexpr bool operator==(const AssetId&) const noexcept = default;
    [[nodiscard]] constexpr auto operator<=>(const AssetId&) const noexcept = default;

    [[nodiscard]] static AssetId from_path(std::string_view virtual_path,
                                           uint32_t sub = 0) noexcept {
        return AssetId{Uuid128::from_name_v5(virtual_path), sub};
    }

    [[nodiscard]] std::string to_string() const;
};

[[nodiscard]] constexpr uint64_t fnv1a_64(std::string_view data,
                                          uint64_t seed = 14695981039346656037ULL) noexcept {
    uint64_t h = seed;
    for (const char ch : data) {
        h ^= static_cast<uint64_t>(static_cast<unsigned char>(ch));
        h *= 1099511628211ULL;
    }
    return h;
}

} // namespace astral::core

namespace std {

template <>
struct hash<astral::core::Uuid128> {
    [[nodiscard]] size_t operator()(const astral::core::Uuid128& id) const noexcept {
        return static_cast<size_t>(id.high ^ (id.low * 0x9e3779b97f4a7c15ULL));
    }
};

template <>
struct hash<astral::core::AssetId> {
    [[nodiscard]] size_t operator()(const astral::core::AssetId& id) const noexcept {
        const size_t h = hash<astral::core::Uuid128>{}(id.guid);
        return h ^ (static_cast<size_t>(id.sub_id) * 0x517cc1b727220a95ULL);
    }
};

} // namespace std
