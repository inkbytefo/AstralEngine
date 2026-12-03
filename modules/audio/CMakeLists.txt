astral_fetch_miniaudio()

astral_add_module(
    NAME audio
    ALIAS Audio
    SOURCES
        src/miniaudio_vendor.cpp
        src/audio_mixer.cpp
        src/audio_synth.cpp
        src/audio_resources.cpp
        src/audio_engine.cpp
    PUBLIC_DEPS
        Astral::Core
    PRIVATE_DEPS
        miniaudio_headers
)

# Isolate third-party warnings strictly to the single vendored miniaudio implementation TU (ADR-011).
if(MSVC)
    set_source_files_properties(src/miniaudio_vendor.cpp PROPERTIES COMPILE_OPTIONS "/W0")
else()
    set_source_files_properties(src/miniaudio_vendor.cpp PROPERTIES COMPILE_OPTIONS "-w")
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(astral_audio PRIVATE dl pthread m)
endif()

astral_add_test(
    NAME audio_unit_tests
    LABEL unit
    SOURCES
        tests/test_audio.cpp
    DEPS
        Astral::Audio
)
