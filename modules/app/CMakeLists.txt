option(ASTRAL_ENABLE_AGENT_CONTROL "Enable built-in agent_control MCP/JSON-RPC surface in app" ON)

set(_app_sources
    src/app.cpp
    src/app_gpu.cpp
    src/app_physics_bridge.cpp
    src/app_audio_bridge.cpp
    src/app_script_bridge.cpp
    src/cli.cpp
    src/asset_render_bridge.cpp
)
set(_app_public_deps
    Astral::Core
    Astral::Platform
    Astral::Rhi
    Astral::Shader
    Astral::Assets
    Astral::Physics
    Astral::Audio
    Astral::Render
    Astral::World
    Astral::Script
)
set(_app_private_deps "")

if(ASTRAL_ENABLE_AGENT_CONTROL)
    list(APPEND _app_sources src/app_rpc.cpp src/app_render_rpc.cpp src/app_sim_rpc.cpp)
    list(APPEND _app_private_deps Astral::AgentControl)
endif()

astral_add_module(
    NAME app
    ALIAS App
    SOURCES ${_app_sources}
    PUBLIC_DEPS ${_app_public_deps}
    PRIVATE_DEPS ${_app_private_deps}
)

if(ASTRAL_ENABLE_AGENT_CONTROL)
    target_compile_definitions(astral_app PRIVATE ASTRAL_ENABLE_AGENT_CONTROL=1)
else()
    target_compile_definitions(astral_app PRIVATE ASTRAL_ENABLE_AGENT_CONTROL=0)
endif()

astral_add_test(
    NAME app_unit_tests
    LABEL unit
    SOURCES
        tests/test_app.cpp
    DEPS
        Astral::App
)
if(ASTRAL_ENABLE_AGENT_CONTROL)
    target_compile_definitions(app_unit_tests PRIVATE ASTRAL_ENABLE_AGENT_CONTROL=1)
else()
    target_compile_definitions(app_unit_tests PRIVATE ASTRAL_ENABLE_AGENT_CONTROL=0)
endif()

astral_add_test(
    NAME app_bridges_unit_tests
    LABEL unit
    SOURCES
        tests/test_app_bridges.cpp
    DEPS
        Astral::App
)
if(ASTRAL_ENABLE_AGENT_CONTROL)
    target_compile_definitions(app_bridges_unit_tests PRIVATE ASTRAL_ENABLE_AGENT_CONTROL=1)
else()
    target_compile_definitions(app_bridges_unit_tests PRIVATE ASTRAL_ENABLE_AGENT_CONTROL=0)
endif()
