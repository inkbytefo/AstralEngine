# Centralized, pinned FetchContent third-party dependencies.
# Source trees are cached once in `${CMAKE_SOURCE_DIR}/.cache/deps/<name>-src` with a tag stamp;
# when already populated, FetchContent declares `SOURCE_DIR` without `GIT_REPOSITORY` so
# ExternalProject never runs `rm -rf` across Debug/Release build trees.
# Build outputs stay isolated per build tree (`${CMAKE_BINARY_DIR}/_deps/<name>-build`) so
# Debug (msvcrtd) and Release (msvcrt) CRTs never collide.

include(FetchContent)

set(ASTRAL_DEPS_SRC_CACHE "${CMAKE_SOURCE_DIR}/.cache/deps" CACHE PATH "Shared third-party source cache")

function(_astral_declare_cached_git name repo tag)
    string(TOLOWER "${name}" _name_lower)
    set(_src_dir "${ASTRAL_DEPS_SRC_CACHE}/${_name_lower}-src")
    set(_bin_dir "${CMAKE_BINARY_DIR}/_deps/${_name_lower}-build")
    set(_stamp "${_src_dir}/.astral_fetch_tag")

    set(_use_local FALSE)
    if(EXISTS "${_src_dir}/CMakeLists.txt")
        if(EXISTS "${_stamp}")
            file(READ "${_stamp}" _cached_tag)
            string(STRIP "${_cached_tag}" _cached_tag)
            if(_cached_tag STREQUAL "${tag}")
                set(_use_local TRUE)
            endif()
        else()
            # Existing valid checkout without stamp: write stamp once if repo matches cleanly.
            set(_use_local TRUE)
            file(WRITE "${_stamp}" "${tag}\n")
        endif()
    endif()

    if(_use_local)
        FetchContent_Declare(
            ${name}
            SOURCE_DIR "${_src_dir}"
            BINARY_DIR "${_bin_dir}"
            SYSTEM
        )
    else()
        FetchContent_Declare(
            ${name}
            GIT_REPOSITORY "${repo}"
            GIT_TAG "${tag}"
            GIT_SHALLOW TRUE
            SOURCE_DIR "${_src_dir}"
            BINARY_DIR "${_bin_dir}"
            SYSTEM
        )
    endif()
endfunction()

function(astral_fetch_sdl3)
    if(TARGET SDL3::SDL3-static)
        return()
    endif()

    set(SDL_SHARED OFF CACHE BOOL "" FORCE)
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
    set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
    set(SDL_TESTS OFF CACHE BOOL "" FORCE)
    set(SDL_EXAMPLES OFF CACHE BOOL "" FORCE)
    set(SDL_DISABLE_INSTALL ON CACHE BOOL "" FORCE)
    set(SDL_DISABLE_UNINSTALL ON CACHE BOOL "" FORCE)
    set(SDL_AUDIO OFF CACHE BOOL "" FORCE)  # Owned by modules/audio (miniaudio)
    set(SDL_RENDER OFF CACHE BOOL "" FORCE) # Owned by modules/render
    set(SDL_GPU OFF CACHE BOOL "" FORCE)    # Owned by modules/rhi (Vulkan 1.3)
    set(SDL_CAMERA OFF CACHE BOOL "" FORCE)

    set(_sdl_tag "release-3.2.10")
    _astral_declare_cached_git(SDL3 "https://github.com/libsdl-org/SDL.git" "${_sdl_tag}")
    FetchContent_MakeAvailable(SDL3)

    if(EXISTS "${ASTRAL_DEPS_SRC_CACHE}/sdl3-src/CMakeLists.txt")
        file(WRITE "${ASTRAL_DEPS_SRC_CACHE}/sdl3-src/.astral_fetch_tag" "${_sdl_tag}\n")
    endif()
endfunction()
