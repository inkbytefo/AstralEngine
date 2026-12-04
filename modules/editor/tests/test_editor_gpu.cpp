#include "astral/agent_control/protocol.hpp"
#include "astral/agent_control/registry.hpp"
#include "astral/app/app.hpp"
#include "astral/editor/editor_app.hpp"
#include "astral/render/image_io.hpp"

#include <cstdio>
#include <filesystem>
#include <string>
#include <unordered_set>

namespace {

void check(int& failures, bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] test_editor_gpu.cpp:%d: %s\n", line, expr);
        ++failures;
    }
}

#define CHECK(expr) check(failures, (expr), #expr, __LINE__)

struct TempFileGuard {
    std::filesystem::path path;
    ~TempFileGuard() {
        std::error_code ec;
        std::filesystem::remove(path, ec);
    }
};

void analyze_image_variance(const astral::render::ImageRGBA8& img, size_t& out_non_black,
                            size_t& out_unique_rgb) {
    out_non_black = 0U;
    std::unordered_set<uint32_t> colors;
    const size_t n = static_cast<size_t>(img.width) * static_cast<size_t>(img.height);
    for (size_t i = 0U; i < n; ++i) {
        const uint8_t r = img.pixels[i * 4U + 0U];
        const uint8_t g = img.pixels[i * 4U + 1U];
        const uint8_t b = img.pixels[i * 4U + 2U];
        if (r > 8U || g > 8U || b > 8U) {
            ++out_non_black;
        }
        const uint32_t key = (static_cast<uint32_t>(r >> 3U) << 10U) |
                             (static_cast<uint32_t>(g >> 3U) << 5U) |
                             static_cast<uint32_t>(b >> 3U);
        colors.insert(key);
    }
    out_unique_rgb = colors.size();
}

void test_headless_vulkan_editor_render_and_capture(int& failures) {
    TempFileGuard ui_png{std::filesystem::temp_directory_path() / "astral_editor_gpu_ui_test.png"};
    TempFileGuard vp_png{std::filesystem::temp_directory_path() /
                         "astral_editor_gpu_viewport_test.png"};

    astral::app::AppConfig cfg{};
    cfg.title = "EditorGpuTest";
    cfg.headless = true;
    cfg.enable_gpu = true;
    cfg.enable_validation = true;
    cfg.enable_physics = false;
    cfg.enable_audio = false;
    cfg.enable_script = false;
    cfg.width = 640U;
    cfg.height = 360U;

    astral::editor::EditorAppConfig ed_cfg{};
    ed_cfg.viewport_width = 320U;
    ed_cfg.viewport_height = 200U;
    ed_cfg.create_default_scene = true;

    astral::app::App app(cfg);
    astral::editor::EditorApp editor(ed_cfg);
    auto init_r = app.initialize(editor);
    CHECK(init_r.ok());
    CHECK(editor.is_gpu_ready());
    auto* rhi = app.services().rhi();
    CHECK(rhi != nullptr);
    if (!rhi) {
        return;
    }
    CHECK(rhi->capabilities().validation_active);

    // Warm up two frames (including viewport resize sync from ImGui layout).
    CHECK(app.run_frame(1.0 / 60.0));
    CHECK(app.run_frame(1.0 / 60.0));
    CHECK(app.render_error_count() == 0U);
    CHECK(editor.last_imgui_vertex_count() > 0U);
    CHECK(editor.last_imgui_draw_calls() > 0U);
    CHECK(editor.last_rg_snapshot().executed_passes >= 5U);

    // Capture full ImGuiPass (editor shell + live PBR viewport texture) via render.screenshot.
    auto* reg = app.services().agent_registry();
    CHECK(reg != nullptr);
    if (reg) {
        auto capture_pass = [&](std::string pass_name, const std::filesystem::path& out_path) {
            astral::core::JsonValue::Object params;
            params.emplace("pass_name", astral::core::JsonValue(std::move(pass_name)));
            params.emplace("path", astral::core::JsonValue(out_path.string()));
            astral::agent_control::RpcRequest req{};
            req.id = astral::core::JsonValue(static_cast<int64_t>(1));
            req.has_id = true;
            req.method = "render.screenshot";
            req.params = astral::core::JsonValue(std::move(params));
            astral::agent_control::RpcContext ctx{};
            return reg->dispatch(req, ctx);
        };

        auto r1 = capture_pass("ImGuiPass", ui_png.path);
        CHECK(!r1.is_error);
        CHECK(app.render_error_count() == 0U);

        auto ui_img = astral::render::read_png(ui_png.path.string());
        CHECK(ui_img.ok());
        if (ui_img.ok()) {
            CHECK(ui_img.value().width == 640U);
            CHECK(ui_img.value().height == 360U);
            size_t non_black = 0U;
            size_t unique_rgb = 0U;
            analyze_image_variance(ui_img.value(), non_black, unique_rgb);
            CHECK(non_black > 50000U);
            CHECK(unique_rgb > 24U);
        }

        // Also capture the embedded PBR viewport pass directly to verify scene rendering.
        auto r2 = capture_pass("TonemapAndGradePass", vp_png.path);
        CHECK(!r2.is_error);
        CHECK(app.render_error_count() == 0U);

        auto vp_img = astral::render::read_png(vp_png.path.string());
        CHECK(vp_img.ok());
        if (vp_img.ok()) {
            CHECK(vp_img.value().width >= 64U);
            CHECK(vp_img.value().height >= 64U);
            size_t non_black = 0U;
            size_t unique_rgb = 0U;
            analyze_image_variance(vp_img.value(), non_black, unique_rgb);
            CHECK(non_black > 2000U);
            CHECK(unique_rgb > 16U);
        }
    }

    CHECK(rhi->validation_error_count() == 0U);
    CHECK(rhi->validation_warning_count() == 0U);
    app.shutdown();
}

} // namespace

int main() {
    int failures = 0;
    test_headless_vulkan_editor_render_and_capture(failures);
    if (failures > 0) {
        std::fprintf(stderr, "editor_gpu_tests: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("editor_gpu_tests: ALL PASSED\n");
    return 0;
}
