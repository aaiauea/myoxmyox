/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * host_launcher.cpp - Desktop harness / launcher for Myoxmyox V0.1.
 *
 * Drives the core loop on the host (no GPU/display needed; mini3 software
 * backend renders to an in-memory framebuffer, exported as PNG):
 *   install (validate + extract native binary) -> launch (dlopen + run in a
 *   SUPERVISED CHILD PROCESS, see ADR 0003) -> play (fixed-timestep loop with
 *   scripted input) -> quit (clean shutdown).
 *
 * The game .so is dlopen'd in a fork()ed child so a crash (segfault/abort) in
 * untrusted game code cannot take the harness down; the parent waitpid()s and
 * reports "GAME CRASHED (signal N)" plus the crash-log path on failure.
 *
 * Also supports --check: validate a .myxm and print the specific rejection
 * reason (corrupt / incompatible API / missing ABI), which is what the
 * launcher UI surfaces to the user. Exit codes:
 *   0 ok | 1 usage | 2 io error | 3 package rejected | 4 launch failure
 *   5 game crashed (child died on a signal) | 6 game returned error
 */
#include "myx_runtime.h"
#include "myx_game_api.h"
#include "myx_package.h"
#include "sha256.h"
#include "myx_character.h"
#include "myx_character_store.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <dlfcn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <dirent.h>
#include <sys/wait.h>
#include <unistd.h>
#include "myx_platform_services.h"
#include "myx_platform_module.h"
#include "myx_platform_process.h"
#include "myx_platform_posix.h"

static void mkdir_one(const char *path) {
    mkdir(path, 0755); /* best-effort; ignore EEXIST */
}

/* Ensure an active character exists in `char_dir` (creates a default if empty). */
static void ensure_character(const char *char_dir) {
    mkdir_one(char_dir);
    myx_character_store *st = myx_character_store_open(char_dir);
    if (!st) return;
    if (myx_character_store_count(st) == 0) {
        myx_character *c = myx_character_create("Player");
        myx_character_set_hat(c, MYX_HAT_COWBOY);
        myx_character_store_save(st, 0, c);
        myx_character_store_set_active(st, 0);
        myx_character_destroy(c);
    }
    myx_character_store_close(st);
}

/* A declared, bundled dependency: extracted to disk by the parent, preloaded by
 * the child (RTLD_GLOBAL) so the game's DT_NEEDED entry resolves to it by soname. */
struct dep_load {
    std::string name, version, license, soname, path, digest;
};

/* Print the license and dependency declarations of a validated package. */
static void print_declarations(const myx_package *pkg) {
    if (myx_package_schema(pkg) < MYX_PKG_SCHEMA_V2) {
        printf("License: not declared (V0.1 package)\n");
        return;
    }
    printf("License: %s\n", myx_package_license(pkg));
    if (myx_package_license_file(pkg))
        printf("License file: resource %s\n", myx_package_license_file(pkg));
    size_t n = myx_package_dep_count(pkg);
    printf("Dependencies: %zu\n", n);
    for (size_t i = 0; i < n; i++) {
        const char *name, *ver, *lic, *so;
        if (!myx_package_dep(pkg, i, &name, &ver, &lic, &so)) continue;
        printf("  dependency %s %s license=%s soname=%s (bundled)\n", name, ver, lic, so);
    }
}

/* Remove the regular files and symbolic links directly inside `dir`. Earlier
 * runs may have left them (a previous package's dependency, or a file replaced
 * on disk), and none of them may be loaded. Symlinks are unlinked, never
 * followed, so nothing outside `dir` is touched. Subdirectories are left alone:
 * the launcher never loads from them, and a directory sitting on a dependency's
 * path makes that extraction fail. */
static void clear_dir_files(const std::string &dir) {
    DIR *d = opendir(dir.c_str());
    if (!d) return;
    while (struct dirent *e = readdir(d)) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        std::string p = dir + "/" + e->d_name;
        struct stat st;
        if (lstat(p.c_str(), &st) != 0) continue;
        if (S_ISREG(st.st_mode) || S_ISLNK(st.st_mode)) unlink(p.c_str());
    }
    closedir(d);
}

/* Read a whole file back from disk (used to verify an extracted dependency). */
static bool read_back(const std::string &path, std::vector<uint8_t> &out) {
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    out.clear();
    uint8_t buf[65536];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) out.insert(out.end(), buf, buf + n);
    bool ok = !ferror(f);
    fclose(f);
    return ok;
}

