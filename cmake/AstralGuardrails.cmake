# Registers all AstralEngine v4 architecture & quality guardrails with CTest.

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(ASTRAL_MODULE_GRAPH_JSON "${CMAKE_BINARY_DIR}/astral_module_graph.json")

add_test(
    NAME guardrail_layers
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/check_layers.py"
        --root "${CMAKE_SOURCE_DIR}"
        --cmake-graph "${ASTRAL_MODULE_GRAPH_JSON}"
)

add_test(
    NAME guardrail_sizes
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/check_sizes.py"
        --root "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME guardrail_public_headers
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/check_public_headers.py"
        --root "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME guardrail_editor_isolation
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/check_editor_isolation.py"
        --root "${CMAKE_SOURCE_DIR}"
        --cmake-graph "${ASTRAL_MODULE_GRAPH_JSON}"
)

add_test(
    NAME guardrail_docs
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/check_docs.py"
        --root "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME guardrail_features
    COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_SOURCE_DIR}/tools/check_features.py"
        --root "${CMAKE_SOURCE_DIR}"
)

add_test(
    NAME guardrail_self_tests
    COMMAND "${Python3_EXECUTABLE}"
        -m unittest discover -s "${CMAKE_SOURCE_DIR}/tools/tests" -p "test_*.py" -v
)

set_tests_properties(
    guardrail_layers
    guardrail_sizes
    guardrail_public_headers
    guardrail_editor_isolation
    guardrail_docs
    guardrail_features
    guardrail_self_tests
    PROPERTIES LABELS "guardrail"
)
