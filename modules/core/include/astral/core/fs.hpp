#pragma once

#include "astral/core/result.hpp"

#include <string_view>

namespace astral::core {

// Atomically moves `src_utf8` onto `dst_utf8` on the same volume, replacing an existing file
// without deleting the destination beforehand (MoveFileExW on Windows, rename(2) on POSIX).
// Both paths must be valid UTF-8 without embedded NUL bytes.
[[nodiscard]] Result<void> atomic_replace_file(std::string_view src_utf8,
                                               std::string_view dst_utf8);

} // namespace astral::core
