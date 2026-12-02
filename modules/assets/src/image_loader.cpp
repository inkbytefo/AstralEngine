#include "astral/assets/importers.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Weverything"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wconversion"
#pragma GCC diagnostic ignored "-Wsign-conversion"
#elif defined(_MSC_VER)
#pragma warning(push, 0)
#endif

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD
#include <stb_image.h>

#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#elif defined(_MSC_VER)
#pragma warning(pop)
#endif

namespace astral::assets {

namespace {

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

} // namespace

core::Result<TextureData> load_image_from_memory(std::span<const uint8_t> bytes,
                                                 std::string_view name, bool force_hdr, bool srgb) {
    if (bytes.empty() || bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max())) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid image byte buffer");
    }
    const int len = static_cast<int>(bytes.size());
    const bool is_hdr = force_hdr || (stbi_is_hdr_from_memory(bytes.data(), len) != 0);

    int w = 0;
    int h = 0;
    int comp = 0;
    TextureData out{};
    out.name = std::string(name);

    if (is_hdr) {
        float* pixels = stbi_loadf_from_memory(bytes.data(), len, &w, &h, &comp, 4);
        if (!pixels || w <= 0 || h <= 0) {
            if (pixels) {
                stbi_image_free(pixels);
            }
            return core::Error::make(core::ErrorCode::ParseError,
                                     std::string("stb_image HDR decode failed: ") +
                                         (stbi_failure_reason() ? stbi_failure_reason() : ""));
        }
        out.width = static_cast<uint32_t>(w);
        out.height = static_cast<uint32_t>(h);
        out.format = TexturePixelFormat::RGBA32Sfloat;
        const size_t total_bytes = static_cast<size_t>(out.width) * out.height * 4U * sizeof(float);
        out.bytes.resize(total_bytes);
        std::memcpy(out.bytes.data(), pixels, total_bytes);
        stbi_image_free(pixels);
        return out;
    }

    stbi_uc* pixels = stbi_load_from_memory(bytes.data(), len, &w, &h, &comp, 4);
    if (!pixels || w <= 0 || h <= 0) {
        if (pixels) {
            stbi_image_free(pixels);
        }
        return core::Error::make(core::ErrorCode::ParseError,
                                 std::string("stb_image LDR decode failed: ") +
                                     (stbi_failure_reason() ? stbi_failure_reason() : ""));
    }
    out.width = static_cast<uint32_t>(w);
    out.height = static_cast<uint32_t>(h);
    out.format = srgb ? TexturePixelFormat::RGBA8Srgb : TexturePixelFormat::RGBA8Unorm;
    const size_t total_bytes = static_cast<size_t>(out.width) * out.height * 4U;
    out.bytes.resize(total_bytes);
    std::memcpy(out.bytes.data(), pixels, total_bytes);
    stbi_image_free(pixels);
    return out;
}

core::Result<TextureData> load_image_from_file(std::string_view path, bool force_hdr, bool srgb) {
    std::error_code ec;
    const auto p = utf8_path(path);
    if (!std::filesystem::is_regular_file(p, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Image file not found: " + std::string(path));
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    const auto sz = ifs ? ifs.tellg() : std::streampos(-1);
    if (sz <= 0) {
        return core::Error::make(core::ErrorCode::ParseError, "Empty image file");
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return core::Error::make(core::ErrorCode::IoError, "Failed reading image file");
    }
    return load_image_from_memory(bytes, path, force_hdr, srgb);
}

} // namespace astral::assets
