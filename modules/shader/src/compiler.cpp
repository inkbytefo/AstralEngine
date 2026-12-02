#include "astral/shader/compiler.hpp"

#include "astral/shader/shader_binary.hpp"

#include "process_runner.hpp"
#include "reflection_parser.hpp"
#include "sha256.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <thread>

#if defined(_WIN32)
#include <process.h>
#else
#include <unistd.h>
#endif

namespace astral::shader {

namespace {

namespace fs = std::filesystem;

constexpr size_t kMinSpirvWords = 5U;

[[nodiscard]] uint64_t current_pid() noexcept {
#if defined(_WIN32)
    return static_cast<uint64_t>(_getpid());
#else
    return static_cast<uint64_t>(::getpid());
#endif
}

[[nodiscard]] fs::path utf8_path(std::string_view s) {
    return fs::path(std::u8string_view(reinterpret_cast<const char8_t*>(s.data()), s.size()));
}

[[nodiscard]] std::string path_to_utf8(const fs::path& p) {
    const std::u8string u8 = p.u8string();
    return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
}

[[nodiscard]] std::string read_env(const char* name) {
#if defined(_WIN32)
    char* val = nullptr;
    size_t len = 0U;
    if (_dupenv_s(&val, &len, name) != 0 || val == nullptr) {
        return {};
    }
    std::string out(val);
    std::free(val);
    return out;
#else
    const char* val = std::getenv(name);
    return val ? std::string(val) : std::string{};
#endif
}

[[nodiscard]] std::string find_executable(std::string_view configured, std::string_view exe_name) {
    std::error_code ec;
    if (!configured.empty() && fs::is_regular_file(utf8_path(configured), ec)) {
        return std::string(configured);
    }
    const std::string sdk = read_env("VULKAN_SDK");
    if (!sdk.empty()) {
        for (const char* sub : {"Bin", "bin"}) {
            const fs::path candidate = utf8_path(sdk) / sub / utf8_path(exe_name);
            if (fs::is_regular_file(candidate, ec)) {
                return path_to_utf8(candidate);
            }
        }
    }
    const std::string path_env = read_env("PATH");
#if defined(_WIN32)
    constexpr char kSep = ';';
#else
    constexpr char kSep = ':';
#endif
    size_t start = 0U;
    while (start <= path_env.size()) {
        const size_t end = path_env.find(kSep, start);
        const std::string_view dir = end == std::string::npos
                                         ? std::string_view(path_env).substr(start)
                                         : std::string_view(path_env).substr(start, end - start);
        if (!dir.empty()) {
            const fs::path candidate = utf8_path(dir) / utf8_path(exe_name);
            if (fs::is_regular_file(candidate, ec)) {
                return path_to_utf8(candidate);
            }
        }
        if (end == std::string::npos) {
            break;
        }
        start = end + 1U;
    }
    return {};
}

[[nodiscard]] core::Result<std::string> read_text_file(const std::string& path) {
    std::error_code ec;
    const fs::path p = utf8_path(path);
    if (!fs::is_regular_file(p, ec)) {
        return core::Error::make(core::ErrorCode::NotFound, "Unable to read file: " + path);
    }
    std::ifstream ifs(p, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::NotFound, "Unable to read file: " + path);
    }
    const auto sz = ifs.tellg();
    if (sz < 0) {
        return core::Error::make(core::ErrorCode::IoError, "Unable to size file: " + path);
    }
    std::string out(static_cast<size_t>(sz), '\0');
    ifs.seekg(0);
    if (sz > 0 && !ifs.read(out.data(), sz)) {
        return core::Error::make(core::ErrorCode::IoError, "Failed reading file: " + path);
    }
    return out;
}

[[nodiscard]] core::Result<std::vector<uint32_t>> read_spirv_file(const fs::path& path) {
    std::ifstream ifs(path, std::ios::binary | std::ios::ate);
    if (!ifs) {
        return core::Error::make(core::ErrorCode::IoError, "Failed to open SPIR-V output");
    }
    const auto sz = ifs.tellg();
    if (sz < static_cast<std::streamoff>(kMinSpirvWords * sizeof(uint32_t)) ||
        (static_cast<uint64_t>(sz) % sizeof(uint32_t)) != 0U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid SPIR-V output size");
    }
    std::vector<uint32_t> words(static_cast<size_t>(sz) / sizeof(uint32_t));
    ifs.seekg(0);
    if (!ifs.read(reinterpret_cast<char*>(words.data()), sz)) {
        return core::Error::make(core::ErrorCode::IoError, "Failed reading SPIR-V output");
    }
    if (words[0] != 0x07230203U) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "Corrupt SPIR-V magic header");
    }
    return words;
}

