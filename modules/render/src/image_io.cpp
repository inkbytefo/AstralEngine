#include "astral/render/image_io.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>

namespace astral::render {

namespace {

constexpr uint8_t kPngSig[8] = {0x89U, 0x50U, 0x4EU, 0x47U, 0x0DU, 0x0AU, 0x1AU, 0x0AU};

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] uint32_t read_be32(const uint8_t* p) noexcept {
    return (static_cast<uint32_t>(p[0]) << 24U) | (static_cast<uint32_t>(p[1]) << 16U) |
           (static_cast<uint32_t>(p[2]) << 8U) | static_cast<uint32_t>(p[3]);
}

void append_be32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
    out.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
    out.push_back(static_cast<uint8_t>(v & 0xFFU));
}

[[nodiscard]] uint32_t crc32_ieee(std::span<const uint8_t> data) noexcept {
    uint32_t crc = 0xFFFFFFFFU;
    for (uint8_t b : data) {
        crc ^= static_cast<uint32_t>(b);
        for (int i = 0; i < 8; ++i) {
            const uint32_t mask = (crc & 1U) != 0U ? 0xEDB88320U : 0U;
            crc = (crc >> 1U) ^ mask;
        }
    }
    return crc ^ 0xFFFFFFFFU;
}

[[nodiscard]] uint32_t adler32(std::span<const uint8_t> data) noexcept {
    constexpr uint32_t kMod = 65521U;
    uint32_t a = 1U;
    uint32_t b = 0U;
    for (uint8_t byte : data) {
        a = (a + byte) % kMod;
        b = (b + a) % kMod;
    }
    return (b << 16U) | a;
}

void write_png_chunk(std::vector<uint8_t>& out, const char type[4],
                     std::span<const uint8_t> payload) {
    append_be32(out, static_cast<uint32_t>(payload.size()));
    const size_t type_offset = out.size();
    out.insert(out.end(), type, type + 4);
    out.insert(out.end(), payload.begin(), payload.end());
    const uint32_t crc =
        crc32_ieee(std::span<const uint8_t>(out.data() + type_offset, out.size() - type_offset));
    append_be32(out, crc);
}

[[nodiscard]] std::vector<uint8_t> zlib_store(std::span<const uint8_t> raw) {
    constexpr size_t kMaxBlock = 65535U;
    std::vector<uint8_t> z;
    z.reserve(raw.size() + (raw.size() / kMaxBlock + 1U) * 5U + 6U);
    z.push_back(0x78U); // CMF: Deflate, 32K window
    z.push_back(0x01U); // FLG: FCHECK valid for 0x7801 (0x7801 % 31 == 0)

    size_t pos = 0U;
    do {
        const size_t chunk = std::min(kMaxBlock, raw.size() - pos);
        const bool last = (pos + chunk) >= raw.size();
        z.push_back(last ? 0x01U : 0x00U);
        const uint16_t len = static_cast<uint16_t>(chunk);
        const uint16_t nlen = static_cast<uint16_t>(~len);
        z.push_back(static_cast<uint8_t>(len & 0xFFU));
        z.push_back(static_cast<uint8_t>((len >> 8U) & 0xFFU));
        z.push_back(static_cast<uint8_t>(nlen & 0xFFU));
        z.push_back(static_cast<uint8_t>((nlen >> 8U) & 0xFFU));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(pos),
                 raw.begin() + static_cast<std::ptrdiff_t>(pos + chunk));
        pos += chunk;
    } while (pos < raw.size());

    append_be32(z, adler32(raw));
    return z;
}

