astral_add_module(
    NAME render
    ALIAS Render
    SOURCES
        src/image_io.cpp
        src/transient_pool.cpp
        src/render_graph_compile.cpp
        src/render_graph.cpp
        src/render_scene.cpp
        src/pbr_pipelines.cpp
        src/pbr_ibl.cpp
        src/pbr_shadows.cpp
        src/pbr_passes.cpp
        src/pbr_renderer.cpp
    PUBLIC_DEPS
        Astral::Core
        Astral::Rhi
        Astral::Shader
)

target_include_directories(astral_render PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_definitions(astral_render PRIVATE
    ASTRAL_RENDER_SHADER_DIR="${CMAKE_CURRENT_SOURCE_DIR}/shaders"
)

astral_add_test(
    NAME render_unit_tests
    LABEL unit
    SOURCES
        tests/test_render_graph.cpp
    DEPS
        Astral::Render
)

astral_add_test(
    NAME render_gpu_golden_tests
    LABEL gpu
    SOURCES
        tests/test_render_gpu_golden.cpp
    DEPS
        Astral::Render
)

astral_add_test(
    NAME render_pbr_gpu_tests
    LABEL gpu
    SOURCES
        tests/test_render_pbr_gpu.cpp
    DEPS
        Astral::Render
)
