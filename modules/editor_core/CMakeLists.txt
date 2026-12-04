astral_add_module(
    NAME editor_core
    ALIAS EditorCore
    SOURCES
        src/reflect_property_ops.cpp
        src/reflect_value_codec.cpp
        src/snapshot_ops.cpp
        src/command_stack.cpp
        src/editor_commands.cpp
        src/inspector_dom.cpp
        src/scene_serializer.cpp
        src/json_patch.cpp
        src/editor_document.cpp
        src/pie_controller.cpp
        src/editor_session.cpp
        src/editor_rpc.cpp
    PUBLIC_DEPS
        Astral::Core
        Astral::World
        Astral::Assets
        Astral::AgentControl
)

astral_add_test(
    NAME editor_core_unit_tests
    LABEL unit
    SOURCES
        tests/test_editor_core.cpp
        tests/test_editor_rpc.cpp
        tests/test_editor_edge_cases.cpp
        tests/test_editor_v3_cases.cpp
        tests/test_editor_v4_cases.cpp
        tests/test_editor_v5_cases.cpp
    DEPS
        Astral::EditorCore
)
