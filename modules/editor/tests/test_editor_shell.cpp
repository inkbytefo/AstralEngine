#include "astral/agent_control/protocol.hpp"
#include "astral/agent_control/registry.hpp"
#include "astral/app/app.hpp"
#include "astral/editor/editor_app.hpp"
#include "astral/world/components.hpp"

#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <limits>
#include <span>
#include <string>

struct ExtremeRangeComponent {
    int32_t wide_i32 = 42;
    uint32_t wide_u32 = 10U;
    int64_t ranged_i64 = 50;
    uint64_t ranged_u64 = 100ULL;
    float nan_float = 1.0f;
};

ASTRAL_REFLECT_STRUCT(
    ExtremeRangeComponent, "ExtremeRangeComponent",
    ASTRAL_FIELD_ATTR(ExtremeRangeComponent, wide_i32, astral::core::FieldAttr::range(-1e20, 1e20)),
    ASTRAL_FIELD_ATTR(ExtremeRangeComponent, wide_u32, astral::core::FieldAttr::range(-50.0, 1e20)),
    ASTRAL_FIELD_ATTR(ExtremeRangeComponent, ranged_i64,
                      astral::core::FieldAttr::range(-100.0, 100.0)),
    ASTRAL_FIELD_ATTR(ExtremeRangeComponent, ranged_u64,
                      astral::core::FieldAttr::range(0.0, 500.0)),
    ASTRAL_FIELD_ATTR(ExtremeRangeComponent, nan_float,
                      astral::core::FieldAttr::range(std::numeric_limits<double>::quiet_NaN(),
                                                     10.0)));

namespace {

void check(int& failures, bool cond, const char* expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "[FAIL] test_editor_shell.cpp:%d: %s\n", line, expr);
        ++failures;
    }
}

#define CHECK(expr) check(failures, (expr), #expr, __LINE__)

struct TempDirGuard {
    std::filesystem::path dir;
    explicit TempDirGuard(std::string_view name) {
        dir = std::filesystem::temp_directory_path() / name;
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
        std::filesystem::create_directories(dir, ec);
    }
    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir, ec);
    }
};

void test_viewport_camera_math(int& failures) {
    astral::editor::ViewportCameraState cam{};
    const auto eye0 = cam.eye_position();
    cam.orbit(0.5f, 0.2f);
    const auto eye1 = cam.eye_position();
    CHECK(astral::math::length(eye1 - eye0) > 0.1f);
    const float dist0 = cam.distance;
    cam.zoom(2.0f);
    CHECK(cam.distance < dist0);
    cam.pan(1.0f, -0.5f);
    const auto rcam = cam.to_render_camera(640U, 360U);
    CHECK(std::isfinite(rcam.position.x) && std::isfinite(rcam.position.y));
    CHECK(std::abs(rcam.aspect - (640.0f / 360.0f)) < 1e-4f);
}

