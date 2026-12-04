# AstralEngine v4 module & game registration helpers.
# Automatically applies C++20 strict compiler flags and exports `astral_module_graph.json`
# for CTest `guardrail_layers` and `guardrail_editor_isolation`.

include(CMakeParseArguments)
include(${CMAKE_CURRENT_LIST_DIR}/AstralCompilerFlags.cmake)

define_property(GLOBAL PROPERTY ASTRAL_MODULE_GRAPH_ENTRIES
    BRIEF_DOCS "Registered Astral module dependency entries"
    FULL_DOCS "Semicolon-separated JSON fragment strings for each engine module."
)
define_property(GLOBAL PROPERTY ASTRAL_GAME_GRAPH_ENTRIES
    BRIEF_DOCS "Registered Astral game target dependency entries"
    FULL_DOCS "Semicolon-separated JSON fragment strings for each game target."
)
define_property(GLOBAL PROPERTY ASTRAL_TOOL_GRAPH_ENTRIES
    BRIEF_DOCS "Registered Astral tool target dependency entries"
    FULL_DOCS "Semicolon-separated JSON fragment strings for each tool target."
)

function(_astral_target_to_mod out_var target_name)
    if(target_name MATCHES "^astral_([a-z0-9_]+)$")
        set(${out_var} "${CMAKE_MATCH_1}" PARENT_SCOPE)
    elseif(target_name MATCHES "^Astral::([A-Za-z0-9_]+)$")
        set(_pascal "${CMAKE_MATCH_1}")
        string(REGEX REPLACE "([a-z0-9])([A-Z])" "\\1_\\2" _snake "${_pascal}")
        string(TOLOWER "${_snake}" _snake)
        set(${out_var} "${_snake}" PARENT_SCOPE)
    else()
        set(${out_var} "" PARENT_SCOPE)
    endif()
endfunction()

function(astral_add_module)
    cmake_parse_arguments(ARG "" "NAME;ALIAS" "SOURCES;PUBLIC_DEPS;PRIVATE_DEPS;PRIVATE_VENDOR_DEPS" ${ARGN})
    if(NOT ARG_NAME)
        message(FATAL_ERROR "astral_add_module requires NAME")
    endif()
    if(NOT ARG_ALIAS)
        string(SUBSTRING "${ARG_NAME}" 0 1 _first)
        string(TOUPPER "${_first}" _first)
        string(SUBSTRING "${ARG_NAME}" 1 -1 _rest)
        set(ARG_ALIAS "${_first}${_rest}")
    endif()

    set(_target "astral_${ARG_NAME}")
    add_library(${_target} STATIC ${ARG_SOURCES})
    add_library("Astral::${ARG_ALIAS}" ALIAS ${_target})

    target_include_directories(${_target}
        PUBLIC
            $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
            $<INSTALL_INTERFACE:include>
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/src
    )

    astral_apply_compiler_flags(${_target})

    if(ARG_PUBLIC_DEPS)
        target_link_libraries(${_target} PUBLIC ${ARG_PUBLIC_DEPS})
    endif()
    if(ARG_PRIVATE_DEPS)
        target_link_libraries(${_target} PRIVATE ${ARG_PRIVATE_DEPS})
    endif()
    if(ARG_PRIVATE_VENDOR_DEPS)
        foreach(_vdep IN LISTS ARG_PRIVATE_VENDOR_DEPS)
            _astral_target_to_mod(_vdep_mod "${_vdep}")
            if(_vdep_mod)
                message(FATAL_ERROR
                    "Engine module target '${_vdep}' must be listed in PUBLIC_DEPS or PRIVATE_DEPS, not PRIVATE_VENDOR_DEPS"
                )
            endif()
        endforeach()
        target_link_libraries(${_target} PRIVATE ${ARG_PRIVATE_VENDOR_DEPS})
    endif()

    set(_mod_deps "")
    foreach(_dep IN LISTS ARG_PUBLIC_DEPS ARG_PRIVATE_DEPS)
        _astral_target_to_mod(_dep_mod "${_dep}")
        if(_dep_mod)
            list(APPEND _mod_deps "\"${_dep_mod}\"")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _mod_deps)
    string(JOIN ", " _deps_json ${_mod_deps})
    set_property(GLOBAL APPEND PROPERTY ASTRAL_MODULE_GRAPH_ENTRIES
        "\"${ARG_NAME}\": [${_deps_json}]"
    )
endfunction()

function(astral_add_game)
    cmake_parse_arguments(ARG "" "NAME" "SOURCES;DEPS" ${ARGN})
    if(NOT ARG_NAME)
        message(FATAL_ERROR "astral_add_game requires NAME")
    endif()

    add_executable(${ARG_NAME} ${ARG_SOURCES})
    astral_apply_compiler_flags(${ARG_NAME})
    if(ARG_DEPS)
        target_link_libraries(${ARG_NAME} PRIVATE ${ARG_DEPS})
    endif()

    set(_mod_deps "")
    foreach(_dep IN LISTS ARG_DEPS)
        _astral_target_to_mod(_dep_mod "${_dep}")
        if(_dep_mod)
            list(APPEND _mod_deps "\"${_dep_mod}\"")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _mod_deps)
    string(JOIN ", " _deps_json ${_mod_deps})
    set_property(GLOBAL APPEND PROPERTY ASTRAL_GAME_GRAPH_ENTRIES
        "\"${ARG_NAME}\": [${_deps_json}]"
    )
endfunction()

function(astral_add_tool)
    cmake_parse_arguments(ARG "" "NAME" "SOURCES;DEPS;EXTRA_LIBS" ${ARGN})
    if(NOT ARG_NAME)
        message(FATAL_ERROR "astral_add_tool requires NAME")
    endif()

    add_executable(${ARG_NAME} ${ARG_SOURCES})
    astral_apply_compiler_flags(${ARG_NAME})
    if(ARG_DEPS)
        target_link_libraries(${ARG_NAME} PRIVATE ${ARG_DEPS})
    endif()
    if(ARG_EXTRA_LIBS)
        target_link_libraries(${ARG_NAME} PRIVATE ${ARG_EXTRA_LIBS})
    endif()

    set(_mod_deps "")
    foreach(_dep IN LISTS ARG_DEPS)
        _astral_target_to_mod(_dep_mod "${_dep}")
        if(_dep_mod)
            list(APPEND _mod_deps "\"${_dep_mod}\"")
        endif()
    endforeach()
    list(REMOVE_DUPLICATES _mod_deps)
    string(JOIN ", " _deps_json ${_mod_deps})
    set_property(GLOBAL APPEND PROPERTY ASTRAL_TOOL_GRAPH_ENTRIES
        "\"${ARG_NAME}\": [${_deps_json}]"
    )
endfunction()

function(astral_write_module_graph)
    get_property(_mod_entries GLOBAL PROPERTY ASTRAL_MODULE_GRAPH_ENTRIES)
    get_property(_game_entries GLOBAL PROPERTY ASTRAL_GAME_GRAPH_ENTRIES)
    get_property(_tool_entries GLOBAL PROPERTY ASTRAL_TOOL_GRAPH_ENTRIES)

    string(JOIN ",\n    " _mods_json ${_mod_entries})
    string(JOIN ",\n    " _games_json ${_game_entries})
    string(JOIN ",\n    " _tools_json ${_tool_entries})

    file(WRITE "${CMAKE_BINARY_DIR}/astral_module_graph.json"
        "{\n  \"modules\": {\n    ${_mods_json}\n  },\n  \"games\": {\n    ${_games_json}\n  },\n  \"tools\": {\n    ${_tools_json}\n  }\n}\n"
    )
endfunction()
