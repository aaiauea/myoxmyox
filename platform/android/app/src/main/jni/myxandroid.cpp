/* SPDX-License-Identifier: GPL-3.0-only */
/* myxandroid.cpp - JNI bridge for the Myoxmyox Android launcher.
 *
 * Reuses the same native core as the host build: package/ (parser),
 * character/, runtime/ and Mini3. Validation and the game loop therefore
 * behave identically to the host harness, minus the fork(): the GameActivity
 * already runs in its own Android process (android:process=":game", ADR 0003).
 *
 * This bridge exposes a session-oriented API: load a .myxm, tick the game at a
 * caller-controlled cadence, present through EGL/GLES3 when available, or read
 * the portable RGBA framebuffer into an Android Bitmap after a CPU fallback,
 * and forward touch/input state.
 */
#include <jni.h>
#include <android/log.h>
#include <android/bitmap.h>

#include "myx_package.h"
#include "myx_runtime.h"
#include "myx_game_api.h"
#include "myx_character.h"
#include "myx_character_store.h"
#include "android_gles.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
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
    if (!path || !*path) return "REJECTED: invalid path";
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
    if (!dir || !*dir) return;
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

static std::string get_jstring(JNIEnv *env, jstring s) {
    if (!env || !s) return {};
    const char *p = env->GetStringUTFChars(s, nullptr);
    if (!p) return {};
    std::string out(p);
    env->ReleaseStringUTFChars(s, p);
    return out;
}

/* ---------------- session state ---------------- */

struct MyxSession {
    myx_runtime *rt = nullptr;
    void *game_handle = nullptr;
    myx_game_entry_info *entry = nullptr;
    std::string game_id;
    std::string save_root;
    int width = 0;
    int height = 0;
    bool paused = false;
};

static MyxSession g_session;
static std::mutex g_session_mu;
static MyxAndroidGles *g_graphics = nullptr;
static std::thread::id g_graphics_thread;

/* Surface-change requests from the UI thread. They are queued here and applied
 * on the render thread at the start of the next tick, because EGL/GLES work
 * and the GLES backend's framebuffer live on that thread. */
static int g_pending_width = 0;    /* 0 = no pending resize */
static int g_pending_height = 0;
static float g_pending_density = 0.0f; /* <= 0 = no pending density change */

/* Apply queued surface changes on the render thread. Returns 0 on success. */
static int apply_pending_surface_locked() {
    int w = g_pending_width, h = g_pending_height;
    float density = g_pending_density;
    g_pending_width = g_pending_height = 0;
    g_pending_density = 0.0f;
    int result = 0;
    if (!g_session.rt) return 0;
    if (w > 0 && h > 0) {
        if (myx_runtime_resize(g_session.rt, w, h) == 0) {
            g_session.width = w;
            g_session.height = h;
            if (g_graphics && myx_android_gles_active(g_graphics)) {
                if (myx_android_gles_resize(g_graphics, w, h))
                    LOGI("GLES target resized to %dx%d", w, h);
                else
                    LOGI("GLES resize to %dx%d deferred/failed", w, h);
            }
        } else {
            LOGE("Runtime resize to %dx%d failed", w, h);
            result = -1;
        }
    }
    if (density > 0.0f) {
        if (myx_runtime_set_display_density(g_session.rt, density) != 0)
            LOGE("Display density %.3f rejected", (double)density);
    }
    return result;
}

/* EGL can be current on only one thread. All GPU initialization, presentation
 * and teardown therefore happens on the render thread which owns g_graphics. */
static int shutdown_graphics_locked() {
    if (g_graphics && myx_android_gles_active(g_graphics) &&
        g_graphics_thread != std::this_thread::get_id()) {
        LOGE("Refusing to destroy EGL from a non-render thread");
        return -1;
    }
    if (g_session.rt && myx_runtime_backend_is_gpu(g_session.rt) &&
        myx_runtime_set_software_backend(g_session.rt) != 0) {
        LOGE("Could not select software before EGL teardown");
        return -1;
    }
    if (g_graphics) {
        /* destroy() also performs the EGL shutdown. The runtime has already
         * released GPU resources and selected software, so this is deterministic
         * and does not leave a graphics object or context alive afterward. */
        myx_android_gles_destroy(g_graphics);
        g_graphics = nullptr;
    }
    g_graphics_thread = {};
    return 0;
}

