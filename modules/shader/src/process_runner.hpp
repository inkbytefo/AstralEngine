#pragma once

#include "astral/core/result.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <string_view>

namespace astral::shader::detail {

struct ProcessResult {
    int32_t exit_code = -1;
    std::string output; // Combined stdout + stderr
};

// Executes an external process directly (never via shell) and captures combined stdout/stderr.
[[nodiscard]] core::Result<ProcessResult> run_process(std::string_view executable,
                                                      std::span<const std::string> args);

} // namespace astral::shader::detail
