astral_add_module(
    NAME core
    ALIAS Core
    SOURCES
        src/allocator.cpp
        src/asset_id.cpp
        src/clock.cpp
        src/fs.cpp
        src/job_system.cpp
        src/json.cpp
        src/log.cpp
        src/math.cpp
        src/math_geom.cpp
        src/profiler.cpp
        src/reflect.cpp
        src/visitor.cpp
)

astral_add_test(
    NAME core_unit_tests
    LABEL unit
    SOURCES
        tests/test_core.cpp
    DEPS
        Astral::Core
)
