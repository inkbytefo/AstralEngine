astral_add_module(
    NAME render
    ALIAS Render
    SOURCES
        src/image_io.cpp
        src/transient_pool.cpp
        src/render_graph_compile.cpp
        src/render_graph.cpp
    PUBLIC_DEPS
        Astral::Core
        Astral::Rhi
        Astral::Shader
)

target_include_directories(astral_render PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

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
