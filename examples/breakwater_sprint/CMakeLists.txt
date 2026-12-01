add_library(breakwater_sprint_lib STATIC
    src/game.cpp
    src/road.cpp
    src/presentation.cpp
    src/hud.cpp
    src/features/race/race.cpp)
target_include_directories(breakwater_sprint_lib PUBLIC src)
target_link_libraries(breakwater_sprint_lib PUBLIC Astral::App)
astral_set_warnings(breakwater_sprint_lib)

astral_add_game(breakwater_sprint SOURCES src/main.cpp ASSETS assets)
target_link_libraries(breakwater_sprint PRIVATE breakwater_sprint_lib)

if(ASTRAL_BUILD_TESTS)
    add_executable(breakwater_sprint_tests tests/game_test.cpp)
    target_link_libraries(breakwater_sprint_tests PRIVATE breakwater_sprint_lib doctest::doctest)
    target_compile_definitions(breakwater_sprint_tests PRIVATE ASTRAL_GAME_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    astral_set_warnings(breakwater_sprint_tests)
    add_test(NAME breakwater_sprint_tests COMMAND breakwater_sprint_tests)
    astral_check_features(breakwater_sprint SOURCES src/features MANIFESTS assets/features)
    astral_check_scripts(breakwater_sprint GAME breakwater_sprint SCRIPTS assets/features)
endif()