[[nodiscard]] core::Result<std::vector<uint8_t>> zlib_unstore(std::span<const uint8_t> z,
                                                              size_t expected_size) {
    if (z.size() < 6U || (z[0] & 0x0FU) != 8U) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid zlib header");
    }
    const uint16_t hdr = static_cast<uint16_t>((static_cast<uint16_t>(z[0]) << 8U) | z[1]);
    if ((hdr % 31U) != 0U || (z[1] & 0x20U) != 0U) {
        return core::Error::make(core::ErrorCode::ParseError, "Unsupported zlib header flags");
    }
    size_t pos = 2U;
    std::vector<uint8_t> out;
    out.reserve(expected_size);
    bool bfinal = false;
    while (!bfinal) {
        if (pos >= z.size() - 4U) {
            return core::Error::make(core::ErrorCode::ParseError, "Truncated zlib stream");
        }
        const uint8_t bhdr = z[pos++];
        bfinal = (bhdr & 0x01U) != 0U;
        const uint8_t btype = static_cast<uint8_t>((bhdr >> 1U) & 0x03U);
        if (btype != 0U) {
            return core::Error::make(core::ErrorCode::Unsupported,
                                     "Only stored-block PNGs are supported by minimal image_io");
        }
        if (z.size() - 4U - pos < 4U) {
            return core::Error::make(core::ErrorCode::ParseError, "Truncated stored block header");
        }
        const uint16_t len =
            static_cast<uint16_t>(z[pos] | (static_cast<uint16_t>(z[pos + 1U]) << 8U));
        const uint16_t nlen =
            static_cast<uint16_t>(z[pos + 2U] | (static_cast<uint16_t>(z[pos + 3U]) << 8U));
        pos += 4U;
        if (static_cast<uint16_t>(len ^ 0xFFFFU) != nlen || z.size() - 4U - pos < len) {
            return core::Error::make(core::ErrorCode::ParseError, "Corrupt stored block length");
        }
        if (out.size() + len > expected_size) {
            return core::Error::make(core::ErrorCode::ParseError, "Decompressed size overflow");
        }
        out.insert(out.end(), z.begin() + static_cast<std::ptrdiff_t>(pos),
                   z.begin() + static_cast<std::ptrdiff_t>(pos + len));
        pos += len;
    }
    if (z.size() - pos < 4U || read_be32(z.data() + pos) != adler32(out)) {
        return core::Error::make(core::ErrorCode::ParseError, "Zlib Adler-32 checksum mismatch");
    }
    return out;
}

[[nodiscard]] uint8_t paeth(uint8_t a, uint8_t b, uint8_t c) noexcept {
    const int p = static_cast<int>(a) + static_cast<int>(b) - static_cast<int>(c);
    const int pa = std::abs(p - static_cast<int>(a));
    const int pb = std::abs(p - static_cast<int>(b));
    const int pc = std::abs(p - static_cast<int>(c));
    if (pa <= pb && pa <= pc) {
        return a;
    }
    return pb <= pc ? b : c;
}

[[nodiscard]] core::Result<void> unfilter_rgba8(std::span<const uint8_t> scanlines, uint32_t width,
                                                uint32_t height, std::vector<uint8_t>& out) {
    const size_t stride = static_cast<size_t>(width) * 4U;
    if (scanlines.size() != static_cast<size_t>(height) * (stride + 1U)) {
        return core::Error::make(core::ErrorCode::ParseError, "PNG scanline byte count mismatch");
    }
    out.assign(static_cast<size_t>(height) * stride, 0U);
    for (uint32_t y = 0U; y < height; ++y) {
        const uint8_t* src = scanlines.data() + static_cast<size_t>(y) * (stride + 1U);
        const uint8_t filter = src[0];
        const uint8_t* row_in = src + 1U;
        uint8_t* row_out = out.data() + static_cast<size_t>(y) * stride;
        const uint8_t* prev =
            y > 0U ? (out.data() + static_cast<size_t>(y - 1U) * stride) : nullptr;
        for (size_t x = 0U; x < stride; ++x) {
            const uint8_t a = x >= 4U ? row_out[x - 4U] : 0U;
            const uint8_t b = prev ? prev[x] : 0U;
            const uint8_t c = (prev && x >= 4U) ? prev[x - 4U] : 0U;
            switch (filter) {
            case 0U:
                row_out[x] = row_in[x];
                break;
            case 1U:
                row_out[x] = static_cast<uint8_t>(row_in[x] + a);
                break;
            case 2U:
                row_out[x] = static_cast<uint8_t>(row_in[x] + b);
                break;
            case 3U:
                row_out[x] = static_cast<uint8_t>(row_in[x] + ((static_cast<int>(a) + b) / 2));
                break;
            case 4U:
                row_out[x] = static_cast<uint8_t>(row_in[x] + paeth(a, b, c));
                break;
            default:
                return core::Error::make(core::ErrorCode::ParseError, "Unsupported PNG filter");
            }
        }
    }
    return core::Result<void>::success();
}

} // namespace

