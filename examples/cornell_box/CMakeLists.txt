astral_add_game(
    NAME cornell_box
    SOURCES
        cornell_assets.cpp
        main.cpp
    DEPS
        Astral::App
)

add_test(
    NAME cornell_box_headless_smoke
    COMMAND $<TARGET_FILE:cornell_box>
        --headless
        --gpu
        --width=160
        --height=120
        --max-frames=2
)
set_tests_properties(cornell_box_headless_smoke PROPERTIES
    LABELS "integration;gpu"
)

if(ASTRAL_ENABLE_AGENT_CONTROL)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/golden/cornell_box_320x240.png"
        "${CMAKE_CURRENT_BINARY_DIR}/golden/cornell_box_320x240.png"
        COPYONLY
    )
    add_test(
        NAME cornell_box_agent_golden_integration
        COMMAND $<TARGET_FILE:cornell_box>
            --headless
            --gpu
            --width=320
            --height=240
            --agent-script=${CMAKE_CURRENT_SOURCE_DIR}/test_cornell_box.jsonl
    )
    set_tests_properties(cornell_box_agent_golden_integration PROPERTIES
        LABELS "integration;gpu;golden"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )
endif()

astral_add_test(
    NAME cornell_box_pbr_golden_tests
    LABEL golden
    SOURCES
        cornell_assets.cpp
        tests/test_cornell_golden.cpp
    DEPS
        Astral::App
)
target_include_directories(cornell_box_pbr_golden_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(cornell_box_pbr_golden_tests PRIVATE
    CORNELL_GOLDEN_PNG="${CMAKE_CURRENT_SOURCE_DIR}/golden/cornell_box_320x240.png"
)
set_tests_properties(cornell_box_pbr_golden_tests PROPERTIES
    LABELS "golden;gpu"
)
