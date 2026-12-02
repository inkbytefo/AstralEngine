find_program(ASTRAL_SLANGC_EXECUTABLE
    NAMES slangc
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
)
find_program(ASTRAL_SPIRV_VAL_EXECUTABLE
    NAMES spirv-val
    HINTS "$ENV{VULKAN_SDK}/Bin" "$ENV{VULKAN_SDK}/bin"
)

astral_add_module(
    NAME shader
    ALIAS Shader
    SOURCES
        src/sha256.cpp
        src/process_runner.cpp
        src/reflection_parser.cpp
        src/shader_binary.cpp
        src/compiler.cpp
        src/hot_reload.cpp
    PUBLIC_DEPS
        Astral::Core
)

target_include_directories(astral_shader PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

if(ASTRAL_SLANGC_EXECUTABLE)
    target_compile_definitions(astral_shader PRIVATE
        ASTRAL_SLANGC_PATH="${ASTRAL_SLANGC_EXECUTABLE}"
    )
endif()
if(ASTRAL_SPIRV_VAL_EXECUTABLE)
    target_compile_definitions(astral_shader PRIVATE
        ASTRAL_SPIRV_VAL_PATH="${ASTRAL_SPIRV_VAL_EXECUTABLE}"
    )
endif()

astral_add_test(
    NAME shader_unit_tests
    LABEL unit
    SOURCES
        tests/test_shader.cpp
    DEPS
        Astral::Shader
)