static std::string hex_digest(const uint8_t *data, size_t len) {
    uint8_t h[MYX_SHA256_DIGEST_SIZE];
    myx_sha256(data, len, h);
    static const char *hx = "0123456789abcdef";
    std::string out;
    for (size_t i = 0; i < sizeof h; i++) { out += hx[h[i] >> 4]; out += hx[h[i] & 15]; }
    return out;
}

/* Write each bundled dependency to <save_root>/deps/<soname>, after clearing
 * stale files from earlier runs. Declaration order is kept: the metadata has no
 * dependency graph, so the launcher loads in the order `deps` lists them. */
static bool extract_dependencies(const myx_package *pkg, const char *save_root,
                                 std::vector<dep_load> &out) {
    size_t n = myx_package_dep_count(pkg);
    std::string dir = std::string(save_root) + "/deps";
    mkdir_one(dir.c_str());
    clear_dir_files(dir);
    if (n == 0) return true;
    for (size_t i = 0; i < n; i++) {
        const char *name, *ver, *lic, *so;
        if (!myx_package_dep(pkg, i, &name, &ver, &lic, &so)) return false;
        const uint8_t *data = nullptr; size_t len = 0;
        std::string res = std::string(MYX_PKG_DEP_RES_PREFIX) + name;
        if (!myx_package_resource(pkg, res.c_str(), &data, &len, nullptr)) {
            fprintf(stderr, "dependency '%s': bundled payload missing\n", name);
            return false;
        }
        dep_load d;
        d.name = name; d.version = ver; d.license = lic; d.soname = so;
        d.path = dir + "/" + so;
        unlink(d.path.c_str());   /* never write through a stale entry */
        FILE *f = fopen(d.path.c_str(), "wb");
        if (!f) { fprintf(stderr, "cannot write dependency %s\n", d.path.c_str()); return false; }
        size_t w = fwrite(data, 1, len, f);
        int closed = fclose(f);
        if (w != len || closed != 0) {
            fprintf(stderr, "short write for dependency %s\n", d.path.c_str());
            return false;
        }
        /* Verify what is on disk before anything loads it: re-read the extracted
         * file and require it to match the package payload byte for byte. The
         * digest reported is that of the extracted file. */
        std::vector<uint8_t> back;
        if (!read_back(d.path, back) || back.size() != len ||
            (len && memcmp(back.data(), data, len) != 0)) {
            fprintf(stderr, "dependency '%s': extracted file %s does not match the package\n",
                    name, d.path.c_str());
            return false;
        }
        d.digest = hex_digest(back.data(), back.size());
        printf("Extracted dependency '%s' (%zu bytes, sha256 of extracted file %s)\n",
               name, back.size(), d.digest.c_str());
        out.push_back(d);
    }
    return true;
}

/* Character customization overrides for this run (harness/testing aid): the
 * avatar body shape and hat are changed on the active character loaded from
 * the character store. Not persisted. */
struct char_options {
    int body_set = 0;
    myx_body_shape body = { 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f };
    int hat = -1; /* -1 keeps the stored hat */
};

static int parse_hat_name(const char *name) {
    if (!name) return -1;
    if (strcmp(name, "none") == 0) return MYX_HAT_NONE;
    if (strcmp(name, "cowboy") == 0) return MYX_HAT_COWBOY;
    if (strcmp(name, "head_cube") == 0) return MYX_HAT_HEAD_CUBE;
    if (strcmp(name, "top_hat") == 0) return MYX_HAT_TOP_HAT;
    if (strcmp(name, "cap") == 0) return MYX_HAT_CAP;
    if (strcmp(name, "crown") == 0) return MYX_HAT_CROWN;
    return -1;
}

static void apply_char_options(myx_runtime *rt, const char_options &co) {
    if (!rt) return;
    const myx_game_api *api = myx_runtime_api(rt);
    if (!api || !api->get_active_character) return;
    const myx_character *c = api->get_active_character();
    if (!c) return;
    if (co.body_set) myx_character_set_body_shape(const_cast<myx_character *>(c), &co.body);
    if (co.hat >= 0) myx_character_set_hat(const_cast<myx_character *>(c), (myx_hat)co.hat);
    myx_body_shape cur;
    myx_character_get_body_shape(c, &cur);
    printf("Character: hat=%d body h=%.2f w=%.2f d=%.2f head=%.2f arms=%.2f legs=%.2f\n",
           (int)myx_character_hat(c), (double)cur.height, (double)cur.width,
           (double)cur.depth, (double)cur.head, (double)cur.arms, (double)cur.legs);
}

