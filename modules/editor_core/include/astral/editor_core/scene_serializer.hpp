#pragma once

#include "astral/core/reflect.hpp"
#include "astral/core/result.hpp"
#include "astral/core/visitor.hpp"
#include "astral/world/world.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace astral::editor_core {

// Binary snapshot serialization via core::BinaryWriteVisitor / BinaryReadVisitor (PiE).
[[nodiscard]] core::Result<std::vector<uint8_t>>
serialize_world_binary(const world::World& world, const core::TypeRegistry& registry);

[[nodiscard]] core::Result<void> deserialize_world_binary(std::span<const uint8_t> bytes,
                                                          world::World& out_world,
                                                          const core::TypeRegistry& registry);

// Deterministic edit-time JSON serialization for clean git diffs (ADR-013).
[[nodiscard]] core::Result<core::JsonValue>
serialize_world_json(const world::World& world, const core::TypeRegistry& registry);

[[nodiscard]] core::Result<void> deserialize_world_json(const core::JsonValue& doc,
                                                        world::World& out_world,
                                                        const core::TypeRegistry& registry);

// RFC 6902 JSON Patch generation and application (supports RFC 6901 ~0 / ~1 escaping,
// strict RFC 6901 array indices without leading zeroes, and ops: add, remove, replace, move,
// copy, test; root removal returns InvalidArgument because JsonValue is always rooted).
[[nodiscard]] core::JsonValue compute_rfc6902_diff(const core::JsonValue& before,
                                                   const core::JsonValue& after);

[[nodiscard]] core::Result<core::JsonValue> apply_rfc6902_diff(const core::JsonValue& base,
                                                               const core::JsonValue& patch);

} // namespace astral::editor_core
