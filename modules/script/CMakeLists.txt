astral_fetch_luau()

astral_add_module(
    NAME script
    ALIAS Script
    SOURCES
        src/type_gen.cpp
        src/script_value_bridge.cpp
        src/script_reflect_bridge.cpp
        src/script_world_bindings.cpp
        src/script_service_bindings.cpp
        src/script_vm_budget.cpp
        src/script_engine.cpp
    PUBLIC_DEPS
        Astral::Core
        Astral::World
    PRIVATE_DEPS
        Luau.Compiler
        Luau.VM
)

astral_add_test(
    NAME script_unit_tests
    LABEL unit
    SOURCES
        tests/test_script.cpp
    DEPS
        Astral::Script
)
