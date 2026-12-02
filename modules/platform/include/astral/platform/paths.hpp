#pragma once

#include <filesystem>
#include <string_view>

namespace astral::platform {

[[nodiscard]] std::filesystem::path executable_dir();
[[nodiscard]] std::filesystem::path user_data_dir(std::string_view org, std::string_view app);
[[nodiscard]] std::filesystem::path temp_dir();

} // namespace astral::platform
