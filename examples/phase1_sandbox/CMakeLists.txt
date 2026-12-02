astral_add_game(
    NAME phase1_sandbox
    SOURCES
        main.cpp
    DEPS
        Astral::App
)

add_test(
    NAME phase1_sandbox_headless_smoke
    COMMAND $<TARGET_FILE:phase1_sandbox> --headless --fixed-dt=0.05 --max-frames=5
)
set_tests_properties(phase1_sandbox_headless_smoke PROPERTIES LABELS "integration")

if(ASTRAL_ENABLE_AGENT_CONTROL)
    add_test(
        NAME phase1_sandbox_script_integration
        COMMAND $<TARGET_FILE:phase1_sandbox>
                --headless
                --fixed-dt=0.05
                --agent-script=${CMAKE_CURRENT_SOURCE_DIR}/smoke_script.jsonl
    )
    set_tests_properties(phase1_sandbox_script_integration PROPERTIES LABELS "integration")
endif()
