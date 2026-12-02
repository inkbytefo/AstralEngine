---
name: build
description: Configure and compile AstralEngine v4 in Debug and Release with Ninja/CMake and verify zero compiler warnings, shader compilation, and clean formatting.
---

# Build AstralEngine v4

## Steps

1. **Check formatting on modified C++ files** (Phase 1+):
   ```powershell
   clang-format --dry-run --Werror <changed_files>
   ```
   Run `clang-format -i <changed_files>` if formatting differs.

2. **Configure Debug and Release build trees** (using Ninja):
   - Phase 0 (guardrails only):
     ```powershell
     cmake -S . -B build -G Ninja
     ```
   - Phase 1+ (C++20 Debug & Release):
     ```powershell
     cmake -S . -B build/debug -G Ninja -DCMAKE_BUILD_TYPE=Debug -DCMAKE_CXX_COMPILER=clang++
     cmake -S . -B build/release -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=clang++
     ```
     (On Windows MSVC environments with `vcvars64`, `clang-cl` or `cl` is equally supported.)

3. **Build both configurations** (Phase 1+):
   ```powershell
   cmake --build build/debug --parallel
   cmake --build build/release --parallel
   ```

4. **Confirm zero warnings and clean shaders:**
   - Every engine target compiles with `-Werror` / `/WX` (zero warnings in both Debug and Release).
   - If `.slang` shaders were modified, verify the shader compile/validate target (`spirv-val`) passes with zero diagnostics.

## Completion Criterion

Both `build/debug` and `build/release` configure and build with exit code `0`, zero compiler warnings, and clean `clang-format`.