struct TempDirGuard {
    fs::path path;
    ~TempDirGuard() {
        if (!path.empty()) {
            std::error_code ec;
            fs::remove_all(path, ec);
        }
    }
};

void hash_delimited(detail::Sha256& sha, std::string_view tag, std::string_view value) noexcept {
    sha.update_u32(static_cast<uint32_t>(tag.size()));
    sha.update(tag);
    sha.update_u32(static_cast<uint32_t>(value.size()));
    sha.update(value);
}

[[nodiscard]] core::Result<std::array<uint8_t, 32>>
hash_request_digest(const ShaderCompileRequest& req, const ShaderCompilerConfig& cfg,
                    std::string_view compiler_version,
                    std::span<const std::string> extra_dep_files) {
    detail::Sha256 sha;
    hash_delimited(sha, "ver", "astral.shader.v2");
    hash_delimited(sha, "cc", compiler_version);
    sha.update_u32(static_cast<uint32_t>(req.stage));
    hash_delimited(sha, "ep", req.entry_point);
    sha.update_u32(req.optimize ? 1U : 0U);
    sha.update_u32(req.validate_spirv ? 1U : 0U);
    sha.update_u32(req.enable_debug_info ? 1U : 0U);

    if (!req.source_code.empty()) {
        hash_delimited(sha, "inline", req.source_code);
    } else if (!req.source_path.empty()) {
        auto src = read_text_file(req.source_path);
        if (!src) {
            return src.error();
        }
        hash_delimited(sha, "file_path", req.source_path);
        hash_delimited(sha, "file_body", src.value());
    } else {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "ShaderCompileRequest requires source_path or source_code");
    }

    auto sorted_defines = req.defines;
    std::sort(sorted_defines.begin(), sorted_defines.end(),
              [](const ShaderDefine& a, const ShaderDefine& b) {
                  return a.name < b.name || (a.name == b.name && a.value < b.value);
              });
    for (const auto& def : sorted_defines) {
        hash_delimited(sha, "def_k", def.name);
        hash_delimited(sha, "def_v", def.value);
    }
    for (const auto& inc : cfg.default_include_dirs) {
        hash_delimited(sha, "inc0", inc);
    }
    for (const auto& inc : req.include_dirs) {
        hash_delimited(sha, "inc1", inc);
    }

    std::vector<std::string> sorted_deps(extra_dep_files.begin(), extra_dep_files.end());
    std::sort(sorted_deps.begin(), sorted_deps.end());
    sorted_deps.erase(std::unique(sorted_deps.begin(), sorted_deps.end()), sorted_deps.end());
    for (const auto& dep : sorted_deps) {
        auto content = read_text_file(dep);
        if (!content) {
            return content.error();
        }
        hash_delimited(sha, "dep_p", dep);
        hash_delimited(sha, "dep_b", content.value());
    }
    return sha.finish();
}

