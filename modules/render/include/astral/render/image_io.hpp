#pragma once

#include "astral/core/result.hpp"

#include <cstdint>
#include <string_view>
#include <vector>

namespace astral::render {

// Tightly packed top-down RGBA8 image buffer.
struct ImageRGBA8 {
    uint32_t width = 0U;
    uint32_t height = 0U;
    std::vector<uint8_t> pixels; // width * height * 4 bytes

    [[nodiscard]] bool valid() const noexcept {
        return width > 0U && height > 0U &&
               pixels.size() == static_cast<size_t>(width) * static_cast<size_t>(height) * 4U;
    }
};

struct GoldenCompareOptions {
    double min_psnr_db = 38.0;
    double min_ssim = 0.99;
    uint8_t max_channel_delta = 4U;
};

struct GoldenCompareResult {
    bool passed = false;
    double psnr_db = 0.0;
    double ssim = 0.0;
    uint8_t max_channel_delta = 0U;
    uint64_t mismatched_pixels = 0U;
};

// Deterministic RFC-2083 RGBA8 PNG encoder/decoder (zero external dependencies).
[[nodiscard]] core::Result<void> write_png(std::string_view path, const ImageRGBA8& image);
[[nodiscard]] core::Result<ImageRGBA8> read_png(std::string_view path);

// Computes PSNR, global luminance SSIM, max channel delta, and optional amplified visual diff.
[[nodiscard]] core::Result<GoldenCompareResult>
compare_images(const ImageRGBA8& actual, const ImageRGBA8& expected,
               const GoldenCompareOptions& opts = {}, ImageRGBA8* out_diff = nullptr);

[[nodiscard]] core::Result<GoldenCompareResult>
compare_png_files(std::string_view actual_path, std::string_view expected_path,
                  std::string_view diff_path = {}, const GoldenCompareOptions& opts = {});

} // namespace astral::render
