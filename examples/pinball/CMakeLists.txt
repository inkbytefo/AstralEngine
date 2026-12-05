astral_add_game(
    NAME pinball
    SOURCES
        pinball_meshes.cpp
        pinball_table.cpp
        pinball_actors.cpp
        pinball_game.cpp
        main.cpp
    DEPS
        Astral::App
)

target_compile_definitions(pinball PRIVATE
    PINBALL_ASSETS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/assets"
)

add_test(
    NAME pinball_headless_smoke
    COMMAND $<TARGET_FILE:pinball>
        --headless
        --gpu
        --width=160
        --height=120
        --max-frames=4
)
set_tests_properties(pinball_headless_smoke PROPERTIES
    LABELS "integration;gpu"
)

if(ASTRAL_ENABLE_AGENT_CONTROL)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/golden/pinball_start_320x240.png"
        "${CMAKE_CURRENT_BINARY_DIR}/golden/pinball_start_320x240.png"
        COPYONLY
    )
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/golden/pinball_action_320x240.png"
        "${CMAKE_CURRENT_BINARY_DIR}/golden/pinball_action_320x240.png"
        COPYONLY
    )
    add_test(
        NAME pinball_agent_playthrough_golden
        COMMAND $<TARGET_FILE:pinball>
            --headless
            --gpu
            --width=320
            --height=240
            --agent-script=${CMAKE_CURRENT_SOURCE_DIR}/test_pinball_playthrough.jsonl
    )
    set_tests_properties(pinball_agent_playthrough_golden PROPERTIES
        LABELS "integration;gpu;golden"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if(Python3_FOUND)
        add_test(
            NAME pinball_standalone_pack_playthrough
            COMMAND "${Python3_EXECUTABLE}"
                "${CMAKE_CURRENT_SOURCE_DIR}/tests/verify_pinball_standalone.py"
                --pack-exe "$<TARGET_FILE:astral_pack>"
                --pinball-exe "$<TARGET_FILE:pinball>"
                --game-assets-dir "${CMAKE_CURRENT_SOURCE_DIR}/assets"
                --engine-shaders-dir "${CMAKE_SOURCE_DIR}/modules/render/shaders"
                --agent-script "${CMAKE_CURRENT_SOURCE_DIR}/test_pinball_playthrough.jsonl"
                --golden-dir "${CMAKE_CURRENT_SOURCE_DIR}/golden"
        )
        set_tests_properties(pinball_standalone_pack_playthrough PROPERTIES
            LABELS "integration;gpu;golden"
        )
    endif()
endif()