[[nodiscard]] std::vector<std::string>
build_slangc_args(const ShaderCompileRequest& req, const ShaderCompilerConfig& cfg,
                  const fs::path& input_path, const fs::path& spv_path, const fs::path& refl_path,
                  const fs::path& dep_path) {
    std::vector<std::string> args = {
        path_to_utf8(input_path),
        "-target",
        "spirv",
        "-profile",
        "spirv_1_6",
        "-entry",
        req.entry_point,
        "-stage",
        stage_name(req.stage),
        "-fvk-use-entrypoint-name",
        req.optimize ? "-O3" : "-O0",
        "-o",
        path_to_utf8(spv_path),
        "-reflection-json",
        path_to_utf8(refl_path),
        "-depfile",
        path_to_utf8(dep_path),
    };
    if (req.enable_debug_info) {
        args.emplace_back("-g2");
    }
    for (const auto& inc : cfg.default_include_dirs) {
        args.emplace_back("-I");
        args.emplace_back(inc);
    }
    for (const auto& inc : req.include_dirs) {
        args.emplace_back("-I");
        args.emplace_back(inc);
    }
    for (const auto& def : req.defines) {
        args.emplace_back("-D" + (def.value.empty() ? def.name : (def.name + "=" + def.value)));
    }
    return args;
}

[[nodiscard]] core::Result<void> invoke_slangc_and_validate(std::string_view slangc_path,
                                                            std::string_view spirv_val_path,
                                                            const std::vector<std::string>& args,
                                                            bool validate_spirv,
                                                            const fs::path& spv_path) {
    auto proc = detail::run_process(slangc_path, args);
    if (!proc) {
        return proc.error();
    }
    if (proc.value().exit_code != 0) {
        return core::Error::make(core::ErrorCode::InvalidArgument,
                                 "slangc failed: " + proc.value().output);
    }
    if (validate_spirv && !spirv_val_path.empty()) {
        const std::vector<std::string> val_args = {"--target-env", "vulkan1.3",
                                                   path_to_utf8(spv_path)};
        auto vres = detail::run_process(spirv_val_path, val_args);
        if (!vres) {
            return vres.error();
        }
        if (vres.value().exit_code != 0) {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "spirv-val failed: " + vres.value().output);
        }
    }
    return core::Result<void>::success();
}

void write_cache_atomic(const fs::path& final_path, const CompiledShader& compiled,
                        uintptr_t instance_id, uint64_t unique_id) {
    std::error_code ec;
    fs::create_directories(final_path.parent_path(), ec);
    const std::string suffix = "." + std::to_string(current_pid()) + "_" +
                               std::to_string(instance_id) + "_" + std::to_string(unique_id) +
                               ".tmp";
    const fs::path tmp_path = utf8_path(path_to_utf8(final_path) + suffix);
    if (!write_shader_binary_file(path_to_utf8(tmp_path), compiled).ok()) {
        fs::remove(tmp_path, ec);
        return;
    }
    fs::rename(tmp_path, final_path, ec);
    if (ec) {
        // Never unlink an active cache file on Windows sharing violation; clean up our temp only.
        fs::remove(tmp_path, ec);
    }
}

[[nodiscard]] bool is_same_file(const fs::path& a, const fs::path& b) noexcept {
    std::error_code ec;
    if (fs::equivalent(a, b, ec) && !ec) {
        return true;
    }
    ec.clear();
    const fs::path ca = fs::weakly_canonical(a, ec);
    const fs::path cb = fs::weakly_canonical(b, ec);
    return !ec && ca == cb;
}

} // namespace

std::string ShaderCompiler::discover_slangc() {
#if defined(_WIN32)
    constexpr std::string_view kExe = "slangc.exe";
#else
    constexpr std::string_view kExe = "slangc";
#endif
#if defined(ASTRAL_SLANGC_PATH)
    constexpr std::string_view kConfigured = ASTRAL_SLANGC_PATH;
#else
    constexpr std::string_view kConfigured = "";
#endif
    return find_executable(kConfigured, kExe);
}

std::string ShaderCompiler::discover_spirv_val() {
#if defined(_WIN32)
    constexpr std::string_view kExe = "spirv-val.exe";
#else
    constexpr std::string_view kExe = "spirv-val";
#endif
#if defined(ASTRAL_SPIRV_VAL_PATH)
    constexpr std::string_view kConfigured = ASTRAL_SPIRV_VAL_PATH;
#else
    constexpr std::string_view kConfigured = "";
#endif
    return find_executable(kConfigured, kExe);
}