core::Result<void> write_png(std::string_view path, const ImageRGBA8& image) {
    if (!image.valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid RGBA8 image");
    }
    const size_t stride = static_cast<size_t>(image.width) * 4U;
    std::vector<uint8_t> raw(static_cast<size_t>(image.height) * (stride + 1U));
    for (uint32_t y = 0U; y < image.height; ++y) {
        uint8_t* dst = raw.data() + static_cast<size_t>(y) * (stride + 1U);
        dst[0] = 0U; // Filter None
        std::memcpy(dst + 1U, image.pixels.data() + static_cast<size_t>(y) * stride, stride);
    }

    std::vector<uint8_t> png;
    png.insert(png.end(), std::begin(kPngSig), std::end(kPngSig));

    std::vector<uint8_t> ihdr;
    append_be32(ihdr, image.width);
    append_be32(ihdr, image.height);
    ihdr.push_back(8U); // 8-bit depth
    ihdr.push_back(6U); // RGBA
    ihdr.push_back(0U); // Deflate
    ihdr.push_back(0U); // Adaptive filter
    ihdr.push_back(0U); // Non-interlaced
    write_png_chunk(png, "IHDR", ihdr);

    const std::vector<uint8_t> idat = zlib_store(raw);
    write_png_chunk(png, "IDAT", idat);
    write_png_chunk(png, "IEND", {});

    const auto p = utf8_path(path);
    std::error_code ec;
    if (p.has_parent_path()) {
        std::filesystem::create_directories(p.parent_path(), ec);
    }
    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed to open PNG for write: " + std::string(path));
    }
    ofs.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed while writing PNG: " + std::string(path));
    }
    return core::Result<void>::success();
}

core::Result<ImageRGBA8> read_png(std::string_view path) {
    std::error_code ec;
    const auto p = utf8_path(path);
    if (!std::filesystem::is_regular_file(p, ec)) {
        return core::Error::make(core::ErrorCode::NotFound, "PNG not found: " + std::string(path));
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    const auto sz = ifs ? ifs.tellg() : std::streampos(-1);
    if (sz < 33) {
        return core::Error::make(core::ErrorCode::ParseError, "Invalid/truncated PNG file");
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz) ||
        std::memcmp(bytes.data(), kPngSig, sizeof(kPngSig)) != 0) {
        return core::Error::make(core::ErrorCode::ParseError, "Bad PNG signature");
    }

    uint32_t width = 0U;
    uint32_t height = 0U;
    bool got_ihdr = false;
    bool got_iend = false;
    std::vector<uint8_t> idat;
    size_t pos = sizeof(kPngSig);
    while (pos + 12U <= bytes.size()) {
        const uint32_t len = read_be32(bytes.data() + pos);
        const uint8_t* type = bytes.data() + pos + 4U;
        if (bytes.size() - pos - 12U < len) {
            return core::Error::make(core::ErrorCode::ParseError, "Truncated PNG chunk");
        }
        const uint32_t expected_crc = read_be32(bytes.data() + pos + 8U + len);
        const uint32_t actual_crc =
            crc32_ieee(std::span<const uint8_t>(type, static_cast<size_t>(len) + 4U));
        if (expected_crc != actual_crc) {
            return core::Error::make(core::ErrorCode::ParseError, "PNG chunk CRC mismatch");
        }
        const uint8_t* payload = bytes.data() + pos + 8U;
        if (std::memcmp(type, "IHDR", 4) == 0) {
            if (got_ihdr || len != 13U) {
                return core::Error::make(core::ErrorCode::ParseError, "Invalid/duplicate IHDR");
            }
            width = read_be32(payload);
            height = read_be32(payload + 4U);
            if (width == 0U || height == 0U || width > 16384U || height > 16384U ||
                payload[8] != 8U || payload[9] != 6U || payload[10] != 0U || payload[11] != 0U ||
                payload[12] != 0U) {
                return core::Error::make(core::ErrorCode::Unsupported,
                                         "PNG must be 8-bit non-interlaced RGBA");
            }
            got_ihdr = true;
        } else if (std::memcmp(type, "IDAT", 4) == 0) {
            if (!got_ihdr) {
                return core::Error::make(core::ErrorCode::ParseError, "IDAT before IHDR");
            }
            idat.insert(idat.end(), payload, payload + len);
        } else if (std::memcmp(type, "IEND", 4) == 0) {
            got_iend = true;
            break;
        }
        pos += static_cast<size_t>(len) + 12U;
    }
    if (!got_ihdr || !got_iend || idat.empty()) {
        return core::Error::make(core::ErrorCode::ParseError, "Incomplete PNG chunks");
    }

    const size_t expected_raw =
        static_cast<size_t>(height) * (static_cast<size_t>(width) * 4U + 1U);
    auto raw = zlib_unstore(idat, expected_raw);
    if (!raw) {
        return raw.error();
    }
    ImageRGBA8 img{};
    img.width = width;
    img.height = height;
    if (auto u = unfilter_rgba8(raw.value(), width, height, img.pixels); !u) {
        return u.error();
    }
    return img;
}

