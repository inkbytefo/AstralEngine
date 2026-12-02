astral_add_game(
    NAME phase2_lit_cube
    SOURCES
        main.cpp
    DEPS
        Astral::App
)

add_test(
    NAME phase2_lit_cube_headless_smoke
    COMMAND $<TARGET_FILE:phase2_lit_cube>
        --headless
        --gpu
        --width=128
        --height=128
        --max-frames=3
)
set_tests_properties(phase2_lit_cube_headless_smoke PROPERTIES
    LABELS "integration;gpu"
)

if(ASTRAL_ENABLE_AGENT_CONTROL)
    add_test(
        NAME phase2_lit_cube_agent_golden_integration
        COMMAND $<TARGET_FILE:phase2_lit_cube>
            --headless
            --gpu
            --width=160
            --height=160
            --agent-script=${CMAKE_CURRENT_SOURCE_DIR}/test_lit_cube.jsonl
    )
    set_tests_properties(phase2_lit_cube_agent_golden_integration PROPERTIES
        LABELS "integration;gpu;golden"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )
endif()
