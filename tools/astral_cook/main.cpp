#include "cook_lib.hpp"

#include <cstdio>
#include <string>
#include <string_view>

namespace {

[[nodiscard]] bool take_arg(int argc, char** argv, int& idx, std::string_view flag,
                            std::string& out) {
    const std::string_view arg(argv[idx]);
    if (arg == flag) {
        if (idx + 1 >= argc || !argv[idx + 1]) {
            return false;
        }
        out = argv[++idx];
        return true;
    }
    if (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=') {
        out = std::string(arg.substr(flag.size() + 1U));
        return true;
    }
    return false;
}

void print_usage() {
    std::printf("Usage: astral_cook --input=<dir> --out=<archive.apak> [options]\n"
                "  --cache-dir=<dir>   Shader/cook incremental cache directory\n"
                "  --catalog=<file>    Write standalone AssetCatalog.json copy\n"
                "  --write-ameta       Generate missing .ameta sidecar files in input dir\n"
                "  --no-shaders        Skip Slang -> SPIR-V precompilation\n"
                "  --no-validate       Skip JSON/SPIR-V validation\n");
}

} // namespace

int main(int argc, char** argv) {
    astral::tools::CookOptions opts{};
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) {
            continue;
        }
        const std::string_view arg(argv[i]);
        if (arg == "--help" || arg == "-h") {
            print_usage();
            return 0;
        }
        if (arg == "--write-ameta") {
            opts.write_ameta = true;
        } else if (arg == "--no-shaders") {
            opts.compile_shaders = false;
        } else if (arg == "--no-validate") {
            opts.validate_assets = false;
        } else if (take_arg(argc, argv, i, "--input", opts.input_dir)) {
            continue;
        } else if (take_arg(argc, argv, i, "--out", opts.output_apak)) {
            continue;
        } else if (take_arg(argc, argv, i, "--cache-dir", opts.cache_dir)) {
            continue;
        } else if (take_arg(argc, argv, i, "--catalog", opts.catalog_out)) {
            continue;
        } else {
            std::fprintf(stderr, "astral_cook: unknown or incomplete flag '%s'\n", argv[i]);
            return 2;
        }
    }

    if (opts.input_dir.empty() || opts.output_apak.empty()) {
        print_usage();
        return 2;
    }

    auto res = astral::tools::cook_assets(opts);
    if (!res) {
        std::fprintf(stderr, "astral_cook: ERROR: %s\n", res.error().message.c_str());
        return 1;
    }
    const auto& r = res.value();
    std::printf("astral_cook: OK sources=%u packed=%u shaders=%u cache_hits=%u bytes=%llu out=%s\n",
                r.source_files, r.packed_entries, r.compiled_shaders, r.shader_cache_hits,
                static_cast<unsigned long long>(r.output_bytes), opts.output_apak.c_str());
    return 0;
}
