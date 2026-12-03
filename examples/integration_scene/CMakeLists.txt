astral_add_game(
    NAME integration_scene
    SOURCES
        scene_assets.cpp
        main.cpp
    DEPS
        Astral::App
)

target_compile_definitions(integration_scene PRIVATE
    INTEGRATION_SCENE_FEATURES_DIR="${CMAKE_CURRENT_SOURCE_DIR}/features"
)

add_test(
    NAME integration_scene_headless_smoke
    COMMAND $<TARGET_FILE:integration_scene>
        --headless
        --gpu
        --width=160
        --height=120
        --max-frames=3
)
set_tests_properties(integration_scene_headless_smoke PROPERTIES
    LABELS "integration;gpu"
)

if(ASTRAL_ENABLE_AGENT_CONTROL)
    configure_file(
        "${CMAKE_CURRENT_SOURCE_DIR}/golden/integration_scene_320x240.png"
        "${CMAKE_CURRENT_BINARY_DIR}/golden/integration_scene_320x240.png"
        COPYONLY
    )
    add_test(
        NAME integration_scene_agent_golden
        COMMAND $<TARGET_FILE:integration_scene>
            --headless
            --gpu
            --width=320
            --height=240
            --agent-script=${CMAKE_CURRENT_SOURCE_DIR}/test_integration_scene.jsonl
    )
    set_tests_properties(integration_scene_agent_golden PROPERTIES
        LABELS "integration;gpu;golden"
        WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
    )
endif()