static int shutdown_session_locked() {
    if (shutdown_graphics_locked() != 0) return -1;
    if (g_session.entry && g_session.rt) {
        const myx_game_api *api = myx_runtime_api(g_session.rt);
        if (api && g_session.entry->on_shutdown) {
            g_session.entry->on_shutdown(nullptr, api);
        }
    }
    if (g_session.rt) {
        myx_runtime_destroy(g_session.rt);
        g_session.rt = nullptr;
    }
    if (g_session.game_handle) {
        dlclose(g_session.game_handle);
        g_session.game_handle = nullptr;
    }
    g_session.entry = nullptr;
    g_session.game_id.clear();
    g_session.save_root.clear();
    g_session.width = 0;
    g_session.height = 0;
    g_session.paused = false;
    g_pending_width = g_pending_height = 0;
    g_pending_density = 0.0f;
    return 0;
}

static std::string load_game_locked(const char *myxm_path, const char *lib_dir,
                                    const char *save_root, const char *char_dir) {
    if (shutdown_session_locked() != 0) return "ERROR: graphics context is busy";

    if (!myxm_path || !lib_dir || !save_root || !char_dir) {
        return "ERROR: invalid arguments";
    }

    mkdir(save_root, 0755);
    ensure_character_dir(char_dir);

    bool ok = false;
    std::string buf = read_file(myxm_path, &ok);
    if (!ok) return "ERROR: cannot read file";
    myx_package *pkg = nullptr;
    int ec = 0;
    if (myx_package_open((const uint8_t *)buf.data(), buf.size(), MYX_HOST_ABI, &pkg, &ec) != MYX_PKG_OK) {
        return std::string("ERROR: ") + myx_package_strerror(ec);
    }

    /* Extract the host-ABI library into the app-private code cache (ADR 0001). */
    const uint8_t *lib = nullptr; size_t lib_len = 0; const char *soname = nullptr; uint16_t ea = 0;
    if (!myx_package_binary(pkg, MYX_HOST_ABI, &lib, &lib_len, &soname, &ea)) {
        myx_package_close(pkg);
        return "ERROR: no binary for this device ABI";
    }
    mkdir(lib_dir, 0755);
    std::string lib_path = std::string(lib_dir) + "/" + soname;
    FILE *lf = fopen(lib_path.c_str(), "wb");
    if (!lf || fwrite(lib, 1, lib_len, lf) != lib_len) {
        if (lf) fclose(lf);
        myx_package_close(pkg);
        return "ERROR: cannot extract library";
    }
    fclose(lf);

    std::string game_id = myx_package_meta(pkg, "id") ? myx_package_meta(pkg, "id") : "game";
    myx_package_close(pkg);

    void *handle = dlopen(lib_path.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!handle) {
        return std::string("ERROR: dlopen: ") + dlerror();
    }
    myx_game_entry_fn entry_fn = (myx_game_entry_fn)dlsym(handle, MYX_GAME_ENTRY_SYMBOL);
    if (!entry_fn) {
        dlclose(handle);
        return "ERROR: no entry symbol";
    }
    myx_game_entry_info *entry = entry_fn();
    if (!entry || entry->entry_abi_version > MYX_ENTRY_ABI_VERSION) {
        dlclose(handle);
        return "ERROR: unsupported entry ABI";
    }

    myx_runtime_install_crash_handler(game_id.c_str(),
                                      (std::string(save_root) + "/crash.log").c_str());

    myx_runtime *rt = myx_runtime_create(save_root, char_dir);
    if (!rt) {
        dlclose(handle);
        return "ERROR: runtime create failed";
    }
    myx_runtime_load_active_character(rt);
    myx_runtime_set_game_id(rt, entry->game_id ? entry->game_id : "game");

    const myx_game_api *api = myx_runtime_api(rt);
    if (entry->on_init) entry->on_init(nullptr, api);

    g_session.rt = rt;
    g_session.game_handle = handle;
    g_session.entry = entry;
    g_session.game_id = game_id;
    g_session.save_root = save_root;
    g_session.width = myx_runtime_width(rt);
    g_session.height = myx_runtime_height(rt);
    g_session.paused = false;

    char msg[128];
    snprintf(msg, sizeof(msg), "OK %dx%d", g_session.width, g_session.height);
    LOGI("Loaded game %s (%s)", entry->display_name ? entry->display_name : "?", msg);
    return msg;
}

