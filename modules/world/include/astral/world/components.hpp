#pragma once

#include "astral/core/math.hpp"
#include "astral/core/reflect.hpp"
#include "astral/world/entity.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace astral::world {

struct Name {
    std::string value;
};

struct LocalTransform {
    math::Transform value = math::Transform::identity();
};

struct WorldTransform {
    math::Mat4 matrix = math::Mat4::identity();
};

struct ChildOf {
    Entity parent{};
};

struct Children {
    std::vector<Entity> list;
};

struct HierarchyDepth {
    uint16_t depth = 0U;
};

void register_core_components(core::TypeRegistry& registry);

} // namespace astral::world

ASTRAL_REFLECT_STRUCT(astral::world::Name, "Name", ASTRAL_FIELD(astral::world::Name, value));

ASTRAL_REFLECT_STRUCT(astral::world::LocalTransform, "LocalTransform",
                      ASTRAL_FIELD(astral::world::LocalTransform, value));
