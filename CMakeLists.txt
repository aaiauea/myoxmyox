# SPDX-License-Identifier: GPL-3.0-only
#
# Myoxmyox V0.1 — top-level build.
#
# Host build (Linux) produces the libraries, the example game module, the
# host_launcher harness and the test suite:
#
#   cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j
#   ctest --test-dir build --output-on-failure
#
# The Android app has its own Gradle/NDK build under platform/android (see
# docs/building.md for its verification status).
#
# Note on mini3: third_party/mini3 is a verbatim sync of Mini3 v0.2.0
# (commit 21f60e978a38bcaaf573472b6f9cd772c29feb24) with no local patches;
# see docs/mini3-integration.md. We build the engine's core/software sources
# into myxmini3 and compile upstream regression tests selectively under tests/.

cmake_minimum_required(VERSION 3.20)
project(myoxmyox VERSION 0.4.0 LANGUAGES C CXX
        DESCRIPTION "Myoxmyox V0.1 - blocky-character game platform")

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

add_compile_options(-Wall -Wextra)

# ---------------------------------------------------------------- options
option(MYX_BUILD_TESTS "Build the test suite" ON)
option(MYX_BUILD_BENCHMARKS "Build rendering microbenchmarks" OFF)
option(MYX_WARNINGS_AS_ERRORS "Treat warnings as errors" OFF)
if(MYX_WARNINGS_AS_ERRORS)
  add_compile_options(-Werror)
endif()

# ---------------------------------------------------------------- mini3 (vendored)
# mini3 core + the software (CPU) reference backend. Compiled here because the
# upstream build files reference files that are not vendored (see header note).
add_library(myxmini3 STATIC
  third_party/mini3/src/m3_math.c
  third_party/mini3/src/m3_scene.c
  third_party/mini3/src/m3_geometry.c
  third_party/mini3/src/m3_texture.c
  third_party/mini3/src/m3_material.c
  third_party/mini3/src/m3_light.c
  third_party/mini3/src/m3_skybox.c
  third_party/mini3/src/m3_camera.c
  third_party/mini3/src/m3_renderer.c
  third_party/mini3/src/m3_frame.c
  third_party/mini3/src/m3_viewport.c
  third_party/mini3/backends/software/m3_software.c
)
# -Wconversion etc. are upstream's business; keep vendored code warning-quiet.
target_compile_options(myxmini3 PRIVATE -w)
target_include_directories(myxmini3 PUBLIC
  ${CMAKE_SOURCE_DIR}/third_party/mini3/include
  # consumers of the software backend include "backends/software/m3_software.h"
  ${CMAKE_SOURCE_DIR}/third_party/mini3
)
target_link_libraries(myxmini3 PUBLIC m)
# Vendored third-party code: no -Werror even when MYX_WARNINGS_AS_ERRORS is on.
set_target_properties(myxmini3 PROPERTIES COMPILE_OPTIONS "")


# ---------------------------------------------------------------- platform boundary (portable + POSIX adapter)
# Small per-service interfaces (clock/storage/crash/module/process/surface/input)
# split from one giant aggregate; host adapters own platform-specific sources.
add_library(myx_platform STATIC
  platform/std/myx_platform_std.cpp
)
# The POSIX host adapter (sigaction/dlopen/fork) is only built for the
# explicitly supported POSIX targets: Linux and Android. Other targets (macOS,
# Windows, WebAssembly, ...) must supply their own adapter before building;
# selecting POSIX sources for them would pretend they work (see
# docs/platform-readiness.md).
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" OR CMAKE_SYSTEM_NAME STREQUAL "Android")
  target_sources(myx_platform PRIVATE
    platform/host/posix/myx_platform_posix_crash.cpp
    platform/host/posix/myx_platform_posix_module.cpp
    platform/host/posix/myx_platform_posix_process.cpp
  )
else()
  message(FATAL_ERROR "myx_platform: the POSIX host adapter is only supported on Linux and Android; other targets must provide their own platform adapter before building")
endif()
target_include_directories(myx_platform PUBLIC
  ${CMAKE_SOURCE_DIR}/platform/core
  ${CMAKE_SOURCE_DIR}/platform/std
)
# Portable std adapter is pure C++17 (no POSIX/Android/Emscripten headers).
# POSIX adapter owns dlopen/fork/crash-reporter only; never leaks into core.
target_compile_features(myx_platform PUBLIC cxx_std_17)

