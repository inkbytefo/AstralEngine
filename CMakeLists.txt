cmake_minimum_required(VERSION 3.25)

project(AstralEngine VERSION 4.0.0 LANGUAGES C CXX)

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(CTest)
include(cmake/AstralDeps.cmake)
include(cmake/AstralModule.cmake)
include(cmake/AstralTest.cmake)

add_subdirectory(modules/core)
add_subdirectory(modules/platform)
add_subdirectory(modules/world)
add_subdirectory(modules/agent_control)

# Export module dependency graph before registering guardrails.
astral_write_module_graph()
include(cmake/AstralGuardrails.cmake)
