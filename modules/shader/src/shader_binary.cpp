#include "astral/shader/shader_binary.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>

namespace astral::shader {

namespace {

constexpr uint32_t kMaxReflectionBindings = 4096U;
constexpr uint32_t kMaxDependencies = 4096U;
constexpr uint32_t kMaxStringBytes = 64U * 1024U;
constexpr uint32_t kMinSpirvWords = 5U; // 5-word SPIR-V header (20 bytes)
constexpr uint32_t kMaxSpirvWords = 16U * 1024U * 1024U;

[[nodiscard]] std::filesystem::path utf8_path(std::string_view s) {
    return std::filesystem::path(
        std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

struct BinWriter {
    std::vector<uint8_t> buf;

    void write_u8(uint8_t v) { buf.push_back(v); }
    void write_u32(uint32_t v) {
        buf.push_back(static_cast<uint8_t>(v & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 8U) & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 16U) & 0xFFU));
        buf.push_back(static_cast<uint8_t>((v >> 24U) & 0xFFU));
    }
    void write_u64(uint64_t v) {
        write_u32(static_cast<uint32_t>(v & 0xFFFFFFFFULL));
        write_u32(static_cast<uint32_t>((v >> 32U) & 0xFFFFFFFFULL));
    }
    void write_str(std::string_view s) {
        write_u32(static_cast<uint32_t>(s.size()));
        buf.insert(buf.end(), s.begin(), s.end());
    }
};

struct BinReader {
    std::span<const uint8_t> data;
    size_t pos = 0U;

    [[nodiscard]] bool read_u8(uint8_t& out) noexcept {
        if (pos >= data.size()) {
            return false;
        }
        out = data[pos++];
        return true;
    }
    [[nodiscard]] bool read_u32(uint32_t& out) noexcept {
        if (data.size() - pos < 4U) {
            return false;
        }
        out = static_cast<uint32_t>(data[pos]) | (static_cast<uint32_t>(data[pos + 1U]) << 8U) |
              (static_cast<uint32_t>(data[pos + 2U]) << 16U) |
              (static_cast<uint32_t>(data[pos + 3U]) << 24U);
        pos += 4U;
        return true;
    }
    [[nodiscard]] bool read_u64(uint64_t& out) noexcept {
        uint32_t lo = 0U;
        uint32_t hi = 0U;
        if (!read_u32(lo) || !read_u32(hi)) {
            return false;
        }
        out = static_cast<uint64_t>(lo) | (static_cast<uint64_t>(hi) << 32U);
        return true;
    }
    [[nodiscard]] bool read_str(std::string& out) {
        uint32_t len = 0U;
        if (!read_u32(len) || len > kMaxStringBytes || data.size() - pos < len) {
            return false;
        }
        out.assign(reinterpret_cast<const char*>(data.data() + pos), len);
        pos += len;
        return true;
    }
};

} // namespace

std::vector<uint8_t> serialize_shader_binary(const CompiledShader& shader) {
    BinWriter w;
    w.buf.reserve(192U + shader.spirv.size() * sizeof(uint32_t));
    w.write_u32(kShaderBinMagic);
    w.write_u32(kShaderBinVersion);
    w.write_u8(static_cast<uint8_t>(shader.stage));
    w.write_u64(shader.content_hash);
    w.write_str(shader.content_sha256);
    w.write_str(shader.entry_point);

    w.write_u32(shader.reflection.push_constant_bytes);
    w.write_u32(shader.reflection.workgroup_size[0]);
    w.write_u32(shader.reflection.workgroup_size[1]);
    w.write_u32(shader.reflection.workgroup_size[2]);

    w.write_u32(static_cast<uint32_t>(shader.reflection.bindings.size()));
    for (const auto& b : shader.reflection.bindings) {
        w.write_str(b.name);
        w.write_u32(b.set);
        w.write_u32(b.binding);
        w.write_u32(b.count);
        w.write_str(b.kind);
    }

    w.write_u32(static_cast<uint32_t>(shader.dependencies.size()));
    for (const auto& dep : shader.dependencies) {
        w.write_str(dep);
    }

    w.write_u32(static_cast<uint32_t>(shader.spirv.size()));
    for (uint32_t word : shader.spirv) {
        w.write_u32(word);
    }
    return std::move(w.buf);
}

core::Result<CompiledShader> deserialize_shader_binary(std::span<const uint8_t> bytes) {
    BinReader r{bytes, 0U};
    uint32_t magic = 0U;
    uint32_t version = 0U;
    uint8_t stage_raw = 0U;
    if (!r.read_u32(magic) || !r.read_u32(version) || !r.read_u8(stage_raw)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Truncated .ashaderbin header");
    }
    if (magic != kShaderBinMagic || version != kShaderBinVersion || stage_raw > 2U) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Invalid .ashaderbin magic, version, or stage");
    }