/* ---------------- JNI exports ---------------- */

extern "C" {

JNIEXPORT jstring JNICALL
Java_org_myoxmyox_launcher_MyxNative_validatePackage(JNIEnv *env, jobject, jstring path) {
    std::string p = get_jstring(env, path);
    std::string rep = validate_path(p.c_str());
    return env->NewStringUTF(rep.c_str());
}

JNIEXPORT jstring JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeLoadGame(JNIEnv *env, jobject,
                                                    jstring myxm, jstring libdir,
                                                    jstring saveroot, jstring chardir) {
    std::string p = get_jstring(env, myxm);
    std::string ld = get_jstring(env, libdir);
    std::string sr = get_jstring(env, saveroot);
    std::string cd = get_jstring(env, chardir);
    std::string rep;
    if (p.empty() || ld.empty() || sr.empty() || cd.empty()) {
        rep = "ERROR: invalid arguments";
    } else {
        std::lock_guard<std::mutex> lock(g_session_mu);
        rep = load_game_locked(p.c_str(), ld.c_str(), sr.c_str(), cd.c_str());
    }
    LOGI("nativeLoadGame: %s", rep.c_str());
    return env->NewStringUTF(rep.c_str());
}

JNIEXPORT jboolean JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeGraphicsInitialize(JNIEnv *env, jobject,
                                                               jobject surface) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt) return JNI_FALSE;
    if (g_graphics && myx_android_gles_active(g_graphics)) {
        return g_graphics_thread == std::this_thread::get_id() &&
               myx_runtime_backend_is_gpu(g_session.rt) ? JNI_TRUE : JNI_FALSE;
    }
    if (!g_graphics) g_graphics = myx_android_gles_create();
    if (!g_graphics) return JNI_FALSE;
    if (!myx_android_gles_initialize(g_graphics, env, surface,
                                     g_session.width, g_session.height)) {
        myx_android_gles_destroy(g_graphics);
        g_graphics = nullptr;
        return JNI_FALSE;
    }
    MyxRendererBackend description = myx_android_gles_backend(g_graphics);
    if (myx_runtime_set_backend(g_session.rt, &description) != 0) {
        LOGE("Could not install GLES backend; selecting software renderer");
        /* set_backend leaves the previous device active on failure. That may
         * be an earlier GPU device, so explicitly select software before any
         * EGL/GLES object is destroyed. If that transition fails, keep the
         * context alive rather than invalidating a live GPU resource cache. */
        if (myx_runtime_set_software_backend(g_session.rt) != 0) {
            LOGE("Could not select software; retaining the EGL context");
            return JNI_FALSE;
        }
        myx_android_gles_destroy(g_graphics);
        g_graphics = nullptr;
        g_graphics_thread = {};
        return JNI_FALSE;
    }
    g_graphics_thread = std::this_thread::get_id();
    LOGI("Using %s", myx_runtime_backend_name(g_session.rt));
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeGraphicsShutdown(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (shutdown_graphics_locked() != 0)
        LOGE("EGL shutdown deferred because it is owned by another thread");
}

JNIEXPORT jboolean JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeUsesGpu(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    return g_graphics && myx_android_gles_active(g_graphics) &&
           myx_runtime_backend_is_gpu(g_session.rt) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeTick(JNIEnv *, jobject, jdouble dtSeconds) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt || !g_session.entry || g_session.paused) return -1;
    /* Surface resizes/density changes queued by the UI thread take effect on
     * the render thread, before the frame is rendered. */
    apply_pending_surface_locked();
    int result = (jint)myx_runtime_tick(g_session.rt, g_session.entry, nullptr,
                                        (double)dtSeconds);
    if (result < 0 && g_graphics && myx_android_gles_active(g_graphics) &&
        myx_runtime_backend_is_gpu(g_session.rt)) {
        /* Do not repeat on_update/on_render. Present the already-built scene
         * through software after the GPU failure, then let Kotlin use Canvas. */
        if (shutdown_graphics_locked() == 0)
            result = (jint)myx_runtime_present(g_session.rt);
    }
    return result;
}

