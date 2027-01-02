# MINI3 - Renderer-Agnostic 3D Engine
#
# Usage:
#   make test        - build & run all native test suites
#   make demo        - build & run the native rotating-cube demo (software backend)
#   make all         - test + demo
#   make clean       - remove built artifacts
#
# The WebGL 2 demo (demo/webgl2/) is static HTML/JS and needs a browser;
# see docs/WEBGL2_DEMO.md.

CC        ?= cc
CFLAGS    ?= -std=c11 -Wall -Wextra -O2
CPPFLAGS  ?= -I include -I tests -I backends
LDLIBS    ?= -lm
OUT       ?= build

CORE_SRC   := src/m3_math.c src/m3_scene.c src/m3_geometry.c src/m3_material.c \
              src/m3_texture.c src/m3_light.c src/m3_skybox.c src/m3_camera.c src/m3_renderer.c src/m3_frame.c src/m3_viewport.c src/m3_shadow.c
MOCK_SRC   := backends/mock/m3_mock_backend.c
SW_SRC     := backends/software/m3_software.c
GAME_SRC   := game/game_player.c game/game_camera.c game/game_world.c

TESTS := math scene geometry_material camera frame mock_backend software_render texture texture_render lighting_skybox resolution_specular shadow

.PHONY: all test test-webgl2 demo texture-demo specular-demo clean

all: test demo

test:
	@set -e; mkdir -p $(OUT); for t in $(TESTS); do \
	  echo "== $$t =="; \
	  $(CC) $(CFLAGS) $(CPPFLAGS) tests/test_$$t.c $(CORE_SRC) backends/mock/m3_mock_backend.c backends/software/m3_software.c $(LDLIBS) -o $(OUT)/test_$$t; $(OUT)/test_$$t; \
	done

demo: examples/cube_native/main.c $(CORE_SRC) backends/software/m3_software.c
	$(CC) $(CFLAGS) $(CPPFLAGS) -I . examples/cube_native/main.c backends/software/m3_software.c $(CORE_SRC) $(LDLIBS) -o $(OUT)/cube_native
	$(OUT)/cube_native 3 30 128 128 out

# Optional browser tests: see docs/WEBGL2_DEMO.md for dependencies.
test-webgl2:
	node tests/test_webgl2.mjs

texture-demo:
	$(CC) $(CFLAGS) $(CPPFLAGS) examples/texture_native/main.c $(SW_SRC) $(CORE_SRC) $(LDLIBS) -o $(OUT)/texture_native
	$(OUT)/texture_native

specular-demo:
	mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(CPPFLAGS) -I . examples/specular_native/main.c $(SW_SRC) $(CORE_SRC) $(LDLIBS) -o $(OUT)/specular_native
	$(OUT)/specular_native 640 360 2.0 $(OUT)/specular.ppm

shadow-demo:
	mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(CPPFLAGS) -I . examples/shadow_native/main.c $(SW_SRC) $(CORE_SRC) $(LDLIBS) -o $(OUT)/shadow_native
	$(OUT)/shadow_native 640 360 $(OUT)/shadow.ppm

player-demo:
	mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(CPPFLAGS) -I . examples/player_native/main.c $(SW_SRC) $(CORE_SRC) $(GAME_SRC) $(LDLIBS) -o $(OUT)/player_native

test-game:
	mkdir -p $(OUT)
	$(CC) $(CFLAGS) $(CPPFLAGS) -I . tests/test_game_player.c game/game_player.c $(LDLIBS) -o $(OUT)/test_game_player
	$(OUT)/test_game_player

clean:
	rm -rf $(OUT) texture.ppm out
