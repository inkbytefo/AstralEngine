#pragma once

#include "astral/core/result.hpp"
#include "astral/shader/types.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace astral::shader::detail {

[[nodiscard]] core::Result<ShaderReflection>
parse_slang_reflection_json(std::string_view json_text, ShaderStage stage,
                            std::string_view entry_point);

[[nodiscard]] std::vector<std::string> parse_depfile(std::string_view depfile_text);

} // namespace astral::shader::detail
