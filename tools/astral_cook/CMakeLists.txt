add_library(astral_cook_core STATIC
    cook_lib.cpp
)
astral_apply_compiler_flags(astral_cook_core)
target_include_directories(astral_cook_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(astral_cook_core PUBLIC
    Astral::Core
    Astral::Assets
    Astral::Shader
)

astral_add_tool(
    NAME astral_cook
    SOURCES
        main.cpp
    DEPS
        Astral::Core
        Astral::Assets
        Astral::Shader
    EXTRA_LIBS
        astral_cook_core
)

astral_add_test(
    NAME astral_cook_unit_tests
    LABEL unit
    SOURCES
        tests/test_astral_cook.cpp
    DEPS
        Astral::Core
        Astral::Assets
        Astral::Shader
)
target_link_libraries(astral_cook_unit_tests PRIVATE astral_cook_core)
target_compile_definitions(astral_cook_unit_tests PRIVATE
    ASTRAL_ENGINE_SHADERS_DIR="${CMAKE_SOURCE_DIR}/modules/render/shaders"
)