/* Runs INSIDE the forked child: dlopen the game, drive the loop, exit.
 * Returns the child exit code (0 on success). */
static int run_game_child(const char *lib_path, int frames, const char *out_png,
                          const char *save_root, const char *char_dir,
                          const char *game_id_for_log,
                          const std::vector<dep_load> &deps,
                          int width, int height, float density,
                          const char_options &co) {
    myx_runtime_install_crash_handler(game_id_for_log,
                                     (std::string(save_root) + "/crash.log").c_str());

    for (const dep_load &d : deps) {
        void *dh = dlopen(d.path.c_str(), RTLD_NOW | RTLD_GLOBAL);
        if (!dh) {
            fprintf(stderr, "dependency '%s' (%s) failed to load: %s\n",
                    d.name.c_str(), d.soname.c_str(), dlerror());
            return 4;
        }
        printf("Loaded dependency '%s' %s (%s, license %s, sha256 %s)\n",
               d.name.c_str(), d.version.c_str(), d.soname.c_str(), d.license.c_str(),
               d.digest.c_str());
    }
    fflush(stdout);

    void *handle = dlopen(lib_path, RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        fprintf(stderr, "dlopen failed: %s\n", dlerror());
        return 4;
    }
    myx_game_entry_fn entry_fn = (myx_game_entry_fn)dlsym(handle, MYX_GAME_ENTRY_SYMBOL);
    if (!entry_fn) {
        fprintf(stderr, "no %s symbol\n", MYX_GAME_ENTRY_SYMBOL);
        dlclose(handle);
        return 4;
    }
    myx_game_entry_info *entry = entry_fn();
    if (!entry || entry->entry_abi_version > MYX_ENTRY_ABI_VERSION) {
        fprintf(stderr, "unsupported entry ABI\n");
        dlclose(handle);
        return 4;
    }

    myx_runtime *rt = myx_runtime_create(save_root, char_dir);
    if (!rt) { dlclose(handle); return 4; }
    myx_runtime_load_active_character(rt);
    apply_char_options(rt, co);
    myx_runtime_set_game_id(rt, entry->game_id ? entry->game_id : "game");
    if (width > 0 && height > 0) {
        if (myx_runtime_resize(rt, width, height) != 0)
            fprintf(stderr, "warning: could not resize framebuffer to %dx%d; keeping %dx%d\n",
                    width, height, myx_runtime_width(rt), myx_runtime_height(rt));
    }
    if (density > 0.0f) {
        if (myx_runtime_set_display_density(rt, density) != 0)
            fprintf(stderr, "warning: invalid display density %.3f ignored\n", (double)density);
    }
    {
        myx_display_info info;
        if (myx_runtime_display_info_get(rt, &info) == 0)
            printf("Display: physical %dx%d, logical %dx%d, density %.2f, aspect %.4f\n",
                   info.physical_width, info.physical_height, info.logical_width,
                   info.logical_height, (double)info.density, (double)info.aspect);
    }

    printf("Launching '%s' (%s) v%u.%u.%u\n",
           entry->display_name ? entry->display_name : "?",
           entry->game_id ? entry->game_id : "?",
           entry->version_major, entry->version_minor, entry->version_patch);
    fflush(stdout);

    /* user data for the game (the game may keep its own state too) */
    struct { float x, z, h; int init; } user_state;
    memset(&user_state, 0, sizeof(user_state));
    const myx_game_api *api = myx_runtime_api(rt);

    if (entry->on_init) entry->on_init(&user_state, api);

    int last_vis = 0;
    for (int i = 0; i < frames; i++) {
        /* scripted "touch" input: walk forward first half, strafe second half */
        if (i < frames / 2) { myx_runtime_set_move(rt, 1.0f, 0.0f); }
        else                { myx_runtime_set_move(rt, 0.0f, 1.0f); }
        /* Headless runs use a fixed delta so screenshots are reproducible; the
         * runtime treats it exactly like a measured frame delta (game update,
         * automatic physics stepping and get_delta_time all use it). */
        int vis = myx_runtime_tick(rt, entry, &user_state, 1.0 / 60.0);
        if (vis >= 0) last_vis = vis;
    }

    if (entry->on_shutdown) entry->on_shutdown(&user_state, api);

    if (out_png) myx_runtime_write_screenshot(rt, out_png);

    char *diag = myx_runtime_diagnostics(rt);
    if (diag) { printf("%s", diag); free(diag); }

    printf("RESULT ok frames=%d visible_pixels=%d screenshot=%s\n",
           frames, last_vis, out_png ? out_png : "(none)");
    fflush(stdout);

    myx_runtime_destroy(rt);
    dlclose(handle);
    return 0;
}

