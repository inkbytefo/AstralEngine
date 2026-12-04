astral_fetch_imgui()

astral_add_module(
    NAME editor
    ALIAS Editor
    SOURCES
        src/imgui_rhi_renderer.cpp
        src/imgui_input_bridge.cpp
        src/editor_scene_sync.cpp
        src/panel_viewport.cpp
        src/panel_hierarchy.cpp
        src/panel_inspector.cpp
        src/panel_diagnostics.cpp
        src/editor_app.cpp
    PUBLIC_DEPS
        Astral::App
        Astral::EditorCore
    PRIVATE_DEPS
        Astral::Shader
        Astral::AgentControl
    PRIVATE_VENDOR_DEPS
        imgui
)

target_compile_definitions(astral_editor PRIVATE
    ASTRAL_EDITOR_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
)

# Standalone isolated desktop/headless editor binary (NOT registered as a game target so
# guardrail_editor_isolation continues to forbid editor/ImGui in all games & tools — ADR-013).
add_executable(astral_editor_app
    src/main.cpp
)
astral_apply_compiler_flags(astral_editor_app)
target_link_libraries(astral_editor_app PRIVATE Astral::Editor)

astral_add_test(
    NAME editor_unit_tests
    LABEL unit
    SOURCES
        tests/test_editor_shell.cpp
    DEPS
        Astral::Editor
)

astral_add_test(
    NAME editor_gpu_tests
    LABEL gpu
    SOURCES
        tests/test_editor_gpu.cpp
    DEPS
        Astral::Editor
)
