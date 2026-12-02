# Unit, GPU, golden, and integration test registration helper.

include(CMakeParseArguments)
include(${CMAKE_CURRENT_LIST_DIR}/AstralCompilerFlags.cmake)

function(astral_add_test)
    cmake_parse_arguments(ARG "" "NAME;LABEL" "SOURCES;DEPS" ${ARGN})
    if(NOT ARG_NAME)
        message(FATAL_ERROR "astral_add_test requires NAME")
    endif()
    if(NOT ARG_LABEL)
        set(ARG_LABEL "unit")
    endif()

    add_executable(${ARG_NAME} ${ARG_SOURCES})
    astral_apply_compiler_flags(${ARG_NAME})
    target_include_directories(${ARG_NAME} PRIVATE "${CMAKE_SOURCE_DIR}/tests/common")
    if(ARG_DEPS)
        target_link_libraries(${ARG_NAME} PRIVATE ${ARG_DEPS})
    endif()

    add_test(NAME ${ARG_NAME} COMMAND $<TARGET_FILE:${ARG_NAME}>)
    set_tests_properties(${ARG_NAME} PROPERTIES LABELS "${ARG_LABEL}")
endfunction()
