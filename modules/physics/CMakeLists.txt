astral_fetch_jolt()

astral_add_module(
    NAME physics
    ALIAS Physics
    SOURCES
        src/jolt_init.cpp
        src/jolt_adapters.cpp
        src/physics_shapes.cpp
        src/physics_bodies.cpp
        src/physics_constraints.cpp
        src/physics_queries.cpp
        src/physics_world.cpp
    PUBLIC_DEPS
        Astral::Core
    PRIVATE_DEPS
        Jolt
)

astral_add_test(
    NAME physics_unit_tests
    LABEL unit
    SOURCES
        tests/test_physics.cpp
    DEPS
        Astral::Physics
)
