# SPDX-License-Identifier: GPL-3.0-only
# NDK build for the Myoxmyox launcher JNI bridge (V0.1 skeleton).
#
# Compiles the SAME core sources as the host build (package, character,
# runtime, renderer, vendored mini3 software backend and optional GLES3
# adapter) into libmyxandroid.so.
# The host ABI check is set from the target Android ABI.

cmake_minimum_required(VERSION 3.22.1)
project(myxandroid LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# repo root (six levels up: jni -> main -> src -> app -> android -> platform -> root)
get_filename_component(MYX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../../../../../" ABSOLUTE)

# MYX_HOST_ABI: arm64-v8a = 0, x86_64 = 1 (matches package/myx_package.h)
if(ANDROID_ABI STREQUAL "arm64-v8a")
  set(MYX_HOST_ABI 0)
elseif(ANDROID_ABI STREQUAL "x86_64")
  set(MYX_HOST_ABI 1)
else()
  message(FATAL_ERROR "Unsupported ANDROID_ABI: ${ANDROID_ABI} (V0.1 supports arm64-v8a and x86_64)")
endif()

add_library(myxandroid SHARED
  myxandroid.cpp
  android_gles.cpp
  ${MYX_ROOT}/package/myx_package.c
  ${MYX_ROOT}/package/myx_package_write.c
  ${MYX_ROOT}/package/sha256.c
  ${MYX_ROOT}/character/myx_character.cpp
  ${MYX_ROOT}/character/myx_character_store.cpp
  ${MYX_ROOT}/runtime/myx_runtime.cpp
  ${MYX_ROOT}/runtime/myx_input.cpp
  ${MYX_ROOT}/renderer/myx_renderer.cpp
  ${MYX_ROOT}/renderer/myx_particles.cpp
  ${MYX_ROOT}/renderer/myx_decals.cpp
  ${MYX_ROOT}/renderer/gles/m3_gles_backend.c
  ${MYX_ROOT}/renderer/myx_2d.cpp
  ${MYX_ROOT}/renderer/myx_2d_cpu.cpp
  ${MYX_ROOT}/renderer/myx_png.c
  ${MYX_ROOT}/physics/myx_physics.cpp
  ${MYX_ROOT}/physics/myx_physics_scene.cpp
  ${MYX_ROOT}/physics/myx_raycast.cpp
  ${MYX_ROOT}/platform/std/myx_platform_std.cpp
  ${MYX_ROOT}/third_party/mini3/src/m3_math.c
  ${MYX_ROOT}/third_party/mini3/src/m3_scene.c
  ${MYX_ROOT}/third_party/mini3/src/m3_geometry.c
  ${MYX_ROOT}/third_party/mini3/src/m3_texture.c
  ${MYX_ROOT}/third_party/mini3/src/m3_material.c
  ${MYX_ROOT}/third_party/mini3/src/m3_light.c
  ${MYX_ROOT}/third_party/mini3/src/m3_skybox.c
  ${MYX_ROOT}/third_party/mini3/src/m3_camera.c
  ${MYX_ROOT}/third_party/mini3/src/m3_renderer.c
  ${MYX_ROOT}/third_party/mini3/src/m3_frame.c
  ${MYX_ROOT}/third_party/mini3/src/m3_viewport.c
  ${MYX_ROOT}/third_party/mini3/backends/software/m3_software.c
)

target_include_directories(myxandroid PRIVATE
  ${MYX_ROOT}/package
  ${MYX_ROOT}/character
  ${MYX_ROOT}/runtime
  ${MYX_ROOT}/renderer
  ${MYX_ROOT}/physics
  ${MYX_ROOT}/game_api
  ${MYX_ROOT}/platform/core
  ${MYX_ROOT}/platform/std
  ${MYX_ROOT}/third_party/mini3/include
  ${MYX_ROOT}/third_party/mini3
  ${MYX_ROOT}/third_party/stb
)

target_compile_definitions(myxandroid PRIVATE MYX_HOST_ABI=${MYX_HOST_ABI})

find_library(log-lib log)
find_library(jnigraphics-lib jnigraphics)
# ANativeWindow_fromSurface and ANativeWindow_release are exported by
# libandroid; the native window JNI header does not provide another library.
find_library(android-lib android)
find_library(egl-lib EGL)
# GLES3 core entry points (VAOs, framebuffers, shader objects) are exported by
# libGLESv3 on the NDK; GLESv2 alone is not sufficient for this adapter.
find_library(gles-lib GLESv3)
target_link_libraries(myxandroid PRIVATE
  ${log-lib} ${jnigraphics-lib} ${android-lib} ${egl-lib} ${gles-lib}
  ${CMAKE_DL_LIBS})
