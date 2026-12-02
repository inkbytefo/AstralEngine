astral_add_module(
    NAME agent_control
    ALIAS AgentControl
    SOURCES
        src/protocol.cpp
        src/queue.cpp
        src/registry.cpp
        src/server.cpp
        src/transport_tcp.cpp
        src/world_commands.cpp
    PUBLIC_DEPS
        Astral::Core
        Astral::World
)

if(WIN32)
    target_link_libraries(astral_agent_control PRIVATE ws2_32)
endif()

astral_add_test(
    NAME agent_control_unit_tests
    LABEL unit
    SOURCES
        tests/test_agent_control.cpp
    DEPS
        Astral::AgentControl
)
if(WIN32)
    target_link_libraries(agent_control_unit_tests PRIVATE ws2_32)
endif()
