#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/core/visitor.hpp"
#include "astral/editor_core/types.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace astral::editor_core::detail {

enum class PropertyWriteMode : uint8_t {
    Authoring = 0,
    SceneDeserialize = 1,
    TrustedRestore = 2,
};

struct ResolvedField {
    core::FieldKind kind = core::FieldKind::Struct;
    core::TypeId field_type_id = 0U;
    core::FieldAttr attr{};
    size_t size = 0U;
    bool is_signed_enum = false;
    bool read_only = false;
    void* ptr = nullptr;
};

[[nodiscard]] bool double_fits_float(double v) noexcept;

[[nodiscard]] bool is_component_layout_compatible(const world::ComponentMeta& meta,
                                                  const core::TypeDescriptor& td) noexcept;

[[nodiscard]] world::ComponentId
find_verified_reflected_component_id(const world::World& world,
                                     const core::TypeDescriptor& td) noexcept;

[[nodiscard]] world::ComponentId
ensure_reflected_component_registered(world::World& world, const core::TypeDescriptor& td);

[[nodiscard]] bool is_hierarchy_internal_component(const world::World& world,
                                                   world::ComponentId cid) noexcept;

[[nodiscard]] core::JsonValue read_resolved_to_json(const ResolvedField& rf,
                                                    const core::TypeRegistry& reg);

[[nodiscard]] core::Result<void>
write_resolved_from_json_inplace(const ResolvedField& rf, const core::JsonValue& val,
                                 const core::TypeRegistry& reg,
                                 PropertyWriteMode mode = PropertyWriteMode::Authoring);

[[nodiscard]] core::Result<void>
write_field_path_inplace(const core::TypeDescriptor& td, void* instance,
                         std::string_view field_path, const core::JsonValue& new_value,
                         const core::TypeRegistry& registry,
                         PropertyWriteMode mode = PropertyWriteMode::Authoring);

[[nodiscard]] core::Result<core::JsonValue>
read_component_to_json(const core::TypeDescriptor& td, const void* instance,
                       const core::TypeRegistry& registry);

[[nodiscard]] core::Result<void>
write_component_from_json(const core::TypeDescriptor& td, void* instance,
                          const core::JsonValue& json, const core::TypeRegistry& registry,
                          PropertyWriteMode mode = PropertyWriteMode::Authoring);

[[nodiscard]] core::Result<core::JsonValue>
read_field_path_to_json(const core::TypeDescriptor& td, const void* instance,
                        std::string_view field_path, const core::TypeRegistry& registry);

[[nodiscard]] core::Result<void>
write_field_path_from_json(const core::TypeDescriptor& td, void* instance,
                           std::string_view field_path, const core::JsonValue& new_value,
                           const core::TypeRegistry& registry,
                           PropertyWriteMode mode = PropertyWriteMode::Authoring);

[[nodiscard]] core::Result<std::vector<uint8_t>>
capture_component_binary(const core::TypeDescriptor& td, void* instance,
                         const core::TypeRegistry& registry, bool strict_enums = true);

[[nodiscard]] core::Result<void> restore_component_binary(const core::TypeDescriptor& td,
                                                          void* instance,
                                                          std::span<const uint8_t> bytes,
                                                          const core::TypeRegistry& registry,
                                                          bool strict_enums = true);

[[nodiscard]] core::Result<std::vector<EntitySnapshot>>
capture_entity_subtree(const world::World& world, const core::TypeRegistry& registry,
                       world::Entity root);

[[nodiscard]] std::string encode_hex(std::span<const uint8_t> bytes);
[[nodiscard]] core::Result<std::vector<uint8_t>> decode_hex(std::string_view hex);

} // namespace astral::editor_core::detail
