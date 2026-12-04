#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/visitor.hpp"
#include "astral/editor_core/types.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace astral::editor_core {

struct PropertyNode {
    uint32_t id = kInvalidNodeId;
    uint32_t parent_id = kInvalidNodeId;
    std::string path;
    std::string component_name;
    std::string field_path;
    std::string label;
    core::FieldKind kind = core::FieldKind::Struct;
    core::FieldAttr attr{};
    core::JsonValue value;
    std::vector<std::string> enum_names;
    std::vector<uint32_t> children;
    bool is_component = false;
    bool is_container = false;
    bool mixed = false;
};

enum class PatchKind : uint8_t {
    Insert = 0,
    Update = 1,
    Remove = 2,
};

struct PropertyPatch {
    PatchKind kind = PatchKind::Update;
    std::string path;
    std::string parent_path;
    PropertyNode node{};
};

// Toolkit-agnostic Property Inspector Virtual DOM (O3DE DPE + Flax multi-edit mixed concept).
struct InspectorDom {
    world::WorldId world_id = 0U;
    std::vector<world::Entity> selection;
    uint64_t revision = 0U;
    std::vector<PropertyNode> nodes;

    [[nodiscard]] const PropertyNode* find_by_path(std::string_view path) const noexcept;
    [[nodiscard]] core::JsonValue to_json() const;
};

[[nodiscard]] InspectorDom build_inspector_dom(const world::World& world,
                                               const core::TypeRegistry& registry,
                                               std::span<const world::Entity> selection,
                                               uint64_t revision = 0U);

[[nodiscard]] std::vector<PropertyPatch> diff_inspector_dom(const InspectorDom& previous,
                                                            const InspectorDom& current);

} // namespace astral::editor_core
