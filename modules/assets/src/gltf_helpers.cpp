#include "gltf_helpers.hpp"

#include "astral/assets/vfs.hpp"

#include <cmath>

namespace astral::assets::detail {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] int hex_digit(char ch) noexcept {
    if (ch >= '0' && ch <= '9') {
        return ch - '0';
    }
    if (ch >= 'a' && ch <= 'f') {
        return 10 + (ch - 'a');
    }
    if (ch >= 'A' && ch <= 'F') {
        return 10 + (ch - 'A');
    }
    return -1;
}

[[nodiscard]] std::string decode_percent_uri(std::string_view uri) {
    std::string out;
    out.reserve(uri.size());
    for (size_t i = 0U; i < uri.size(); ++i) {
        if (uri[i] == '%' && i + 2U < uri.size()) {
            const int hi = hex_digit(uri[i + 1U]);
            const int lo = hex_digit(uri[i + 2U]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2U;
                continue;
            }
        }
        out.push_back(uri[i]);
    }
    return out;
}

} // namespace

fs::path gltf_utf8_path(std::string_view s) {
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

std::string gltf_path_to_utf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

bool gltf_path_within_root(const fs::path& canon_root, const fs::path& canon_candidate) {
    auto it_r = canon_root.begin();
    auto it_c = canon_candidate.begin();
    for (; it_r != canon_root.end(); ++it_r, ++it_c) {
        if (it_c == canon_candidate.end() || *it_r != *it_c) {
            return false;
        }
    }
    return it_c != canon_candidate.end();
}

core::Result<fs::path> gltf_resolve_sandboxed_uri(const fs::path& base_dir,
                                                  std::string_view raw_uri) {
    if (base_dir.empty() || raw_uri.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "External glTF URI forbidden");
    }
    const std::string decoded = decode_percent_uri(raw_uri);
    if (decoded.empty() || decoded[0] == '/' || decoded[0] == '\\') {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Absolute glTF URI rejected: " + std::string(raw_uri));
    }
    auto norm = Vfs::normalize_virtual_path(decoded);
    if (!norm || norm.value().empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Unsafe glTF URI rejected: " + std::string(raw_uri));
    }
    std::error_code ec;
    const fs::path candidate = base_dir / gltf_utf8_path(norm.value());
    if (fs::is_symlink(candidate, ec) || !fs::is_regular_file(candidate, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "glTF external resource missing or symlink: " + norm.value());
    }
    const fs::path canon_root = fs::canonical(base_dir, ec);
    const fs::path canon_file = fs::canonical(candidate, ec);
    if (ec || !gltf_path_within_root(canon_root, canon_file)) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "glTF URI escapes base directory: " + std::string(raw_uri));
    }
    return canon_file;
}

core::Result<std::vector<uint8_t>> gltf_decode_base64(std::string_view b64) {
    std::vector<uint8_t> out;
    out.reserve((b64.size() * 3U) / 4U);
    uint32_t acc = 0U;
    int bits = 0;
    for (char ch : b64) {
        if (ch == '=' || ch == '\r' || ch == '\n' || ch == ' ' || ch == '\t') {
            continue;
        }
        int v = -1;
        if (ch >= 'A' && ch <= 'Z') {
            v = ch - 'A';
        } else if (ch >= 'a' && ch <= 'z') {
            v = 26 + (ch - 'a');
        } else if (ch >= '0' && ch <= '9') {
            v = 52 + (ch - '0');
        } else if (ch == '+') {
            v = 62;
        } else if (ch == '/') {
            v = 63;
        } else {
            return core::Error::make(core::ErrorCode::ParseError, "Invalid base64 data URI");
        }
        acc = (acc << 6U) | static_cast<uint32_t>(v);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<uint8_t>((acc >> bits) & 0xFFU));
        }
    }
    return out;
}

math::Transform gltf_decompose_trs_matrix(const float m[16]) noexcept {
    math::Transform tr{};
    tr.position = {m[12], m[13], m[14]};
    math::Vec3 c0{m[0], m[1], m[2]};
    math::Vec3 c1{m[4], m[5], m[6]};
    math::Vec3 c2{m[8], m[9], m[10]};
    float sx = math::length(c0);
    const float sy = math::length(c1);
    const float sz = math::length(c2);
    if (math::dot(math::cross(c0, c1), c2) < 0.0f) {
        sx = -sx;
    }
    tr.scale = {sx, sy, sz};
    if (std::abs(sx) > 1e-7f) {
        c0 = c0 / sx;
    }
    if (std::abs(sy) > 1e-7f) {
        c1 = c1 / sy;
    }
    if (std::abs(sz) > 1e-7f) {
        c2 = c2 / sz;
    }
    const float m00 = c0.x;
    const float m10 = c0.y;
    const float m20 = c0.z;
    const float m01 = c1.x;
    const float m11 = c1.y;
    const float m21 = c1.z;
    const float m02 = c2.x;
    const float m12 = c2.y;
    const float m22 = c2.z;
    const float trace = m00 + m11 + m22;
    math::Quat q = math::Quat::identity();
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        q = {(m21 - m12) / s, (m02 - m20) / s, (m10 - m01) / s, 0.25f * s};
    } else if (m00 > m11 && m00 > m22) {
        const float s = std::sqrt(1.0f + m00 - m11 - m22) * 2.0f;
        q = {0.25f * s, (m01 + m10) / s, (m02 + m20) / s, (m21 - m12) / s};
    } else if (m11 > m22) {
        const float s = std::sqrt(1.0f + m11 - m00 - m22) * 2.0f;
        q = {(m01 + m10) / s, 0.25f * s, (m12 + m21) / s, (m02 - m20) / s};
    } else {
        const float s = std::sqrt(1.0f + m22 - m00 - m11) * 2.0f;
        q = {(m02 + m20) / s, (m12 + m21) / s, 0.25f * s, (m10 - m01) / s};
    }
    tr.rotation = q.normalized();
    return tr;
}

} // namespace astral::assets::detail