    CompiledShader out{};
    out.stage = static_cast<ShaderStage>(stage_raw);
    out.reflection.stage = out.stage;
    if (!r.read_u64(out.content_hash) || !r.read_str(out.content_sha256) ||
        !r.read_str(out.entry_point)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Corrupt .ashaderbin metadata");
    }
    out.reflection.entry_point = out.entry_point;

    if (!r.read_u32(out.reflection.push_constant_bytes) ||
        !r.read_u32(out.reflection.workgroup_size[0]) ||
        !r.read_u32(out.reflection.workgroup_size[1]) ||
        !r.read_u32(out.reflection.workgroup_size[2])) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Corrupt .ashaderbin reflection header");
    }

    uint32_t bind_count = 0U;
    if (!r.read_u32(bind_count) || bind_count > kMaxReflectionBindings) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid binding count");
    }
    out.reflection.bindings.resize(bind_count);
    for (auto& b : out.reflection.bindings) {
        if (!r.read_str(b.name) || !r.read_u32(b.set) || !r.read_u32(b.binding) ||
            !r.read_u32(b.count) || !r.read_str(b.kind)) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Corrupt binding record");
        }
    }

    uint32_t dep_count = 0U;
    if (!r.read_u32(dep_count) || dep_count > kMaxDependencies) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid dependency count");
    }
    out.dependencies.resize(dep_count);
    for (auto& dep : out.dependencies) {
        if (!r.read_str(dep)) {
            return core::Error::make(core::ErrorCode::InvalidArgument, "Corrupt dependency record");
        }
    }

    uint32_t word_count = 0U;
    if (!r.read_u32(word_count) || word_count < kMinSpirvWords || word_count > kMaxSpirvWords ||
        r.data.size() - r.pos < static_cast<size_t>(word_count) * sizeof(uint32_t)) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid SPIR-V payload size");
    }
    out.spirv.resize(word_count);
    for (uint32_t& w : out.spirv) {
        (void)r.read_u32(w);
    }
    if (out.spirv[0] != 0x07230203U || r.pos != r.data.size()) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "Invalid SPIR-V magic word or trailing bytes");
    }
    return out;
}

core::Result<void> write_shader_binary_file(std::string_view path, const CompiledShader& shader) {
    const std::vector<uint8_t> bytes = serialize_shader_binary(shader);
    std::ofstream ofs(utf8_path(path), std::ios::binary | std::ios::trunc);
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed to open .ashaderbin for writing: " + std::string(path));
    }
    ofs.write(reinterpret_cast<const char*>(bytes.data()),
              static_cast<std::streamsize>(bytes.size()));
    if (!ofs) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed while writing .ashaderbin: " + std::string(path));
    }
    return core::Result<void>::success();
}

core::Result<CompiledShader> read_shader_binary_file(std::string_view path) {
    std::error_code ec;
    const auto p = utf8_path(path);
    if (!std::filesystem::is_regular_file(p, ec)) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Shader binary is not a regular file: " + std::string(path));
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::NotFound,
                                 "Failed to open .ashaderbin: " + std::string(path));
    }
    const auto sz = ifs.tellg();
    if (sz <= 0) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Empty .ashaderbin file");
    }
    std::vector<uint8_t> bytes(static_cast<size_t>(sz));
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(bytes.data()), sz)) {
        return core::Error::make(core::ErrorCode::IoError,
                                 "Failed to read .ashaderbin: " + std::string(path));
    }
    return deserialize_shader_binary(bytes);
}

} // namespace astral::shader