void test_headless_editor_shell_and_rpcs(int& failures) {
    TempDirGuard tmp("astral_editor_shell_unit_test");
    {
        std::ofstream ofs(tmp.dir / "sample_level.json");
        ofs << "{\"version\":1,\"entities\":[]}\n";
    }

    astral::app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = false;
    cfg.enable_audio = false;
    cfg.enable_script = false;
    cfg.width = 960U;
    cfg.height = 540U;

    astral::editor::EditorAppConfig ed_cfg{};
    ed_cfg.project_root = tmp.dir.string();
    ed_cfg.create_default_scene = true;

    astral::app::App app(cfg);
    astral::editor::EditorApp editor(ed_cfg);
    auto init_r = app.initialize(editor);
    CHECK(init_r.ok());
    CHECK(!editor.is_gpu_ready());
    CHECK(editor.session().document_count() == 1U);
    CHECK(editor.session().active_world() != nullptr);
    CHECK(editor.session().active_world()->entity_count() == 3U);
    CHECK(!editor.asset_entries().empty());

    editor.push_console_log(astral::core::LogLevel::Info, "Test", "Hello editor console");
    CHECK(app.run_frame(1.0 / 60.0));
    CHECK(app.run_frame(1.0 / 60.0));
    CHECK(editor.last_imgui_vertex_count() > 0U);
    CHECK(editor.last_imgui_draw_calls() > 0U);
    CHECK(!editor.console_entries().empty());

    // Drive editor.* + editor.ui_state via agent_control CommandRegistry.
    auto* reg = app.services().agent_registry();
    CHECK(reg != nullptr);
    if (reg) {
        CHECK(reg->has_method("editor.spawn_entity"));
        CHECK(reg->has_method("editor.get_inspector_dom"));
        CHECK(reg->has_method("editor.set_property"));
        CHECK(reg->has_method("editor.ui_state"));

        astral::agent_control::RpcContext ctx{};
        auto call_rpc = [&](std::string method,
                            astral::core::JsonValue params =
                                astral::core::JsonValue(astral::core::JsonValue::Object{})) {
            astral::agent_control::RpcRequest req{};
            req.id = astral::core::JsonValue(static_cast<int64_t>(1));
            req.has_id = true;
            req.method = std::move(method);
            req.params = std::move(params);
            return reg->dispatch(req, ctx);
        };

        auto ui_resp = call_rpc("editor.ui_state");
        CHECK(!ui_resp.is_error);
        const auto* verts = ui_resp.result.find("imgui_vertices");
        CHECK(verts != nullptr && verts->is_int() && verts->as_int() > 0);

        astral::core::JsonValue::Object sp;
        sp.emplace("name", astral::core::JsonValue(std::string("AgentSpawned")));
        auto sp_resp = call_rpc("editor.spawn_entity", astral::core::JsonValue(std::move(sp)));
        CHECK(!sp_resp.is_error);
        CHECK(editor.session().active_world()->entity_count() == 4U);

        // Undo via RPC returns count to 3.
        auto undo_resp = call_rpc("editor.undo");
        CHECK(!undo_resp.is_error);
        CHECK(editor.session().active_world()->entity_count() == 3U);

        // PiE Start -> step during fixed update -> Stop restores authoring state.
        auto pie_start = call_rpc("editor.pie_start");
        CHECK(!pie_start.is_error);
        CHECK(editor.session().pie().state() == astral::editor_core::PieState::Playing);
        CHECK(app.run_frame(1.0 / 60.0));
        CHECK(editor.session().pie().step_count() >= 1U);
        auto pie_stop = call_rpc("editor.pie_stop");
        CHECK(!pie_stop.is_error);
        CHECK(editor.session().pie().state() == astral::editor_core::PieState::Edit);
    }

    app.shutdown();
}

void test_multiple_editor_instances_isolated(int& failures) {
    astral::app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = false;
    cfg.enable_audio = false;
    cfg.enable_script = false;

    astral::app::App app1(cfg);
    astral::app::App app2(cfg);
    astral::editor::EditorApp ed1{};
    astral::editor::EditorApp ed2{};
    CHECK(app1.initialize(ed1).ok());
    CHECK(app2.initialize(ed2).ok());
    CHECK(app1.run_frame(1.0 / 60.0));
    CHECK(app2.run_frame(1.0 / 60.0));
    CHECK(ed1.last_imgui_vertex_count() > 0U);
    CHECK(ed2.last_imgui_vertex_count() > 0U);
    app1.shutdown();
    CHECK(app2.run_frame(1.0 / 60.0));
    app2.shutdown();
}

void test_inspector_extreme_bounds_safe(int& failures) {
    astral::app::AppConfig cfg{};
    cfg.headless = true;
    cfg.enable_gpu = false;
    cfg.enable_physics = false;
    cfg.enable_audio = false;
    cfg.enable_script = false;

    astral::app::App app(cfg);
    astral::editor::EditorApp editor{};
    CHECK(app.initialize(editor).ok());
    (void)editor.session().registry().register_reflected<ExtremeRangeComponent>();

    auto* doc = editor.session().active_document();
    CHECK(doc != nullptr);
    if (doc) {
        auto ent = doc->spawn_entity("ExtremeBoundsEntity");
        CHECK(ent.ok());
        if (ent.ok()) {
            CHECK(doc->add_component(ent.value(), "ExtremeRangeComponent").ok());
            const astral::world::Entity e = ent.value();
            doc->select(std::span(&e, 1U));
            CHECK(app.run_frame(1.0 / 60.0));
            CHECK(editor.last_imgui_vertex_count() > 0U);
        }
    }
    app.shutdown();
}

} // namespace

int main() {
    int failures = 0;
    test_viewport_camera_math(failures);
    test_headless_editor_shell_and_rpcs(failures);
    test_multiple_editor_instances_isolated(failures);
    test_inspector_extreme_bounds_safe(failures);
    if (failures > 0) {
        std::fprintf(stderr, "editor_unit_tests: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("editor_unit_tests: ALL PASSED\n");
    return 0;
}
