/* SPDX-License-Identifier: GPL-3.0-only */
/* myxandroid.cpp - JNI bridge for the Myoxmyox launcher (V0.1 skeleton).
 *
 * Reuses the same native core as the host build: package/ (parser),
 * character/, runtime/ and the mini3 software backend. Validation and the
 * game loop therefore behave identically to the host harness, minus the
 * fork(): the GameActivity already runs in its own Android process
 * (android:process=":game", ADR 0003).
 *
 * NOTE: this file is part of the Android skeleton. It is compiled by the CI
 * android job / anyone with the Android SDK+NDK; it was NOT compiled in the
 * development sandbox (no Android toolchain there). See docs/building.md.
 */
#include <jni.h>
#include <android/log.h>

#include "myx_package.h"
#include "myx_runtime.h"
#include "myx_game_api.h"
#include "myx_character.h"
#include "myx_character_store.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <dlfcn.h>
#include <sys/stat.h>
#include <unistd.h>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "myx", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "myx", __VA_ARGS__)

static std::string read_file(const char *path, bool *ok) {
    *ok = false;
    FILE *f = fopen(path, "rb");
    if (!f) return {};
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0) { fclose(f); return {}; }
    std::string buf((size_t)sz, '\0');
    size_t rd = fread(&buf[0], 1, (size_t)sz, f);
    fclose(f);
    if (rd != (size_t)sz) return {};
    *ok = true;
    return buf;
}

static std::string validate_path(const char *path) {
    bool ok = false;
    std::string buf = read_file(path, &ok);
    if (!ok) return "REJECTED: cannot read file";
    myx_package *pkg = nullptr;
    int ec = 0;
    int r = myx_package_open((const uint8_t *)buf.data(), buf.size(), MYX_HOST_ABI, &pkg, &ec);
    if (r != MYX_PKG_OK) {
        return std::string("REJECTED: ") + myx_package_strerror(ec);
    }
    std::string rep = std::string("VALID: id=") + myx_package_meta(pkg, "id") +
                      " name=" + myx_package_meta(pkg, "name") +
                      " abis=" + myx_package_meta(pkg, "abis");
    myx_package_close(pkg);
    return rep;
}

static void ensure_character_dir(const char *dir) {
    mkdir(dir, 0755);
    myx_character_store *st = myx_character_store_open(dir);
    if (st) {
        if (myx_character_store_count(st) == 0) {
            myx_character *c = myx_character_create("Player");
            myx_character_set_hat(c, MYX_HAT_COWBOY);
            myx_character_store_save(st, 0, c);
            myx_character_store_set_active(st, 0);
            myx_character_destroy(c);
        }
        myx_character_store_close(st);
    }
}

/* Full Install -> Launch -> Play -> Quit, in this (":game") process. */
static std::string run_game(const char *myxm_path, const char *lib_dir,
                            const char *save_root, const char *char_dir, int frames) {
    mkdir(save_root, 0755);
    ensure_character_dir(char_dir);

    bool ok = false;
    std::string buf = read_file(myxm_path, &ok);
    if (!ok) return "PACKAGE REJECTED: cannot read file";
    myx_package *pkg = nullptr;
    int ec = 0;
    if (myx_package_open((const uint8_t *)buf.data(), buf.size(), MYX_HOST_ABI, &pkg, &ec) != MYX_PKG_OK) {
        return std::string("PACKAGE REJECTED: ") + myx_package_strerror(ec);
    }

    /* Extract the host-ABI library into the app-private code cache (ADR 0001). */
    const uint8_t *lib = nullptr; size_t lib_len = 0; const char *soname = nullptr; uint16_t ea = 0;
    if (!myx_package_binary(pkg, MYX_HOST_ABI, &lib, &lib_len, &soname, &ea)) {
        myx_package_close(pkg);
        return "PACKAGE REJECTED: no binary for this device ABI";
    }
    mkdir(lib_dir, 0755);
    std::string lib_path = std::string(lib_dir) + "/" + soname;
    FILE *lf = fopen(lib_path.c_str(), "wb");
    if (!lf || fwrite(lib, 1, lib_len, lf) != lib_len) {
        if (lf) fclose(lf);
        myx_package_close(pkg);
        return "LAUNCH FAILED: cannot extract library";
    }
    fclose(lf);

    std::string game_id = myx_package_meta(pkg, "id") ? myx_package_meta(pkg, "id") : "game";
    myx_package_close(pkg);

    void *handle = dlopen(lib_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        return std::string("LAUNCH FAILED: dlopen: ") + dlerror();
    }
    myx_game_entry_fn entry_fn = (myx_game_entry_fn)dlsym(handle, MYX_GAME_ENTRY_SYMBOL);
    if (!entry_fn) {
        dlclose(handle);
        return "LAUNCH FAILED: no entry symbol";
    }
    myx_game_entry *entry = entry_fn();
    if (!entry || entry->entry_abi_version > MYX_ENTRY_ABI_VERSION) {
        dlclose(handle);
        return "LAUNCH FAILED: unsupported entry ABI";
    }

    myx_runtime_install_crash_handler(game_id.c_str(),
                                      (std::string(save_root) + "/crash.log").c_str());

    myx_runtime *rt = myx_runtime_create(save_root, char_dir);
    if (!rt) { dlclose(handle); return "LAUNCH FAILED: runtime"; }
    myx_runtime_load_active_character(rt);
    myx_runtime_set_game_id(rt, entry->game_id ? entry->game_id : "game");

    const myx_game_api *api = myx_runtime_api(rt);
    if (entry->on_init) entry->on_init(nullptr, api);

    int last_vis = 0;
    for (int i = 0; i < frames; i++) {
        /* scripted input for the skeleton: walk forward */
        myx_runtime_set_move(rt, 1.0f, 0.0f);
        int vis = myx_runtime_tick(rt, entry, nullptr, 1.0 / 60.0);
        if (vis >= 0) last_vis = vis;
    }
    if (entry->on_shutdown) entry->on_shutdown(nullptr, api);

    char rep[256];
    snprintf(rep, sizeof(rep), "RESULT ok frames=%d visible_pixels=%d", frames, last_vis);
    myx_runtime_destroy(rt);
    dlclose(handle);
    return rep;
}

/* ---------------- JNI exports ---------------- */

extern "C" {

JNIEXPORT jstring JNICALL
Java_org_myoxmyox_launcher_MyxNative_validatePackage(JNIEnv *env, jobject, jstring path) {
    const char *p = env->GetStringUTFChars(path, nullptr);
    std::string rep = validate_path(p);
    env->ReleaseStringUTFChars(path, p);
    return env->NewStringUTF(rep.c_str());
}

JNIEXPORT jstring JNICALL
Java_org_myoxmyox_launcher_MyxNative_runGame(JNIEnv *env, jobject,
                                             jstring myxm, jstring libdir,
                                             jstring saveroot, jstring chardir, jint frames) {
    const char *p = env->GetStringUTFChars(myxm, nullptr);
    const char *ld = env->GetStringUTFChars(libdir, nullptr);
    const char *sr = env->GetStringUTFChars(saveroot, nullptr);
    const char *cd = env->GetStringUTFChars(chardir, nullptr);
    std::string rep = run_game(p, ld, sr, cd, frames ? frames : 120);
    env->ReleaseStringUTFChars(myxm, p);
    env->ReleaseStringUTFChars(libdir, ld);
    env->ReleaseStringUTFChars(saveroot, sr);
    env->ReleaseStringUTFChars(chardir, cd);
    LOGI("%s", rep.c_str());
    return env->NewStringUTF(rep.c_str());
}

} /* extern "C" */