core::Result<GoldenCompareResult> compare_images(const ImageRGBA8& actual,
                                                 const ImageRGBA8& expected,
                                                 const GoldenCompareOptions& opts,
                                                 ImageRGBA8* out_diff) {
    if (!actual.valid() || !expected.valid()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid RGBA8 image input");
    }
    if (!std::isfinite(opts.min_psnr_db) || opts.min_psnr_db < 0.0 ||
        !std::isfinite(opts.min_ssim) || opts.min_ssim < 0.0 || opts.min_ssim > 1.0) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid GoldenCompareOptions");
    }
    if (actual.width != expected.width || actual.height != expected.height) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Golden image dimension mismatch");
    }
    const size_t pixel_count = static_cast<size_t>(actual.width) * actual.height;
    if (out_diff) {
        out_diff->width = actual.width;
        out_diff->height = actual.height;
        out_diff->pixels.resize(pixel_count * 4U);
    }

    double sq_err_sum = 0.0;
    double mean_x = 0.0;
    double mean_y = 0.0;
    std::vector<double> lum_x(pixel_count);
    std::vector<double> lum_y(pixel_count);

    GoldenCompareResult res{};
    for (size_t i = 0U; i < pixel_count; ++i) {
        const size_t o = i * 4U;
        uint8_t pix_max = 0U;
        for (size_t c = 0U; c < 4U; ++c) {
            const int d = std::abs(static_cast<int>(actual.pixels[o + c]) -
                                   static_cast<int>(expected.pixels[o + c]));
            sq_err_sum += static_cast<double>(d * d);
            pix_max = std::max(pix_max, static_cast<uint8_t>(d));
        }
        res.max_channel_delta = std::max(res.max_channel_delta, pix_max);
        if (pix_max > opts.max_channel_delta) {
            ++res.mismatched_pixels;
        }
        const double lx = 0.2126 * actual.pixels[o] + 0.7152 * actual.pixels[o + 1U] +
                          0.0722 * actual.pixels[o + 2U];
        const double ly = 0.2126 * expected.pixels[o] + 0.7152 * expected.pixels[o + 1U] +
                          0.0722 * expected.pixels[o + 2U];
        lum_x[i] = lx;
        lum_y[i] = ly;
        mean_x += lx;
        mean_y += ly;
        if (out_diff) {
            const uint8_t amp =
                static_cast<uint8_t>(std::min<int>(255, static_cast<int>(pix_max) * 8));
            out_diff->pixels[o] = amp;
            out_diff->pixels[o + 1U] =
                pix_max > opts.max_channel_delta ? 0U : static_cast<uint8_t>(amp / 2U);
            out_diff->pixels[o + 2U] = 0U;
            out_diff->pixels[o + 3U] = 255U;
        }
    }

    const double n = static_cast<double>(pixel_count);
    mean_x /= n;
    mean_y /= n;
    double var_x = 0.0;
    double var_y = 0.0;
    double cov_xy = 0.0;
    for (size_t i = 0U; i < pixel_count; ++i) {
        const double dx = lum_x[i] - mean_x;
        const double dy = lum_y[i] - mean_y;
        var_x += dx * dx;
        var_y += dy * dy;
        cov_xy += dx * dy;
    }
    var_x /= n;
    var_y /= n;
    cov_xy /= n;

    constexpr double kC1 = (0.01 * 255.0) * (0.01 * 255.0);
    constexpr double kC2 = (0.03 * 255.0) * (0.03 * 255.0);
    res.ssim = ((2.0 * mean_x * mean_y + kC1) * (2.0 * cov_xy + kC2)) /
               ((mean_x * mean_x + mean_y * mean_y + kC1) * (var_x + var_y + kC2));

    const double mse = sq_err_sum / (n * 4.0);
    res.psnr_db = mse <= 1e-12 ? std::numeric_limits<double>::infinity()
                               : 10.0 * std::log10((255.0 * 255.0) / mse);
    res.passed = (res.psnr_db >= opts.min_psnr_db) && (res.ssim >= opts.min_ssim) &&
                 (res.max_channel_delta <= opts.max_channel_delta);
    return res;
}

core::Result<GoldenCompareResult> compare_png_files(std::string_view actual_path,
                                                    std::string_view expected_path,
                                                    std::string_view diff_path,
                                                    const GoldenCompareOptions& opts) {
    auto act = read_png(actual_path);
    if (!act) {
        return act.error();
    }
    auto exp = read_png(expected_path);
    if (!exp) {
        return exp.error();
    }
    ImageRGBA8 diff_img;
    auto cmp =
        compare_images(act.value(), exp.value(), opts, diff_path.empty() ? nullptr : &diff_img);
    if (!cmp) {
        return cmp.error();
    }
    if (!cmp.value().passed && !diff_path.empty()) {
        if (auto w = write_png(diff_path, diff_img); !w) {
            return w.error();
        }
    }
    return cmp;
}

} // namespace astral::render
