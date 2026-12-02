astral_fetch_sdl3()

astral_add_module(
    NAME platform
    ALIAS Platform
    SOURCES
        src/input.cpp
        src/paths.cpp
        src/sdl_window.cpp
    PUBLIC_DEPS
        Astral::Core
    PRIVATE_VENDOR_DEPS
        SDL3::SDL3-static
)

astral_add_test(
    NAME platform_unit_tests
    LABEL unit
    SOURCES
        tests/test_platform.cpp
    DEPS
        Astral::Platform
)
