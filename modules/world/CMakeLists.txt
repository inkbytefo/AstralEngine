astral_add_module(
    NAME world
    ALIAS World
    SOURCES
        src/commands.cpp
        src/hierarchy.cpp
        src/schedule.cpp
        src/storage.cpp
        src/world.cpp
        src/world_maintenance.cpp
        src/world_slots.cpp
    PUBLIC_DEPS
        Astral::Core
)

astral_add_test(
    NAME world_unit_tests
    LABEL unit
    SOURCES
        tests/test_world.cpp
    DEPS
        Astral::World
)
