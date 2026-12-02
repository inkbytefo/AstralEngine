#pragma once

#include "astral/core/result.hpp"
#include "astral/shader/types.hpp"

#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace astral::shader {

constexpr uint32_t kShaderBinMagic = 0x4E425341U; // "ASBN"
constexpr uint32_t kShaderBinVersion = 1U;

// Compact offline/runtime .ashaderbin format (ADR-007).
// Shipping builds only call read/deserialize and never invoke slangc.
[[nodiscard]] std::vector<uint8_t> serialize_shader_binary(const CompiledShader& shader);

[[nodiscard]] core::Result<CompiledShader>
deserialize_shader_binary(std::span<const uint8_t> bytes);

[[nodiscard]] core::Result<void> write_shader_binary_file(std::string_view path,
                                                          const CompiledShader& shader);

[[nodiscard]] core::Result<CompiledShader> read_shader_binary_file(std::string_view path);

} // namespace astral::shader
