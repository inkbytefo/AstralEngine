cmake_minimum_required(VERSION 3.25)

project(AstralEngine VERSION 4.0.0 LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)
include(cmake/AstralDeps.cmake)
include(cmake/AstralModule.cmake)
include(cmake/AstralTest.cmake)

add_subdirectory(modules/core)
add_subdirectory(modules/platform)
add_subdirectory(modules/rhi)
add_subdirectory(modules/shader)
add_subdirectory(modules/assets)
add_subdirectory(modules/physics)
add_subdirectory(modules/audio)
add_subdirectory(modules/render)
add_subdirectory(modules/world)
add_subdirectory(modules/script)
add_subdirectory(modules/agent_control)
add_subdirectory(modules/editor_core)
add_subdirectory(modules/app)
add_subdirectory(modules/editor)
add_subdirectory(examples/phase1_sandbox)
add_subdirectory(examples/phase2_lit_cube)
add_subdirectory(examples/cornell_box)
add_subdirectory(examples/integration_scene)

# Export module dependency graph before registering guardrails.
astral_write_module_graph()
include(cmake/AstralGuardrails.cmake)