# ---------------------------------------------------------------- .myxm package (C)
add_library(myx_package STATIC
  package/myx_package.c
  package/myx_package_write.c
  package/sha256.c
)
target_include_directories(myx_package PUBLIC ${CMAKE_SOURCE_DIR}/package)
# The desktop host loads bundled schema-2 dependencies, so it is API level 2.
# Android compiles package/myx_package.c itself (platform/android/.../CMakeLists.txt)
# and keeps the default level 1, so it refuses packages that bundle dependencies.
target_compile_definitions(myx_package PRIVATE MYX_RUNTIME_API_LEVEL=2)

# ---------------------------------------------------------------- character (C++)
add_library(myx_character STATIC
  character/myx_character.cpp
  character/myx_character_store.cpp
)
target_include_directories(myx_character PUBLIC ${CMAKE_SOURCE_DIR}/character ${CMAKE_SOURCE_DIR}/platform/core)
target_link_libraries(myx_character PUBLIC myxmini3 myx_platform)

# ---------------------------------------------------------------- physics (C++)
# Rigidbodies, rope constraints and scene raycasting. Depends only on mini3's
# math/geometry/scene modules, never on a rendering backend (see docs/physics.md).
add_library(myx_physics STATIC
  physics/myx_physics.cpp
  physics/myx_physics_scene.cpp
  physics/myx_raycast.cpp
)
target_include_directories(myx_physics PUBLIC ${CMAKE_SOURCE_DIR}/physics)
target_link_libraries(myx_physics PUBLIC myxmini3)

# ---------------------------------------------------------------- independent 2D renderer
add_library(myx_2d STATIC renderer/myx_2d.cpp renderer/myx_2d_cpu.cpp renderer/myx_png.c)
target_include_directories(myx_2d PUBLIC game_api)
target_include_directories(myx_2d SYSTEM PRIVATE third_party/stb)

# ---------------------------------------------------------------- renderer wrapper (C++)
add_library(myx_renderer STATIC
  renderer/myx_renderer.cpp
  renderer/myx_particles.cpp
  renderer/myx_decals.cpp
  renderer/gles/m3_gles_backend.c
)
target_include_directories(myx_renderer PUBLIC
  ${CMAKE_SOURCE_DIR}/renderer
  ${CMAKE_SOURCE_DIR}/third_party/stb
)
target_link_libraries(myx_renderer PUBLIC myxmini3 myx_2d myx_physics)

# ---------------------------------------------------------------- runtime (C++)
add_library(myx_runtime STATIC
  runtime/myx_runtime.cpp
  runtime/myx_input.cpp
)
# myx_runtime.h includes myx_game_api.h, so the game_api dir is PUBLIC here.
target_include_directories(myx_runtime PUBLIC
  ${CMAKE_SOURCE_DIR}/runtime
  ${CMAKE_SOURCE_DIR}/platform/core
  ${CMAKE_SOURCE_DIR}/game_api
  ${CMAKE_SOURCE_DIR}/physics
)
target_link_libraries(myx_runtime PUBLIC myx_character myx_renderer myx_package myx_physics)
target_link_libraries(myx_runtime PRIVATE myx_platform)

# ---------------------------------------------------------------- example game
add_library(hello_character MODULE examples/hello_character/hello_character.c)
set_target_properties(hello_character PROPERTIES
  PREFIX "lib"                 # libhello_character.so on Linux
  C_STANDARD 11
)
target_include_directories(hello_character PRIVATE ${CMAKE_SOURCE_DIR}/game_api)

# ---------------------------------------------------------------- host launcher
add_executable(host_launcher launcher/host_launcher.cpp)
target_include_directories(host_launcher PRIVATE
  ${CMAKE_SOURCE_DIR}/launcher
  ${CMAKE_SOURCE_DIR}/game_api
  ${CMAKE_SOURCE_DIR}/platform/core
  ${CMAKE_SOURCE_DIR}/platform/host/posix
)
target_link_libraries(host_launcher PRIVATE
  myx_platform myx_runtime myx_character myx_package
  $<$<PLATFORM_ID:Linux>:${CMAKE_DL_LIBS}>
)

# ---------------------------------------------------------------- studio (graphical entry point)
add_executable(myx_studio studio/myx_studio.cpp)
target_include_directories(myx_studio PRIVATE
  ${CMAKE_SOURCE_DIR}/studio
  ${CMAKE_SOURCE_DIR}/game_api
  ${CMAKE_SOURCE_DIR}/platform/core
  ${CMAKE_SOURCE_DIR}/platform/host/posix
)
target_link_libraries(myx_studio PRIVATE
  myx_platform myx_runtime myx_character myx_2d
)

# ---------------------------------------------------------------- tests
if(MYX_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

# ---------------------------------------------------------------- install (host convenience)
install(TARGETS host_launcher hello_character myx_studio
        RUNTIME DESTINATION bin
        LIBRARY DESTINATION lib)
