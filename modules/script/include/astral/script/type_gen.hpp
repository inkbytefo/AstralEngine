#pragma once

#include "astral/core/reflect.hpp"

#include <string>

namespace astral::script {

// Emits deterministic `--!strict` Luau type definitions (`astral.d.luau`) directly from
// `core::TypeRegistry` plus the built-in engine scripting APIs (world, input, physics, audio, log).
[[nodiscard]] std::string emit_type_definitions(const core::TypeRegistry& registry);

} // namespace astral::script