JNIEXPORT jboolean JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeReadFrame(JNIEnv *env, jobject, jobject bitmap) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt || g_session.width <= 0 || g_session.height <= 0) return JNI_FALSE;

    AndroidBitmapInfo info;
    if (AndroidBitmap_getInfo(env, bitmap, &info) != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;
    if (info.format != ANDROID_BITMAP_FORMAT_RGBA_8888) return JNI_FALSE;
    if ((int)info.width != g_session.width || (int)info.height != g_session.height) return JNI_FALSE;

    void *pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) != ANDROID_BITMAP_RESULT_SUCCESS) return JNI_FALSE;

    bool ok = false;
    if (info.stride == info.width * 4) {
        ok = myx_runtime_read_pixels(g_session.rt, (uint8_t *)pixels, (int)info.width, (int)info.height) == 0;
    } else {
        std::vector<uint8_t> tmp((size_t)info.width * (size_t)info.height * 4);
        ok = myx_runtime_read_pixels(g_session.rt, tmp.data(), (int)info.width, (int)info.height) == 0;
        if (ok) {
            for (uint32_t y = 0; y < info.height; y++) {
                memcpy((uint8_t *)pixels + (size_t)y * info.stride,
                       tmp.data() + (size_t)y * info.width * 4,
                       (size_t)info.width * 4);
            }
        }
    }

    AndroidBitmap_unlockPixels(env, bitmap);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeGetWidth(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    return (jint)g_session.width;
}

JNIEXPORT jint JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeGetHeight(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    return (jint)g_session.height;
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeSetMove(JNIEnv *, jobject, jfloat fwd, jfloat strafe) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt) return;
    myx_runtime_set_move(g_session.rt, (float)fwd, (float)strafe);
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeSetAction(JNIEnv *, jobject, jint action, jboolean down) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt) return;
    myx_runtime_set_action(g_session.rt, (int)action, down ? 1 : 0);
    if (g_session.entry && g_session.entry->on_input) {
        const myx_game_api *api = myx_runtime_api(g_session.rt);
        if (api) g_session.entry->on_input(nullptr, api, (int)action, down ? 1 : 0);
    }
}

JNIEXPORT jstring JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeInputMenuStatus(JNIEnv *env, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    std::string status="The developer has removed all input methods.";
    if(g_session.rt) status=myx_runtime_input_system(g_session.rt)->menu_status("default");
    return env->NewStringUTF(status.c_str());
}

JNIEXPORT jobjectArray JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeInputMenuMethods(JNIEnv *env, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    jclass stringClass=env->FindClass("java/lang/String");
    auto methods=g_session.rt?myx_runtime_input_system(g_session.rt)->menu_methods("default"):std::vector<myx::InputMethodInfo>{};
    jobjectArray result=env->NewObjectArray((jsize)methods.size(),stringClass,nullptr);
    for(jsize i=0;i<(jsize)methods.size();++i) {
        const auto &m=methods[(size_t)i];
        std::string encoded=m.id+"\t"+m.display_name+"\t"+(m.selected?"1":"0")+"\t"+m.selection_group;
        jstring item=env->NewStringUTF(encoded.c_str()); env->SetObjectArrayElement(result,i,item); env->DeleteLocalRef(item);
    }
    env->DeleteLocalRef(stringClass);
    return result;
}

JNIEXPORT jboolean JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeSelectInputMethod(JNIEnv *env, jobject, jstring id, jboolean selected) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if(!g_session.rt||!id) return JNI_FALSE;
    const char *chars=env->GetStringUTFChars(id,nullptr); if(!chars)return JNI_FALSE;
    bool ok=myx_runtime_input_system(g_session.rt)->player_select(chars,"default",selected==JNI_TRUE);
    env->ReleaseStringUTFChars(id,chars); return ok?JNI_TRUE:JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeInputMethodSelected(JNIEnv *env, jobject, jstring id) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if(!g_session.rt||!id)return JNI_FALSE;
    const char *chars=env->GetStringUTFChars(id,nullptr); if(!chars)return JNI_FALSE;
    bool on=myx_runtime_input_system(g_session.rt)->method_selected(chars,"default");
    env->ReleaseStringUTFChars(id,chars); return on?JNI_TRUE:JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeSetDpad(JNIEnv *, jobject, jint mask) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if(g_session.rt) if(auto *pad=myx_runtime_dpad(g_session.rt)) pad->set_buttons((uint8_t)mask,"default");
}

