# SPDX-License-Identifier: GPL-3.0-only
# tests/CMakeLists.txt - registers the Myoxmyox test suite with CTest.
#
# Unit tests (C/C++): sha256 vectors, package round-trip + malformed matrix,
# character editing/undo/persistence, character store, runtime lifecycle.
# E2E tests (Python drivers): Python packer <-> C parser interop, and the full
# host Install -> Launch -> Play -> Quit flow including crash isolation.

find_package(Python3 COMPONENTS Interpreter REQUIRED)

# ---------------------------------------------------------------- sha256
add_executable(test_sha256 test_sha256.c)
target_link_libraries(test_sha256 PRIVATE myx_package)
add_test(NAME sha256 COMMAND test_sha256)

# ---------------------------------------------------------------- package
add_executable(test_package test_package.c)
target_link_libraries(test_package PRIVATE myx_package)
add_test(NAME package COMMAND test_package)

# tiny validator CLI used by the python e2e driver (C side of the interop test)
add_executable(myxm_check test_package_e2e.c)
target_link_libraries(myxm_check PRIVATE myx_package)

# ---------------------------------------------------------------- character
add_executable(test_character test_character.cpp)
target_link_libraries(test_character PRIVATE myx_character)
add_test(NAME character COMMAND test_character)

add_executable(test_character_store test_character_store.cpp)
target_link_libraries(test_character_store PRIVATE myx_character)
add_test(NAME character_store COMMAND test_character_store)

# ---------------------------------------------------------------- runtime
add_executable(test_runtime test_runtime.cpp)
target_link_libraries(test_runtime PRIVATE myx_runtime myx_character)
target_include_directories(test_runtime PRIVATE
  ${CMAKE_SOURCE_DIR}/game_api ${CMAKE_SOURCE_DIR}/character)
add_test(NAME runtime COMMAND test_runtime)

# a deliberately crashing game module for the launcher isolation e2e test
add_library(crash_game MODULE crash_game.c)
set_target_properties(crash_game PROPERTIES PREFIX "lib")
target_include_directories(crash_game PRIVATE ${CMAKE_SOURCE_DIR}/game_api)

# bundled-dependency fixture for the schema-2 launcher test (plain C, no engine)
add_library(myx_test_dep SHARED test_dep.c)
set_target_properties(myx_test_dep PROPERTIES C_STANDARD 11 POSITION_INDEPENDENT_CODE ON)

# ---------------------------------------------------------------- e2e (python)
add_test(NAME e2e_interop
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_e2e.py
          --pack ${CMAKE_SOURCE_DIR}/tools/myxm-pack
          --inspect ${CMAKE_SOURCE_DIR}/tools/myxm-inspect
          --check $<TARGET_FILE:myxm_check>
          --elf $<TARGET_FILE:myxm_check>)
set_tests_properties(e2e_interop PROPERTIES TIMEOUT 120)

add_test(NAME host_e2e
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_host_e2e.py
          --launcher $<TARGET_FILE:host_launcher>
          --pack ${CMAKE_SOURCE_DIR}/tools/myxm-pack
          --game-so $<TARGET_FILE:hello_character>
          --crash-so $<TARGET_FILE:crash_game>)
set_tests_properties(host_e2e PROPERTIES TIMEOUT 300)

# schema 1/2 packaging, declarations, bundled-dependency loading, isolation
add_test(NAME package_schema
  COMMAND ${Python3_EXECUTABLE} ${CMAKE_SOURCE_DIR}/tests/test_package_schema.py
          --launcher $<TARGET_FILE:host_launcher>
          --pack ${CMAKE_SOURCE_DIR}/tools/myxm-pack
          --inspect ${CMAKE_SOURCE_DIR}/tools/myxm-inspect
          --check $<TARGET_FILE:myxm_check>
          --game-so $<TARGET_FILE:hello_character>
          --dep-so $<TARGET_FILE:myx_test_dep>)
set_tests_properties(package_schema PROPERTIES TIMEOUT 300)