/* Parent side: validate + extract the package, fork, supervise the child. */
static int run_game(const char *myxm_path, int frames, const char *out_png,
                    const char *save_root, const char *char_dir,
                    int width, int height, float density, const char_options &co) {
    mkdir_one(save_root);
    mkdir_one(char_dir);

    FILE *f = fopen(myxm_path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", myxm_path); return 2; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return 2; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return 2; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(buf); return 2; }
    fclose(f);

    myx_package *pkg = nullptr; int ec = 0;
    int o = myx_package_open(buf, (size_t)sz, MYX_HOST_ABI, &pkg, &ec);
    if (o != 0) {
        fprintf(stderr, "PACKAGE REJECTED: %s (code %d)\n", myx_package_strerror(ec), ec);
        free(buf); return 3;
    }
    printf("Installed '%s' (%s) v%s -- min_api=%s abis=%s\n",
           myx_package_meta(pkg, "name"), myx_package_meta(pkg, "id"),
           myx_package_meta(pkg, "version"),
           myx_package_meta(pkg, "min_api"), myx_package_meta(pkg, "abis"));
    print_declarations(pkg);
    fflush(stdout);

    /* extract native binary for host ABI */
    const uint8_t *lib = nullptr; size_t lib_len = 0; const char *soname = nullptr; uint16_t ea = 0;
    if (!myx_package_binary(pkg, MYX_HOST_ABI, &lib, &lib_len, &soname, &ea)) {
        fprintf(stderr, "no binary for host ABI\n"); free(buf); myx_package_close(pkg); return 3;
    }
    std::string tmp = std::string(save_root) + "/__game.so";
    FILE *lf = fopen(tmp.c_str(), "wb");
    if (!lf) { fprintf(stderr, "cannot write temp .so\n"); free(buf); myx_package_close(pkg); return 3; }
    size_t w = fwrite(lib, 1, lib_len, lf);
    fclose(lf);
    if (w != lib_len) { free(buf); myx_package_close(pkg); return 3; }

    /* schema 2: extract bundled dependencies (validated by myx_package_open) */
    std::vector<dep_load> deps;
    if (!extract_dependencies(pkg, save_root, deps)) {
        myx_package_close(pkg); free(buf); return 3;
    }

    std::string game_id = myx_package_meta(pkg, "id") ? myx_package_meta(pkg, "id") : "game";
    myx_package_close(pkg);
    free(buf);

    ensure_character(char_dir);

    /* Isolation (ADR 0003): run the untrusted game in a forked child. */
    fflush(nullptr);
    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return 4;
    }
    if (pid == 0) {
        /* child: _exit so atexit handlers/destructors of the parent state are
         * not run twice */
        int rc = run_game_child(tmp.c_str(), frames, out_png, save_root, char_dir,
                                game_id.c_str(), deps, width, height, density, co);
        _exit(rc);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) {
        perror("waitpid");
        return 4;
    }
    if (WIFSIGNALED(status)) {
        fprintf(stderr, "GAME CRASHED: signal %d (crash log: %s/crash.log)\n",
                WTERMSIG(status), save_root);
        return 5;
    }
    int code = WIFEXITED(status) ? WEXITSTATUS(status) : 6;
    if (code != 0) {
        fprintf(stderr, "GAME FAILED: child exit code %d\n", code);
        return 6;
    }
    printf("Game finished cleanly.\n");
    return 0;
}

