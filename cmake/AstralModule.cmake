# Blueprint helper for Phase 1+ module registration and module-graph export.
# Every module registered via `astral_add_module` records its engine dependencies into
# `${CMAKE_BINARY_DIR}/astral_module_graph.json` for CTest `guardrail_layers`.

define_property(GLOBAL PROPERTY ASTRAL_MODULE_GRAPH_ENTRIES
    BRIEF_DOCS "Registered Astral module dependency entries"
    FULL_DOCS "Semicolon-separated JSON fragment strings for each engine module."
)
define_property(GLOBAL PROPERTY ASTRAL_GAME_GRAPH_ENTRIES
    BRIEF_DOCS "Registered Astral game target dependency entries"
    FULL_DOCS "Semicolon-separated JSON fragment strings for each game target."
)

function(astral_write_module_graph)
    get_property(_mod_entries GLOBAL PROPERTY ASTRAL_MODULE_GRAPH_ENTRIES)
    get_property(_game_entries GLOBAL PROPERTY ASTRAL_GAME_GRAPH_ENTRIES)

    string(JOIN ",\n    " _mods_json ${_mod_entries})
    string(JOIN ",\n    " _games_json ${_game_entries})

    file(WRITE "${CMAKE_BINARY_DIR}/astral_module_graph.json"
        "{\n  \"modules\": {\n    ${_mods_json}\n  },\n  \"games\": {\n    ${_games_json}\n  }\n}\n"
    )
endfunction()