# Upstream Mini3 regression suite from the pinned revision. The Myoxmyox
# wrapper's target contains the core/software backend; mock is test-only.
add_executable(test_mini3 ../third_party/mini3/tests/test_software_render.c)
target_link_libraries(test_mini3 PRIVATE myxmini3)
add_test(NAME mini3_software COMMAND test_mini3)

add_library(myxmini3_mock STATIC ../third_party/mini3/backends/mock/m3_mock_backend.c)
target_include_directories(myxmini3_mock PUBLIC
  ${CMAKE_SOURCE_DIR}/third_party/mini3/include
  ${CMAKE_SOURCE_DIR}/third_party/mini3)
target_link_libraries(myxmini3_mock PUBLIC myxmini3)
set(MINI3_UPSTREAM_TESTS math scene geometry_material camera frame mock_backend texture texture_render lighting_skybox)
foreach(test_name IN LISTS MINI3_UPSTREAM_TESTS)
  add_executable(test_mini3_${test_name} ../third_party/mini3/tests/test_${test_name}.c)
  target_include_directories(test_mini3_${test_name} PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/mini3/include
    ${CMAKE_SOURCE_DIR}/third_party/mini3/tests
    ${CMAKE_SOURCE_DIR}/third_party/mini3/backends
    ${CMAKE_SOURCE_DIR}/third_party/mini3)
  target_link_libraries(test_mini3_${test_name} PRIVATE myxmini3)
  if(test_name STREQUAL "mock_backend")
    target_link_libraries(test_mini3_${test_name} PRIVATE myxmini3_mock)
  endif()
  add_test(NAME mini3_${test_name} COMMAND test_mini3_${test_name})
endforeach()

# ---------------------------------------------------------------- physics
add_executable(test_physics test_physics.cpp)
target_link_libraries(test_physics PRIVATE myx_physics)
add_test(NAME physics COMMAND test_physics)

add_executable(test_raycast test_raycast.cpp)
target_link_libraries(test_raycast PRIVATE myx_physics)
add_test(NAME raycast COMMAND test_raycast)

add_executable(test_physics_api test_physics_api.cpp)
target_link_libraries(test_physics_api PRIVATE myx_runtime)
add_test(NAME physics_api COMMAND test_physics_api)

add_executable(test_physics_auto test_physics_auto.cpp)
target_link_libraries(test_physics_auto PRIVATE myx_runtime)
add_test(NAME physics_auto COMMAND test_physics_auto)

add_executable(test_physics_scene_hierarchy test_physics_scene_hierarchy.cpp)
target_link_libraries(test_physics_scene_hierarchy PRIVATE myx_runtime)
add_test(NAME physics_scene_hierarchy COMMAND test_physics_scene_hierarchy)

add_executable(test_input test_input.cpp)
target_link_libraries(test_input PRIVATE myx_runtime)
add_test(NAME input COMMAND test_input)

add_executable(test_renderer_features test_renderer_features.cpp)
target_link_libraries(test_renderer_features PRIVATE myx_runtime)
add_test(NAME renderer_features COMMAND test_renderer_features)

add_executable(test_2d test_2d.c)
target_link_libraries(test_2d PRIVATE myx_2d)
add_test(NAME renderer_2d COMMAND test_2d)

# GLES device conformance uses a recording driver, so CI needs no GPU or GL
# SDK. The production backend still issues real GLES3 commands on a device.
add_executable(test_gles_backend test_gles_backend.cpp)
target_link_libraries(test_gles_backend PRIVATE myx_renderer)
add_test(NAME renderer_gles COMMAND test_gles_backend)

# ---------------------------------------------------------------- CPU rendering
add_executable(test_cpu_render test_cpu_render.cpp)
target_link_libraries(test_cpu_render PRIVATE myxmini3)
add_test(NAME renderer_cpu COMMAND test_cpu_render)

if(MYX_BUILD_BENCHMARKS)
  add_executable(bench_render bench_render.cpp)
  target_link_libraries(bench_render PRIVATE myx_2d myxmini3)
  # Report measurements without imposing a machine-dependent timing limit.
  add_test(NAME renderer_benchmark COMMAND bench_render)
endif()
