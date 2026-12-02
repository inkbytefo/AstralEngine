#pragma once

#include "astral/core/handle.hpp"
#include "astral/core/reflect.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace astral::world {

struct EntityTag {};
using Entity = core::Handle<EntityTag>;
using WorldId = uint32_t;
using ComponentId = uint32_t;
using Tick = uint32_t;

inline constexpr ComponentId kInvalidComponentId = 0xFFFFFFFFU;
inline constexpr Tick kTickWrapThreshold = 1U << 29U; // 536,870,912 ticks before periodic clamp.

// Modular 32-bit change-tick comparison safe across uint32_t wraparound.
[[nodiscard]] constexpr bool is_tick_newer(Tick changed_tick, Tick since_tick,
                                           Tick current_tick) noexcept {
    if (changed_tick == 0U) {
        return false;
    }
    if (since_tick == 0U) {
        return true;
    }
    return static_cast<uint32_t>(current_tick - changed_tick) <
           static_cast<uint32_t>(current_tick - since_tick);
}

struct EntityRef {
    WorldId world_id = 0U;
    Entity entity{};

    [[nodiscard]] constexpr bool is_valid() const noexcept {
        return world_id != 0U && entity.is_valid();
    }
    [[nodiscard]] constexpr bool operator==(const EntityRef&) const noexcept = default;
};

enum class StoragePolicy : uint8_t {
    Table = 0,     // Contiguous SoA archetype columns (default)
    SparseSet = 1, // O(1) add/remove without archetype row migration (high-churn tags/states)
};

class World;

struct ComponentHooks {
    void (*on_add)(World& world, Entity entity, void* component, void* user_data) = nullptr;
    void (*on_remove)(World& world, Entity entity, void* component, void* user_data) = nullptr;
    void (*on_despawn)(World& world, Entity entity, void* component, void* user_data) = nullptr;
    void* user_data = nullptr;
};

struct ComponentMeta {
    ComponentId id = kInvalidComponentId;
    core::TypeId type_id = 0U;
    std::string name;
    size_t size = 0U;
    size_t alignment = 1U;
    StoragePolicy policy = StoragePolicy::Table;
    bool is_trivially_relocatable = false;
    core::TypeVTable vtable{};
    ComponentHooks hooks{};
};

} // namespace astral::world
