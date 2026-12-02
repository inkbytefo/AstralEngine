#include "astral/app/app.hpp"

#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>

namespace astral::app {

namespace {

[[nodiscard]] bool parse_u32(std::string_view sv, uint32_t& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    uint32_t val = 0U;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size()) {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] bool parse_double_val(std::string_view sv, double& out) noexcept {
    if (sv.empty()) {
        return false;
    }
    double val = 0.0;
    const auto [ptr, ec] = std::from_chars(sv.data(), sv.data() + sv.size(), val);
    if (ec != std::errc{} || ptr != sv.data() + sv.size() || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

[[nodiscard]] bool take_value(int argc, const char* const* argv, int& idx, std::string_view flag,
                              std::string_view& out_val) noexcept {
    const std::string_view arg(argv[idx]);
    if (arg == flag) {
        if (idx + 1 >= argc || !argv[idx + 1]) {
            return false;
        }
        out_val = std::string_view(argv[++idx]);
        return true;
    }
    if (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=') {
        out_val = arg.substr(flag.size() + 1U);
        return true;
    }
    return false;
}

[[nodiscard]] bool matches_flag(std::string_view arg, std::string_view flag) noexcept {
    return arg == flag ||
           (arg.size() > flag.size() && arg.starts_with(flag) && arg[flag.size()] == '=');
}

} // namespace

core::Result<void> parse_cli_args(int argc, const char* const* argv, AppConfig& config) {
    if (argc <= 1 || !argv) {
        return core::Result<void>::success();
    }
    for (int i = 1; i < argc; ++i) {
        if (!argv[i]) {
            continue;
        }
        const std::string_view arg(argv[i]);
        std::string_view val;

        if (arg == "--headless") {
            config.headless = true;
        } else if (arg == "--gpu") {
            config.enable_gpu = true;
        } else if (arg == "--no-validation") {
            config.enable_validation = false;
        } else if (arg == "--mcp-stdio") {
            config.enable_mcp_stdio = true;
        } else if (matches_flag(arg, "--mcp-port")) {
            uint32_t port = 0U;
            if (!take_value(argc, argv, i, "--mcp-port", val) || !parse_u32(val, port) ||
                port > std::numeric_limits<uint16_t>::max()) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Invalid --mcp-port value (expected 0..65535)");
            }
            config.enable_mcp_tcp = true;
            config.mcp_port = static_cast<uint16_t>(port);
        } else if (matches_flag(arg, "--agent-script")) {
            if (!take_value(argc, argv, i, "--agent-script", val) || val.empty()) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "--agent-script requires a file path");
            }
            config.agent_script_path = std::string(val);
        } else if (matches_flag(arg, "--max-frames")) {
            uint32_t frames = 0U;
            if (!take_value(argc, argv, i, "--max-frames", val) || !parse_u32(val, frames)) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Invalid --max-frames value");
            }
            config.max_frames = frames;
        } else if (matches_flag(arg, "--fixed-dt")) {
            double fdt = 0.0;
            if (!take_value(argc, argv, i, "--fixed-dt", val) || !parse_double_val(val, fdt) ||
                fdt <= 0.0 || fdt > 1.0) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Invalid --fixed-dt value (expected 0 < dt <= 1.0)");
            }
            config.fixed_dt = fdt;
        } else if (matches_flag(arg, "--width")) {
            uint32_t w = 0U;
            if (!take_value(argc, argv, i, "--width", val) || !parse_u32(val, w) || w == 0U) {
                return core::Error::make(core::ErrorCode::InvalidArgument, "Invalid --width value");
            }
            config.width = w;
        } else if (matches_flag(arg, "--height")) {
            uint32_t h = 0U;
            if (!take_value(argc, argv, i, "--height", val) || !parse_u32(val, h) || h == 0U) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "Invalid --height value");
            }
            config.height = h;
        } else if (matches_flag(arg, "--title")) {
            if (!take_value(argc, argv, i, "--title", val)) {
                return core::Error::make(core::ErrorCode::InvalidArgument,
                                         "--title requires a string value");
            }
            config.title = std::string(val);
        } else {
            return core::Error::make(core::ErrorCode::InvalidArgument,
                                     "Unknown CLI flag: " + std::string(arg));
        }
    }
    return core::Result<void>::success();
}

} // namespace astral::app
