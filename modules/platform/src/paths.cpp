#include "astral/platform/paths.hpp"

#include <SDL3/SDL.h>
#include <memory>
#include <string>
#include <string_view>

namespace astral::platform {

namespace {

[[nodiscard]] std::filesystem::path path_from_utf8(std::string_view utf8) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(utf8.data()), utf8.size()));
}

[[nodiscard]] std::filesystem::path safe_current_path() {
    std::error_code ec;
    auto p = std::filesystem::current_path(ec);
    return ec ? std::filesystem::path{} : p;
}

} // namespace

std::filesystem::path executable_dir() {
    if (const char* base = SDL_GetBasePath()) {
        return path_from_utf8(base);
    }
    return safe_current_path();
}

std::filesystem::path user_data_dir(std::string_view org, std::string_view app) {
    const std::string org_s(org);
    const std::string app_s(app);
    const std::unique_ptr<char, decltype(&SDL_free)> pref(
        SDL_GetPrefPath(org_s.c_str(), app_s.c_str()), &SDL_free);
    if (pref) {
        return path_from_utf8(pref.get());
    }
    return temp_dir() / path_from_utf8(app_s);
}

std::filesystem::path temp_dir() {
    std::error_code ec;
    auto p = std::filesystem::temp_directory_path(ec);
    return ec ? safe_current_path() : p;
}

} // namespace astral::platform