ShaderCompiler::ShaderCompiler(ShaderCompilerConfig config)
    : config_(std::move(config)),
      slangc_path_(config_.slangc_path.empty() ? discover_slangc() : config_.slangc_path),
      spirv_val_path_(config_.spirv_val_path.empty() ? discover_spirv_val()
                                                     : config_.spirv_val_path) {
    if (!slangc_path_.empty()) {
        const std::string ver_flag = "-v";
        auto res = detail::run_process(slangc_path_, std::span(&ver_flag, 1U));
        if (res.ok() && res.value().exit_code == 0) {
            compiler_version_ = res.value().output;
            while (!compiler_version_.empty() &&
                   (compiler_version_.back() == '\n' || compiler_version_.back() == '\r')) {
                compiler_version_.pop_back();
            }
        }
    }
}

core::Result<std::string>
ShaderCompiler::compute_cache_key(const ShaderCompileRequest& req,
                                  std::span<const std::string> extra_dep_files) const {
    auto digest = hash_request_digest(req, config_, compiler_version_, extra_dep_files);
    if (!digest) {
        return digest.error();
    }
    return detail::Sha256::to_hex(digest.value());
}

void ShaderCompiler::clear_memory_cache() noexcept {
    std::scoped_lock lock(cache_mutex_);
    mem_cache_.clear();
}

core::Result<CompiledShader> ShaderCompiler::compile(const ShaderCompileRequest& req,
                                                     bool* out_cache_hit) {
    if (out_cache_hit) {
        *out_cache_hit = false;
    }
    if (req.entry_point.empty()) {
        return core::Error::make(core::ErrorCode::InvalidArgument, "entry_point must not be empty");
    }
    auto base_key_res = compute_cache_key(req);
    if (!base_key_res) {
        return base_key_res.error();
    }
    const std::string& base_key = base_key_res.value();

    // Check in-memory and disk caches under cache_mutex_ (prevents Windows read/rename races, B5).
    {
        std::scoped_lock lock(cache_mutex_);
        if (auto it = mem_cache_.find(base_key); it != mem_cache_.end()) {
            auto dep_digest =
                hash_request_digest(req, config_, compiler_version_, it->second.dependencies);
            if (dep_digest.ok() &&
                detail::Sha256::to_hex(dep_digest.value()) == it->second.content_sha256) {
                if (out_cache_hit) {
                    *out_cache_hit = true;
                }
                return it->second;
            }
        }
        if (!config_.cache_dir.empty()) {
            const fs::path cache_path = utf8_path(config_.cache_dir) / (base_key + ".ashaderbin");
            if (auto cached = read_shader_binary_file(path_to_utf8(cache_path)); cached.ok()) {
                auto dep_digest = hash_request_digest(req, config_, compiler_version_,
                                                      cached.value().dependencies);
                if (dep_digest.ok() &&
                    detail::Sha256::to_hex(dep_digest.value()) == cached.value().content_sha256) {
                    if (out_cache_hit) {
                        *out_cache_hit = true;
                    }
                    mem_cache_.insert_or_assign(base_key, cached.value());
                    return cached.value();
                }
            }
        }
    }

    auto compiled = compile_uncached(req, base_key);
    if (!compiled) {
        return compiled.error();
    }
    {
        std::scoped_lock lock(cache_mutex_);
        if (!config_.cache_dir.empty()) {
            const fs::path cache_path = utf8_path(config_.cache_dir) / (base_key + ".ashaderbin");
            write_cache_atomic(cache_path, compiled.value(), reinterpret_cast<uintptr_t>(this),
                               temp_counter_.fetch_add(1U, std::memory_order_relaxed));
        }
        mem_cache_.insert_or_assign(base_key, compiled.value());
    }
    return compiled;
}

