add_library(iron_quay_lib STATIC
    src/game.cpp
    src/yard.cpp
    src/presentation.cpp
    src/features/skirmish/skirmish.cpp)
target_include_directories(iron_quay_lib PUBLIC src)
target_link_libraries(iron_quay_lib PUBLIC Astral::App)
astral_set_warnings(iron_quay_lib)

astral_add_game(iron_quay SOURCES src/main.cpp ASSETS assets)
target_link_libraries(iron_quay PRIVATE iron_quay_lib)

if(ASTRAL_BUILD_TESTS)
    add_executable(iron_quay_tests tests/game_test.cpp)
    target_link_libraries(iron_quay_tests PRIVATE iron_quay_lib doctest::doctest)
    target_compile_definitions(iron_quay_tests PRIVATE ASTRAL_GAME_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/assets")
    astral_set_warnings(iron_quay_tests)
    add_test(NAME iron_quay_tests COMMAND iron_quay_tests)
    astral_check_features(iron_quay SOURCES src/features MANIFESTS assets/features)
    astral_check_scripts(iron_quay GAME iron_quay SCRIPTS assets/features)
endif()
