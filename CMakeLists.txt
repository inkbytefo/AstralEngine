cmake_minimum_required(VERSION 3.25)

# Phase 0 (Architecture & Guardrails): zero C++ engine code yet.
# Phase 1 will add `CXX` to LANGUAGES and include modules/.
project(AstralEngine VERSION 4.0.0 LANGUAGES NONE)

include(CTest)
include(cmake/AstralGuardrails.cmake)