JNIEXPORT jboolean JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeConfigureJoystickSensitivity(JNIEnv *, jobject, jfloat sensitivity) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if(!g_session.rt)return JNI_FALSE;
    myx::MethodSettings settings; settings.numbers["sensitivity"]=(double)sensitivity;
    return myx_runtime_input_system(g_session.rt)->player_configure("myoxmyox.virtual_joystick","default",settings)?JNI_TRUE:JNI_FALSE;
}

JNIEXPORT jfloat JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeGetJoystickSensitivity(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if(!g_session.rt) return 1.0f;
    auto *joystick=myx_runtime_virtual_joystick(g_session.rt);
    return joystick ? joystick->sensitivity() : 1.0f;
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativePauseGame(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt || !g_session.entry || g_session.paused) return;
    g_session.paused = true;
    myx_runtime_pause(g_session.rt);
    const myx_game_api *api = myx_runtime_api(g_session.rt);
    if (api && g_session.entry->on_pause) g_session.entry->on_pause(nullptr, api);
    LOGI("Game paused");
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeResumeGame(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt || !g_session.entry || !g_session.paused) return;
    myx_runtime_resume(g_session.rt);
    g_session.paused = false;
    const myx_game_api *api = myx_runtime_api(g_session.rt);
    if (api && g_session.entry->on_resume) g_session.entry->on_resume(nullptr, api);
    LOGI("Game resumed");
}

/* Called from SurfaceHolder.Callback.surfaceChanged (UI thread). Only queues
 * the request; the render thread applies it in nativeTick. `width`/`height`
 * are the surface size in physical pixels, `density` is displayMetrics.density
 * (physical pixels per logical dp). */
JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeSurfaceChanged(JNIEnv *, jobject,
                                                           jint width, jint height,
                                                           jfloat density) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (width > 0 && height > 0) {
        g_pending_width = (int)width;
        g_pending_height = (int)height;
    }
    if (density > 0.0f) g_pending_density = (float)density;
    LOGI("Surface changed: %dx%d density %.2f (queued for render thread)",
         (int)width, (int)height, (double)density);
}

/* Map a touch/pointer position (physical surface pixels, top-left origin) to
 * the logical UI space or to NDC. The conversion uses the runtime display
 * model, so UI scaling stays independent of the 3D render resolution. Returns
 * a two-float array, or an empty array on failure. */
JNIEXPORT jfloatArray JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativePointerToLogical(JNIEnv *env, jobject,
                                                            jfloat x, jfloat y) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    float lx = 0.0f, ly = 0.0f;
    if (g_session.rt && myx_runtime_pointer_to_logical(g_session.rt, (float)x, (float)y, &lx, &ly) == 0) {
        jfloatArray out = env->NewFloatArray(2);
        if (out) { jfloat values[2] = {lx, ly}; env->SetFloatArrayRegion(out, 0, 2, values); }
        return out;
    }
    return env->NewFloatArray(0);
}

JNIEXPORT jfloatArray JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativePointerToNdc(JNIEnv *env, jobject,
                                                        jfloat x, jfloat y) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    float nx = 0.0f, ny = 0.0f;
    if (g_session.rt && myx_runtime_pointer_to_ndc(g_session.rt, (float)x, (float)y, &nx, &ny) == 0) {
        jfloatArray out = env->NewFloatArray(2);
        if (out) { jfloat values[2] = {nx, ny}; env->SetFloatArrayRegion(out, 0, 2, values); }
        return out;
    }
    return env->NewFloatArray(0);
}

JNIEXPORT void JNICALL
Java_org_myoxmyox_launcher_MyxNative_nativeShutdown(JNIEnv *, jobject) {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (!g_session.rt && !g_session.game_handle && !g_graphics) return;
    LOGI("Shutting down game session");
    if (shutdown_session_locked() != 0)
        LOGE("Session shutdown deferred until the render thread releases EGL");
}

} /* extern "C" */
