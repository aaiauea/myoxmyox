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

# Unmodified software regression suite from the same Mini3 revision.
add_executable(test_mini3 ../third_party/mini3/tests/test_software_render.c)
target_link_libraries(test_mini3 PRIVATE myxmini3)
add_test(NAME mini3_software COMMAND test_mini3)

add_executable(test_2d test_2d.c)
target_link_libraries(test_2d PRIVATE myx_2d)
add_test(NAME renderer_2d COMMAND test_2d)

add_executable(test_clip_boundary test_clip_boundary.c)
target_link_libraries(test_clip_boundary PRIVATE myxmini3)
add_test(NAME clip_boundary COMMAND test_clip_boundary)
