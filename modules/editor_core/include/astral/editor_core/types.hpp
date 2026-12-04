#pragma once

#include "astral/core/math.hpp"
#include "astral/world/entity.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace astral::editor_core {

constexpr uint32_t kInvalidNodeId = 0xFFFFFFFFU;

enum class GizmoMode : uint8_t {
    Translate = 0,
    Rotate = 1,
    Scale = 2,
};

enum class GizmoSpace : uint8_t {
    Local = 0,
    World = 1,
};

enum class PieState : uint8_t {
    Edit = 0,
    Playing = 1,
    Paused = 2,
};

struct PropertyPath {
    std::string component_name;
    std::string field_path;

    [[nodiscard]] bool empty() const noexcept {
        return component_name.empty() && field_path.empty();
    }
    [[nodiscard]] bool operator==(const PropertyPath&) const = default;
};

struct ComponentSnapshot {
    std::string type_name;
    std::vector<uint8_t> binary_data;
};

struct EntitySnapshot {
    world::Entity entity{};
    world::Entity parent{};
    size_t sibling_index = std::numeric_limits<size_t>::max();
    std::vector<ComponentSnapshot> components;
    std::vector<world::Entity> child_order;
};

} // namespace astral::editor_core
