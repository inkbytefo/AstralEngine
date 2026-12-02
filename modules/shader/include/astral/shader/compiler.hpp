#pragma once

#include "astral/core/job_system.hpp"
#include "astral/core/result.hpp"
#include "astral/shader/types.hpp"

#include <atomic>
#include <mutex>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

namespace astral::shader {

// Slang -> SPIR-V 1.6 compiler with SHA-256 content-addressed disk cache and reflection (ADR-007).
class ShaderCompiler {
public:
    explicit ShaderCompiler(ShaderCompilerConfig config = {});

    [[nodiscard]] static std::string discover_slangc();
    [[nodiscard]] static std::string discover_spirv_val();

    [[nodiscard]] bool is_available() const noexcept { return !slangc_path_.empty(); }
    [[nodiscard]] bool has_validator() const noexcept { return !spirv_val_path_.empty(); }
    [[nodiscard]] const std::string& slangc_path() const noexcept { return slangc_path_; }
    [[nodiscard]] const std::string& compiler_version() const noexcept { return compiler_version_; }

    // Computes deterministic SHA-256 hex digest + 64-bit hash key over source, defines, flags,
    // compiler version, and optional transitive dependency file contents.
    [[nodiscard]] core::Result<std::string>
    compute_cache_key(const ShaderCompileRequest& req,
                      std::span<const std::string> extra_dep_files = {}) const;

    // Compiles a single entry point to SPIR-V 1.6 + reflection. Thread-safe.
    [[nodiscard]] core::Result<CompiledShader> compile(const ShaderCompileRequest& req,
                                                       bool* out_cache_hit = nullptr);

    // Compiles multiple requests in parallel using JobSystem::AsyncCompute (or serial if null).
    [[nodiscard]] std::vector<core::Result<CompiledShader>>
    compile_batch(std::span<const ShaderCompileRequest> reqs, core::JobSystem* jobs = nullptr);

    void clear_memory_cache() noexcept;

private:
    [[nodiscard]] core::Result<CompiledShader> compile_uncached(const ShaderCompileRequest& req,
                                                                const std::string& base_key);

    ShaderCompilerConfig config_;
    std::string slangc_path_;
    std::string spirv_val_path_;
    std::string compiler_version_;
    mutable std::mutex cache_mutex_;
    std::unordered_map<std::string, CompiledShader> mem_cache_;
    mutable std::atomic<uint64_t> temp_counter_{0U};
};

} // namespace astral::shader
