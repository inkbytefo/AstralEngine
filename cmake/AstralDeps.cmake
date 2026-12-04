# Centralized, pinned FetchContent third-party dependencies.
# Source trees are cached once in `${CMAKE_SOURCE_DIR}/.cache/deps/<name>-src` with a tag stamp;
# when already populated, FetchContent declares `SOURCE_DIR` without `GIT_REPOSITORY` so
# ExternalProject never runs `rm -rf` across Debug/Release build trees.
# Build outputs stay isolated per build tree (`${CMAKE_BINARY_DIR}/_deps/<name>-build`) so
# Debug (msvcrtd) and Release (msvcrt) CRTs never collide.

include(FetchContent)

set(ASTRAL_DEPS_SRC_CACHE "${CMAKE_SOURCE_DIR}/.cache/deps" CACHE PATH "Shared third-party source cache")

function(_astral_declare_cached_git name repo tag)
    set(_sentinel "CMakeLists.txt")
    if(ARGC GREATER 3)
        set(_sentinel "${ARGV3}")
    endif()
    set(_source_subdir "")
    if(ARGC GREATER 4)
        set(_source_subdir "${ARGV4}")
    endif()
    string(TOLOWER "${name}" _name_lower)
    set(_src_dir "${ASTRAL_DEPS_SRC_CACHE}/${_name_lower}-src")
    set(_bin_dir "${CMAKE_BINARY_DIR}/_deps/${_name_lower}-build")
    set(_stamp "${_src_dir}/.astral_fetch_tag")

    set(_subdir_args "")
    if(NOT _source_subdir STREQUAL "")
        set(_subdir_args SOURCE_SUBDIR "${_source_subdir}")
    endif()

    set(_use_local FALSE)
    if(EXISTS "${_src_dir}/${_sentinel}")
        if(EXISTS "${_stamp}")
            file(READ "${_stamp}" _cached_tag)
            string(STRIP "${_cached_tag}" _cached_tag)
            if(_cached_tag STREQUAL "${tag}")
                set(_use_local TRUE)
            endif()
        endif()
        if(NOT _use_local AND EXISTS "${_src_dir}/.git")
            find_package(Git QUIET)
            if(GIT_FOUND)
                execute_process(
                    COMMAND "${GIT_EXECUTABLE}" -C "${_src_dir}" rev-parse HEAD
                    OUTPUT_VARIABLE _head_sha
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET
                    RESULT_VARIABLE _head_rc
                )
                execute_process(
                    COMMAND "${GIT_EXECUTABLE}" -C "${_src_dir}" rev-parse "${tag}^{commit}"
                    OUTPUT_VARIABLE _tag_sha
                    OUTPUT_STRIP_TRAILING_WHITESPACE
                    ERROR_QUIET
                    RESULT_VARIABLE _tag_rc
                )
                if(_head_rc EQUAL 0 AND _tag_rc EQUAL 0 AND _head_sha STREQUAL _tag_sha)
                    set(_use_local TRUE)
                    file(WRITE "${_stamp}" "${tag}\n")
                endif()
            endif()
        endif()
    endif()

    if(_use_local)
        FetchContent_Declare(
            ${name}
            SOURCE_DIR "${_src_dir}"
            BINARY_DIR "${_bin_dir}"
            ${_subdir_args}
            SYSTEM
        )
    else()
        string(REGEX MATCH "^[0-9a-fA-F]{40}$" _is_commit_sha "${tag}")
        if(_is_commit_sha)
            FetchContent_Declare(
                ${name}
                GIT_REPOSITORY "${repo}"
                GIT_TAG "${tag}"
                SOURCE_DIR "${_src_dir}"
                BINARY_DIR "${_bin_dir}"
                ${_subdir_args}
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
                ${_subdir_args}
                SYSTEM
            )
        endif()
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