static int check_package(const char *myxm_path, int abi) {
    FILE *f = fopen(myxm_path, "rb");
    if (!f) { fprintf(stderr, "cannot open %s\n", myxm_path); return 2; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return 2; }
    uint8_t *buf = (uint8_t *)malloc((size_t)sz);
    if (!buf) { fclose(f); return 2; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(buf); return 2; }
    fclose(f);
    myx_package *pkg = nullptr; int ec = 0;
    int o = myx_package_open(buf, (size_t)sz, abi, &pkg, &ec);
    if (o == 0) {
        printf("VALID package: id=%s name=%s min_api=%s abis=%s\n",
               myx_package_meta(pkg, "id"), myx_package_meta(pkg, "name"),
               myx_package_meta(pkg, "min_api"), myx_package_meta(pkg, "abis"));
        print_declarations(pkg);
        myx_package_close(pkg); free(buf); return 0;
    }
    printf("REJECTED: %s (code %d)\n", myx_package_strerror(ec), ec);
    free(buf); return 1;
}

int main(int argc, char **argv) {
    myx::posix::install_platform_services();
    std::string mode, target, out, save_root = "/tmp/myox_saves", char_dir = "/tmp/myox_chars";
    int frames = 120, abi = MYX_HOST_ABI;
    int width = 0, height = 0;
    float density = 0.0f;
    char_options co;
    auto set_body_field = [&](int idx, float v) { co.body_set = 1; ((float *)&co.body)[idx] = v; };
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a == "--run" && i + 1 < argc) { mode = "run"; target = argv[++i]; }
        else if (a == "--check" && i + 1 < argc) { mode = "check"; target = argv[++i]; }
        else if (a == "--frames" && i + 1 < argc) { frames = atoi(argv[++i]); }
        else if (a == "--out" && i + 1 < argc) { out = argv[++i]; }
        else if (a == "--save-root" && i + 1 < argc) { save_root = argv[++i]; }
        else if (a == "--char-dir" && i + 1 < argc) { char_dir = argv[++i]; }
        else if (a == "--abi" && i + 1 < argc) { abi = atoi(argv[++i]); }
        else if (a == "--width" && i + 1 < argc) { width = atoi(argv[++i]); }
        else if (a == "--height" && i + 1 < argc) { height = atoi(argv[++i]); }
        else if (a == "--density" && i + 1 < argc) { density = (float)atof(argv[++i]); }
        else if (a == "--char-height" && i + 1 < argc) { set_body_field(MYX_BODY_HEIGHT, (float)atof(argv[++i])); }
        else if (a == "--char-width" && i + 1 < argc) { set_body_field(MYX_BODY_WIDTH, (float)atof(argv[++i])); }
        else if (a == "--char-depth" && i + 1 < argc) { set_body_field(MYX_BODY_DEPTH, (float)atof(argv[++i])); }
        else if (a == "--char-head" && i + 1 < argc) { set_body_field(MYX_BODY_HEAD, (float)atof(argv[++i])); }
        else if (a == "--char-arms" && i + 1 < argc) { set_body_field(MYX_BODY_ARMS, (float)atof(argv[++i])); }
        else if (a == "--char-legs" && i + 1 < argc) { set_body_field(MYX_BODY_LEGS, (float)atof(argv[++i])); }
        else if (a == "--char-hat" && i + 1 < argc) {
            int h = parse_hat_name(argv[++i]);
            if (h < 0) { fprintf(stderr, "unknown hat name: %s\n", argv[i]); return 1; }
            co.hat = h;
        }
    }
    if (mode == "run")    return run_game(target.c_str(), frames, out.c_str(), save_root.c_str(), char_dir.c_str(), width, height, density, co);
    if (mode == "check")  return check_package(target.c_str(), abi);
    fprintf(stderr, "usage: host_launcher --run <game.myxm> [--frames N] [--out shot.png] [--save-root D] [--char-dir D]\n"
                    "                            [--width W --height H] [--density F]\n"
                    "                            [--char-height H --char-width W --char-depth D]\n"
                    "                            [--char-head S --char-arms A --char-legs L]\n"
                    "                            [--char-hat none|cowboy|head_cube|top_hat|cap|crown]\n"
                    "       host_launcher --check <game.myxm> [--abi N]\n"
                    "exit codes: 0 ok, 1 usage, 2 io, 3 package rejected, 4 launch failure, 5 crashed, 6 game error\n");
    return 1;
}