core::Result<CompiledShader> ShaderCompiler::compile_uncached(const ShaderCompileRequest& req,
                                                              const std::string& base_key) {
    if (slangc_path_.empty()) {
        return core::Error::make(core::ErrorCode::Unsupported,
                                 "slangc executable not found (install Vulkan SDK 1.4+)");
    }

    const uint64_t uid = temp_counter_.fetch_add(1U, std::memory_order_relaxed);
    const size_t tid = std::hash<std::thread::id>{}(std::this_thread::get_id());
    TempDirGuard tmp{fs::temp_directory_path() / ("astral_slang_" + std::to_string(current_pid()) +
                                                  "_" + base_key.substr(0, 12) + "_" +
                                                  std::to_string(tid) + "_" + std::to_string(uid))};
    std::error_code ec;
    fs::create_directories(tmp.path, ec);
    if (ec) {
        return core::Error::make(core::ErrorCode::IoError, "Failed to create shader temp dir");
    }

    fs::path input_path = utf8_path(req.source_path);
    if (!req.source_code.empty()) {
        input_path = tmp.path / "inline.slang";
        std::ofstream ofs(input_path, std::ios::binary | std::ios::trunc);
        if (!ofs) {
            return core::Error::make(core::ErrorCode::IoError, "Failed to write temp Slang source");
        }
        ofs.write(req.source_code.data(), static_cast<std::streamsize>(req.source_code.size()));
    }

    const fs::path spv_path = tmp.path / "out.spv";
    const fs::path refl_path = tmp.path / "refl.json";
    const fs::path dep_path = tmp.path / "deps.d";
    const std::vector<std::string> args =
        build_slangc_args(req, config_, input_path, spv_path, refl_path, dep_path);
    if (auto r = invoke_slangc_and_validate(slangc_path_, spirv_val_path_, args, req.validate_spirv,
                                            spv_path);
        !r) {
        return r.error();
    }

    auto spirv = read_spirv_file(spv_path);
    if (!spirv) {
        return spirv.error();
    }
    auto refl_txt = read_text_file(path_to_utf8(refl_path));
    if (!refl_txt) {
        return refl_txt.error();
    }
    auto refl = detail::parse_slang_reflection_json(refl_txt.value(), req.stage, req.entry_point);
    if (!refl) {
        return refl.error();
    }
    auto dep_txt = read_text_file(path_to_utf8(dep_path));
    if (!dep_txt) {
        return dep_txt.error();
    }

    CompiledShader out{};
    out.stage = req.stage;
    out.entry_point = req.entry_point;
    out.spirv = std::move(spirv.value());
    out.reflection = std::move(refl.value());
    for (auto& d : detail::parse_depfile(dep_txt.value())) {
        if (req.source_code.empty() || !is_same_file(utf8_path(d), input_path)) {
            out.dependencies.push_back(std::move(d));
        }
    }

    auto final_digest = hash_request_digest(req, config_, compiler_version_, out.dependencies);
    if (!final_digest) {
        return final_digest.error();
    }
    out.content_hash = detail::Sha256::to_u64(final_digest.value());
    out.content_sha256 = detail::Sha256::to_hex(final_digest.value());
    return out;
}

std::vector<core::Result<CompiledShader>>
ShaderCompiler::compile_batch(std::span<const ShaderCompileRequest> reqs, core::JobSystem* jobs) {
    std::vector<core::Result<CompiledShader>> results;
    results.reserve(reqs.size());
    for (size_t i = 0U; i < reqs.size(); ++i) {
        results.emplace_back(core::Error::make(core::ErrorCode::InternalError, "Not started"));
    }
    if (!jobs || reqs.size() <= 1U) {
        for (size_t i = 0U; i < reqs.size(); ++i) {
            results[i] = compile(reqs[i]);
        }
        return results;
    }

    core::JobCounter counter;
    for (size_t i = 0U; i < reqs.size(); ++i) {
        const ShaderCompileRequest* req_ptr = &reqs[i];
        core::Result<CompiledShader>* out_ptr = &results[i];
        jobs->dispatch([this, req_ptr, out_ptr]() { *out_ptr = compile(*req_ptr); }, &counter,
                       core::JobPool::AsyncCompute);
    }
    jobs->wait(counter);
    return results;
}

} // namespace astral::shader
