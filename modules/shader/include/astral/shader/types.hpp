#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace astral::shader {

enum class ShaderStage : uint8_t {
    Vertex = 0,
    Fragment = 1,
    Compute = 2,
};

[[nodiscard]] constexpr const char* stage_name(ShaderStage stage) noexcept {
    switch (stage) {
    case ShaderStage::Vertex:
        return "vertex";
    case ShaderStage::Fragment:
        return "fragment";
    case ShaderStage::Compute:
        return "compute";
    }
    return "vertex";
}

struct ShaderDefine {
    std::string name;
    std::string value;
};

struct ShaderBindingReflection {
    std::string name;
    uint32_t set = 0U;
    uint32_t binding = 0U;
    uint32_t count = 1U; // 0 indicates unbounded bindless array
    std::string kind;    // e.g. "texture2D", "storageBuffer", "sampler", "uniformBuffer"
};

struct ShaderReflection {
    ShaderStage stage = ShaderStage::Vertex;
    std::string entry_point;
    uint32_t push_constant_bytes = 0U;
    std::array<uint32_t, 3> workgroup_size{0U, 0U, 0U};
    std::vector<ShaderBindingReflection> bindings;
};

struct CompiledShader {
    ShaderStage stage = ShaderStage::Vertex;
    std::string entry_point;
    uint64_t content_hash = 0U;
    std::string content_sha256; // Full 64-char hex SHA-256 digest (ADR-007)
    std::vector<uint32_t> spirv;
    ShaderReflection reflection;
    std::vector<std::string> dependencies;
};

struct ShaderCompileRequest {
    std::string source_path; // Path on disk (preferred); optional if source_code is set
    std::string source_code; // Optional inline Slang source; overrides file read if non-empty
    std::string entry_point; // Entry-point function name (e.g. "vs_main", "fs_main", "cs_main")
    ShaderStage stage = ShaderStage::Vertex;
    std::vector<std::string> include_dirs;
    std::vector<ShaderDefine> defines;
    bool optimize = false;
    bool validate_spirv = true;
    bool enable_debug_info = false;
};

struct ShaderCompilerConfig {
    std::string slangc_path;    // Empty = auto-discover from Vulkan SDK / PATH / build config
    std::string spirv_val_path; // Empty = auto-discover from Vulkan SDK / PATH / build config
    std::string cache_dir; // Empty = in-memory cache only; non-empty = content-addressed disk cache
    std::vector<std::string> default_include_dirs;
};

} // namespace astral::shader