function(astral_fetch_volk)
    if(TARGET volk_headers)
        return()
    endif()
    set(VOLK_STATIC_DEFINES "" CACHE STRING "" FORCE)
    set(VOLK_INSTALL OFF CACHE BOOL "" FORCE)
    set(_volk_tag "vulkan-sdk-1.4.363.0")
    _astral_declare_cached_git(volk "https://github.com/zeux/volk.git" "${_volk_tag}")
    FetchContent_MakeAvailable(volk)
    if(EXISTS "${ASTRAL_DEPS_SRC_CACHE}/volk-src/CMakeLists.txt")
        file(WRITE "${ASTRAL_DEPS_SRC_CACHE}/volk-src/.astral_fetch_tag" "${_volk_tag}\n")
    endif()
endfunction()

function(astral_fetch_vma)
    if(TARGET GPUOpen::VulkanMemoryAllocator)
        return()
    endif()
    set(VMA_BUILD_DOCUMENTATION OFF CACHE BOOL "" FORCE)
    set(VMA_BUILD_SAMPLE OFF CACHE BOOL "" FORCE)
    set(VMA_BUILD_SAMPLE_SHADERS OFF CACHE BOOL "" FORCE)
    set(_vma_tag "v3.3.0")
    _astral_declare_cached_git(VulkanMemoryAllocator
        "https://github.com/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator.git" "${_vma_tag}")
    FetchContent_MakeAvailable(VulkanMemoryAllocator)
    if(EXISTS "${ASTRAL_DEPS_SRC_CACHE}/vulkanmemoryallocator-src/CMakeLists.txt")
        file(WRITE "${ASTRAL_DEPS_SRC_CACHE}/vulkanmemoryallocator-src/.astral_fetch_tag"
            "${_vma_tag}\n")
    endif()
endfunction()

function(astral_fetch_cgltf)
    if(TARGET cgltf_headers)
        return()
    endif()
    set(_cgltf_tag "v1.14")
    _astral_declare_cached_git(cgltf "https://github.com/jkuhlmann/cgltf.git" "${_cgltf_tag}" "cgltf.h")
    FetchContent_GetProperties(cgltf)
    if(NOT cgltf_POPULATED)
        FetchContent_MakeAvailable(cgltf)
    endif()
    if(EXISTS "${ASTRAL_DEPS_SRC_CACHE}/cgltf-src/cgltf.h")
        file(WRITE "${ASTRAL_DEPS_SRC_CACHE}/cgltf-src/.astral_fetch_tag" "${_cgltf_tag}\n")
    endif()
    add_library(cgltf_headers INTERFACE)
    target_include_directories(cgltf_headers SYSTEM INTERFACE "${ASTRAL_DEPS_SRC_CACHE}/cgltf-src")
endfunction()

function(astral_fetch_stb)
    if(TARGET stb_headers)
        return()
    endif()
    set(_stb_tag "6b5799bae8a1fe3792691ef4b72ae26434c3e799")
    _astral_declare_cached_git(stb "https://github.com/nothings/stb.git" "${_stb_tag}" "stb_image.h")
    FetchContent_GetProperties(stb)
    if(NOT stb_POPULATED)
        FetchContent_MakeAvailable(stb)
    endif()
    if(EXISTS "${ASTRAL_DEPS_SRC_CACHE}/stb-src/stb_image.h")
        file(WRITE "${ASTRAL_DEPS_SRC_CACHE}/stb-src/.astral_fetch_tag" "${_stb_tag}\n")
    endif()
    add_library(stb_headers INTERFACE)
    target_include_directories(stb_headers SYSTEM INTERFACE "${ASTRAL_DEPS_SRC_CACHE}/stb-src")
endfunction()

