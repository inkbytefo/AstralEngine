#include "astral/core/fs.hpp"

#include <limits>
#include <string>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>
#include <cstring>
#endif

namespace astral::core {

namespace {

[[nodiscard]] bool has_embedded_nul(std::string_view sv) noexcept {
    return sv.find('\0') != std::string_view::npos;
}

#ifdef _WIN32
[[nodiscard]] Result<std::wstring> utf8_to_wide(std::string_view sv) {
    if (sv.empty() || has_embedded_nul(sv) ||
        sv.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return Error::make(ErrorCode::InvalidArgument, "Invalid UTF-8 filesystem path");
    }
    const int src_len = static_cast<int>(sv.size());
    const int needed =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sv.data(), src_len, nullptr, 0);
    if (needed <= 0) {
        return Error::make(ErrorCode::InvalidArgument, "Malformed UTF-8 filesystem path");
    }
    std::wstring out(static_cast<size_t>(needed), L'\0');
    const int written =
        MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, sv.data(), src_len, out.data(), needed);
    if (written != needed) {
        return Error::make(ErrorCode::IoError, "UTF-8 to UTF-16 path conversion failed");
    }
    return out;
}
#endif

} // namespace

Result<void> atomic_replace_file(std::string_view src_utf8, std::string_view dst_utf8) {
    if (src_utf8.empty() || dst_utf8.empty() || has_embedded_nul(src_utf8) ||
        has_embedded_nul(dst_utf8)) {
        return Error::make(ErrorCode::InvalidArgument,
                           "atomic_replace_file requires valid non-empty UTF-8 paths");
    }
#ifdef _WIN32
    auto src_w = utf8_to_wide(src_utf8);
    if (!src_w) {
        return src_w.error();
    }
    auto dst_w = utf8_to_wide(dst_utf8);
    if (!dst_w) {
        return dst_w.error();
    }
    if (MoveFileExW(src_w.value().c_str(), dst_w.value().c_str(), MOVEFILE_REPLACE_EXISTING) == 0) {
        const DWORD err = GetLastError();
        return Error::make(ErrorCode::IoError,
                           "MoveFileExW atomic replace failed (win32=" + std::to_string(err) +
                               "): " + std::string(dst_utf8));
    }
    return Result<void>::success();
#else
    const std::string src_s(src_utf8);
    const std::string dst_s(dst_utf8);
    if (::rename(src_s.c_str(), dst_s.c_str()) != 0) {
        const int err = errno;
        return Error::make(ErrorCode::IoError, "POSIX rename atomic replace failed (" +
                                                   std::string(std::strerror(err)) + "): " + dst_s);
    }
    return Result<void>::success();
#endif
}

} // namespace astral::core
