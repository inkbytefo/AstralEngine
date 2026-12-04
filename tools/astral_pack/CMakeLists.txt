add_library(astral_pack_core STATIC
    pack_lib.cpp
)
astral_apply_compiler_flags(astral_pack_core)
target_include_directories(astral_pack_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(astral_pack_core PUBLIC
    astral_cook_core
    Astral::Core
    Astral::Assets
    Astral::Shader
)

astral_add_tool(
    NAME astral_pack
    SOURCES
        main.cpp
    DEPS
        Astral::Core
        Astral::Assets
        Astral::Shader
    EXTRA_LIBS
        astral_pack_core
)

astral_add_test(
    NAME astral_pack_unit_tests
    LABEL unit
    SOURCES
        tests/test_astral_pack.cpp
    DEPS
        Astral::Core
        Astral::Assets
        Astral::Shader
)
target_link_libraries(astral_pack_unit_tests PRIVATE astral_pack_core)
target_compile_definitions(astral_pack_unit_tests PRIVATE
    ASTRAL_ENGINE_SHADERS_DIR="${CMAKE_SOURCE_DIR}/modules/render/shaders"
    ASTRAL_SAMPLE_GAME_EXE="$<TARGET_FILE:phase1_sandbox>"
)
add_dependencies(astral_pack_unit_tests phase1_sandbox)

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_FOUND)
    add_test(
        NAME astral_pack_e2e_integration
        COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/verify_pack_e2e.py"
            --cook-exe "$<TARGET_FILE:astral_cook>"
            --pack-exe "$<TARGET_FILE:astral_pack>"
            --sample-game-exe "$<TARGET_FILE:phase1_sandbox>"
            --engine-shaders-dir "${CMAKE_SOURCE_DIR}/modules/render/shaders"
    )
    set_tests_properties(astral_pack_e2e_integration PROPERTIES
        LABELS "integration"
    )
endif()