function(astral_fetch_jolt)
    if(TARGET Jolt)
        return()
    endif()

    set(TARGET_UNIT_TESTS OFF CACHE BOOL "" FORCE)
    set(TARGET_HELLO_WORLD OFF CACHE BOOL "" FORCE)
    set(TARGET_PERFORMANCE_TEST OFF CACHE BOOL "" FORCE)
    set(TARGET_SAMPLES OFF CACHE BOOL "" FORCE)
    set(TARGET_VIEWER OFF CACHE BOOL "" FORCE)
    set(ENABLE_ALL_WARNINGS OFF CACHE BOOL "" FORCE)
    set(INTERPROCEDURAL_OPTIMIZATION OFF CACHE BOOL "" FORCE)
    set(USE_STATIC_MSVC_RUNTIME_LIBRARY OFF CACHE BOOL "" FORCE)
    set(OVERRIDE_CXX_FLAGS OFF CACHE BOOL "" FORCE)
    set(CROSS_PLATFORM_DETERMINISTIC ON CACHE BOOL "" FORCE)
    set(DOUBLE_PRECISION OFF CACHE BOOL "" FORCE)
    set(GENERATE_DEBUG_SYMBOLS OFF CACHE BOOL "" FORCE)
    set(FLOATING_POINT_EXCEPTIONS_ENABLED OFF CACHE BOOL "" FORCE)
    set(ENABLE_OBJECT_STREAM OFF CACHE BOOL "" FORCE)
    set(DEBUG_RENDERER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
    set(PROFILER_IN_DEBUG_AND_RELEASE OFF CACHE BOOL "" FORCE)
    set(CPP_RTTI_ENABLED ON CACHE BOOL "" FORCE)

    set(_jolt_tag "v5.3.0")
    _astral_declare_cached_git(JoltPhysics "https://github.com/jrouwe/JoltPhysics.git"
        "${_jolt_tag}" "Build/CMakeLists.txt" "Build")
    FetchContent_MakeAvailable(JoltPhysics)
    if(TARGET Jolt AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_options(Jolt PRIVATE -Wno-overriding-option)
    endif()

    if(EXISTS "${ASTRAL_DEPS_SRC_CACHE}/joltphysics-src/Build/CMakeLists.txt")
        file(WRITE "${ASTRAL_DEPS_SRC_CACHE}/joltphysics-src/.astral_fetch_tag" "${_jolt_tag}\n")
    endif()
endfunction()

function(astral_fetch_miniaudio)
    if(TARGET miniaudio_headers)
        return()
    endif()
    set(_ma_tag "0.11.25")
    set(_src_dir "${ASTRAL_DEPS_SRC_CACHE}/miniaudio-src")
    set(_bin_dir "${CMAKE_BINARY_DIR}/_deps/miniaudio-build")
    set(_stamp "${_src_dir}/.astral_fetch_tag")
    set(_use_local FALSE)
    if(EXISTS "${_src_dir}/miniaudio.h" AND EXISTS "${_stamp}")
        file(READ "${_stamp}" _cached_tag)
        string(STRIP "${_cached_tag}" _cached_tag)
        if(_cached_tag STREQUAL "${_ma_tag}")
            set(_use_local TRUE)
        endif()
    endif()
    if(_use_local)
        FetchContent_Declare(miniaudio SOURCE_DIR "${_src_dir}" BINARY_DIR "${_bin_dir}"
            SYSTEM EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(miniaudio
            GIT_REPOSITORY "https://github.com/mackron/miniaudio.git"
            GIT_TAG "${_ma_tag}"
            GIT_SHALLOW TRUE
            SOURCE_DIR "${_src_dir}"
            BINARY_DIR "${_bin_dir}"
            SYSTEM EXCLUDE_FROM_ALL)
    endif()
    FetchContent_MakeAvailable(miniaudio)
    if(EXISTS "${_src_dir}/miniaudio.h")
        file(WRITE "${_stamp}" "${_ma_tag}\n")
    endif()
    add_library(miniaudio_headers INTERFACE)
    target_include_directories(miniaudio_headers SYSTEM INTERFACE "${_src_dir}")
endfunction()

function(astral_fetch_luau)
    if(TARGET Luau.VM)
        return()
    endif()
    set(LUAU_BUILD_CLI OFF CACHE BOOL "" FORCE)
    set(LUAU_BUILD_TESTS OFF CACHE BOOL "" FORCE)
    set(LUAU_BUILD_WEB OFF CACHE BOOL "" FORCE)
    set(LUAU_WERROR OFF CACHE BOOL "" FORCE)
    set(LUAU_EXTERN_C OFF CACHE BOOL "" FORCE)

    set(_luau_tag "0.748")
    set(_src_dir "${ASTRAL_DEPS_SRC_CACHE}/luau-src")
    set(_bin_dir "${CMAKE_BINARY_DIR}/_deps/luau-build")
    set(_stamp "${_src_dir}/.astral_fetch_tag")
    set(_use_local FALSE)
    if(EXISTS "${_src_dir}/CMakeLists.txt" AND EXISTS "${_stamp}")
        file(READ "${_stamp}" _cached_tag)
        string(STRIP "${_cached_tag}" _cached_tag)
        if(_cached_tag STREQUAL "${_luau_tag}")
            set(_use_local TRUE)
        endif()
    endif()
    if(_use_local)
        FetchContent_Declare(Luau SOURCE_DIR "${_src_dir}" BINARY_DIR "${_bin_dir}"
            SYSTEM EXCLUDE_FROM_ALL)
    else()
        FetchContent_Declare(Luau
            GIT_REPOSITORY "https://github.com/luau-lang/luau.git"
            GIT_TAG "${_luau_tag}"
            GIT_SHALLOW TRUE
            SOURCE_DIR "${_src_dir}"
            BINARY_DIR "${_bin_dir}"
            SYSTEM EXCLUDE_FROM_ALL)
    endif()
    FetchContent_MakeAvailable(Luau)
    if(EXISTS "${_src_dir}/CMakeLists.txt")
        file(WRITE "${_stamp}" "${_luau_tag}\n")
    endif()
    # Silence third-party compiler warnings on Luau targets so AstralEngine keeps strict -Werror.
    foreach(_tgt IN ITEMS Luau.Common Luau.Ast Luau.Compiler Luau.VM Luau.Config Luau.Analysis
                          Luau.CodeGen Luau.Require Luau.EqSat isocline)
        if(TARGET ${_tgt})
            if(MSVC)
                target_compile_options(${_tgt} PRIVATE /W0)
            else()
                target_compile_options(${_tgt} PRIVATE -w)
            endif()
        endif()
    endforeach()
endfunction()

function(astral_fetch_imgui)
    if(TARGET imgui)
        return()
    endif()
    set(_imgui_tag "v1.91.8-docking")
    _astral_declare_cached_git(imgui "https://github.com/ocornut/imgui.git" "${_imgui_tag}" "imgui.h")
    FetchContent_GetProperties(imgui)
    if(NOT imgui_POPULATED)
        FetchContent_MakeAvailable(imgui)
    endif()
    set(_src_dir "${ASTRAL_DEPS_SRC_CACHE}/imgui-src")
    if(EXISTS "${_src_dir}/imgui.h")
        file(WRITE "${_src_dir}/.astral_fetch_tag" "${_imgui_tag}\n")
    endif()
    # Core platform/GPU-independent Dear ImGui only (zero Vulkan/SDL3 vendor backends — ADR-013).
    add_library(imgui STATIC
        "${_src_dir}/imgui.cpp"
        "${_src_dir}/imgui_draw.cpp"
        "${_src_dir}/imgui_tables.cpp"
        "${_src_dir}/imgui_widgets.cpp"
    )
    target_compile_features(imgui PRIVATE cxx_std_20)
    target_include_directories(imgui SYSTEM PUBLIC "${_src_dir}")
    if(MSVC)
        target_compile_options(imgui PRIVATE /W0)
    else()
        target_compile_options(imgui PRIVATE -w)
    endif()
endfunction()
