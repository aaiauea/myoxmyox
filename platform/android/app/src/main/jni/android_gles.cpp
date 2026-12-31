/* SPDX-License-Identifier: GPL-3.0-only */
/* Android EGL/GLES3 window adapter. This file is intentionally platform
 * specific; the shared renderer and Mini3 do not include EGL headers. */
#include "android_gles.h"
#include "mini3/m3_viewport.h"

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <android/log.h>
#include <android/native_window_jni.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, "myx-gles", __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, "myx-gles", __VA_ARGS__)

struct MyxAndroidGles {
    EGLDisplay display = EGL_NO_DISPLAY;
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface surface = EGL_NO_SURFACE;
    EGLConfig config = nullptr;
    ANativeWindow *window = nullptr;
    GLuint framebuffer = 0;
    GLuint color = 0;
    GLuint depth = 0;
    int width = 0;
    int height = 0;
    int active = 0;
    int current = 0; /* EGL context is current on this adapter's render thread. */
    MyxGLConfig gl_config{};
};

static void load_gl_functions(MyxGLFunctions *f) {
    std::memset(f, 0, sizeof(*f));
    f->get_error = glGetError;
    f->get_string = glGetString;
    f->get_integerv = glGetIntegerv;
    f->viewport = glViewport;
    f->enable = glEnable;
    f->disable = glDisable;
    f->depth_func = glDepthFunc;
    f->depth_mask = glDepthMask;
    f->clear_color = glClearColor;
    f->clear = glClear;
    f->bind_framebuffer = glBindFramebuffer;
    f->read_pixels = glReadPixels;
    f->pixel_storei = glPixelStorei;
    f->gen_vertex_arrays = glGenVertexArrays;
    f->delete_vertex_arrays = glDeleteVertexArrays;
    f->bind_vertex_array = glBindVertexArray;
    f->gen_buffers = glGenBuffers;
    f->delete_buffers = glDeleteBuffers;
    f->bind_buffer = glBindBuffer;
    f->buffer_data = glBufferData;
    f->enable_vertex_attrib_array = glEnableVertexAttribArray;
    f->vertex_attrib_pointer = glVertexAttribPointer;
    f->draw_elements = glDrawElements;
    f->draw_arrays = glDrawArrays;
    f->create_shader = glCreateShader;
    f->shader_source = glShaderSource;
    f->compile_shader = glCompileShader;
    f->get_shader_iv = glGetShaderiv;
    f->get_shader_info_log = glGetShaderInfoLog;
    f->delete_shader = glDeleteShader;
    f->create_program = glCreateProgram;
    f->attach_shader = glAttachShader;
    f->link_program = glLinkProgram;
    f->get_program_iv = glGetProgramiv;
    f->get_program_info_log = glGetProgramInfoLog;
    f->delete_program = glDeleteProgram;
    f->use_program = glUseProgram;
    f->get_uniform_location = glGetUniformLocation;
    f->uniform1i = glUniform1i;
    f->uniform3f = glUniform3f;
    f->uniform4f = glUniform4f;
    f->uniform3fv = glUniform3fv;
    f->uniform_matrix4fv = glUniformMatrix4fv;
    f->gen_textures = glGenTextures;
    f->delete_textures = glDeleteTextures;
    f->bind_texture = glBindTexture;
    f->active_texture = glActiveTexture;
    f->tex_image_2d = glTexImage2D;
    f->tex_parameteri = glTexParameteri;
    f->blend_func = glBlendFunc;
    f->uniform1f = glUniform1f;
    f->buffer_sub_data = glBufferSubData;
    f->vertex_attrib_divisor = glVertexAttribDivisor;
    f->draw_arrays_instanced = glDrawArraysInstanced;
    f->gen_transform_feedbacks = glGenTransformFeedbacks;
    f->delete_transform_feedbacks = glDeleteTransformFeedbacks;
    f->bind_transform_feedback = glBindTransformFeedback;
    f->transform_feedback_varyings = glTransformFeedbackVaryings;
    f->begin_transform_feedback = glBeginTransformFeedback;
    f->end_transform_feedback = glEndTransformFeedback;
    f->bind_buffer_base = glBindBufferBase;
}

static void log_gl(void *user, int, const char *message) {
    (void)user;
    LOGE("GLES: %s", message ? message : "unknown error");
}

static int create_target(MyxAndroidGles *g) {
    glGenFramebuffers(1, &g->framebuffer);
    glGenRenderbuffers(1, &g->color);
    glGenRenderbuffers(1, &g->depth);
    if (!g->framebuffer || !g->color || !g->depth) return 0;

    glBindRenderbuffer(GL_RENDERBUFFER, g->color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, g->width, g->height);
    glBindRenderbuffer(GL_RENDERBUFFER, g->depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, g->width, g->height);
    glBindFramebuffer(GL_FRAMEBUFFER, g->framebuffer);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                              GL_RENDERBUFFER, g->color);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                              GL_RENDERBUFFER, g->depth);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOGE("GLES framebuffer is incomplete: 0x%x", status);
        return 0;
    }
    return glGetError() == GL_NO_ERROR;
}

static int choose_config(MyxAndroidGles *g, EGLint depth) {
    const EGLint attributes[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, depth,
        EGL_NONE
    };
    EGLint count = 0;
    if (!eglChooseConfig(g->display, attributes, &g->config, 1, &count) || count < 1)
        return 0;
    return 1;
}

int myx_android_gles_initialize(MyxAndroidGles *g, JNIEnv *env,
                                jobject surface, int width, int height) {
    if (!g || !env || !surface || width <= 0 || height <= 0) return 0;
    if (g->active) return 1;
    g->width = width;
    g->height = height;
    g->display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (g->display == EGL_NO_DISPLAY) {
        LOGE("eglGetDisplay failed: 0x%x", eglGetError());
        return 0;
    }
    EGLint major = 0, minor = 0;
    if (!eglInitialize(g->display, &major, &minor)) {
        LOGE("eglInitialize failed: 0x%x", eglGetError());
        myx_android_gles_shutdown(g);
        return 0;
    }
    LOGI("EGL %d.%d", major, minor);
    if (!eglBindAPI(EGL_OPENGL_ES_API) ||
        (!choose_config(g, 24) && !choose_config(g, 16))) {
        LOGE("No GLES3 window config: 0x%x", eglGetError());
        myx_android_gles_shutdown(g);
        return 0;
    }

    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    g->context = eglCreateContext(g->display, g->config, EGL_NO_CONTEXT,
                                  context_attributes);
    if (g->context == EGL_NO_CONTEXT) {
        LOGE("GLES3 context creation failed: 0x%x", eglGetError());
        myx_android_gles_shutdown(g);
        return 0;
    }
    g->window = ANativeWindow_fromSurface(env, surface);
    if (!g->window) {
        LOGE("Could not acquire native window");
        myx_android_gles_shutdown(g);
        return 0;
    }
    g->surface = eglCreateWindowSurface(g->display, g->config, g->window, nullptr);
    if (g->surface == EGL_NO_SURFACE ||
        !eglMakeCurrent(g->display, g->surface, g->surface, g->context)) {
        LOGE("EGL window/current failed: 0x%x", eglGetError());
        myx_android_gles_shutdown(g);
        return 0;
    }
    g->current = 1;
    if (!create_target(g)) {
        LOGE("Could not create GLES render target");
        myx_android_gles_shutdown(g);
        return 0;
    }

    load_gl_functions(&g->gl_config.functions);
    g->gl_config.user = g;
    g->gl_config.log = log_gl;
    g->gl_config.framebuffer = g->framebuffer;
    g->active = 1;
    return 1;
}

static int present_frame(void *, void *user) {
    MyxGLConfig *config = static_cast<MyxGLConfig *>(user);
    MyxAndroidGles *g = config ? static_cast<MyxAndroidGles *>(config->user) : nullptr;
    if (!g || !g->active || g->display == EGL_NO_DISPLAY ||
        g->surface == EGL_NO_SURFACE || !g->framebuffer)
        return 0;

    EGLint surface_width = 0, surface_height = 0;
    if (!eglQuerySurface(g->display, g->surface, EGL_WIDTH, &surface_width) ||
        !eglQuerySurface(g->display, g->surface, EGL_HEIGHT, &surface_height) ||
        surface_width <= 0 || surface_height <= 0 ||
        surface_width > 32768 || surface_height > 32768) {
        LOGE("EGL surface query failed: 0x%x", eglGetError());
        return 0;
    }

    const float scale = std::min(float(surface_width) / float(g->width),
                                 float(surface_height) / float(g->height));
    const int draw_width = static_cast<int>(g->width * scale);
    const int draw_height = static_cast<int>(g->height * scale);
    if (draw_width <= 0 || draw_height <= 0) return 0;
    const int dx = (surface_width - draw_width) / 2;
    const int dy = (surface_height - draw_height) / 2;

    /* Clear the complete window for letterbox bars, then scale only the
     * offscreen game target. GL coordinates are bottom-left on both sides. */
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glViewport(0, 0, surface_width, surface_height);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glDepthMask(GL_TRUE);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, g->framebuffer);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    glBlitFramebuffer(0, 0, g->width, g->height,
                      dx, dy, dx + draw_width, dy + draw_height,
                      GL_COLOR_BUFFER_BIT, GL_NEAREST);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        LOGE("GLES present failed: 0x%x", error);
        return 0;
    }
    if (!eglSwapBuffers(g->display, g->surface)) {
        LOGE("eglSwapBuffers failed: 0x%x", eglGetError());
        return 0;
    }
    return 1;
}

MyxRendererBackend myx_android_gles_backend(MyxAndroidGles *g) {
    MyxRendererBackend description{};
    if (!g || !g->active) return description;
    description = m3_gles_renderer_backend(&g->gl_config);
    description.present_frame = present_frame;
    return description;
}

/* Resize the offscreen render target to match a changed surface. Must run on
 * the render thread while this adapter's EGL context is current. The GL
 * framebuffer name is kept and only the renderbuffer storage is reallocated,
 * so the GLES backend's cached framebuffer binding stays valid and no GPU
 * object leaks. Returns 1 on success. */
int myx_android_gles_resize(MyxAndroidGles *g, int width, int height) {
    if (!g || width <= 0 || height <= 0) return 0;
    if (!g->active) return 0;
    if (width > M3_MAX_VIEWPORT_DIMENSION || height > M3_MAX_VIEWPORT_DIMENSION ||
        (uint64_t)width * (uint64_t)height > (uint64_t)M3_MAX_VIEWPORT_PIXELS)
        return 0;
    if (width == g->width && height == g->height) return 1;
    if (!g->current || !g->framebuffer || !g->color || !g->depth) return 0;
    while (glGetError() != GL_NO_ERROR) { /* drain stale errors before resize */ }
    glBindFramebuffer(GL_FRAMEBUFFER, g->framebuffer);
    glBindRenderbuffer(GL_RENDERBUFFER, g->color);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, g->depth);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE || glGetError() != GL_NO_ERROR) {
        LOGE("GLES resize to %dx%d failed: status 0x%x", width, height, status);
        return 0;
    }
    g->width = width;
    g->height = height;
    return 1;
}

int myx_android_gles_active(const MyxAndroidGles *g) {
    return g && g->active;
}

void myx_android_gles_shutdown(MyxAndroidGles *g) {
    if (!g) return;
    if (g->current && g->display != EGL_NO_DISPLAY && g->context != EGL_NO_CONTEXT) {
        /* The caller has switched Mini3 to software, so these deletes cannot
         * invalidate a live GPU resource cache. Never issue GL deletes after
         * a failed eglMakeCurrent: there may be no current context at all. */
        if (g->framebuffer) glDeleteFramebuffers(1, &g->framebuffer);
        if (g->color) glDeleteRenderbuffers(1, &g->color);
        if (g->depth) glDeleteRenderbuffers(1, &g->depth);
        eglMakeCurrent(g->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        g->current = 0;
    }
    if (g->display != EGL_NO_DISPLAY) {
        if (g->surface != EGL_NO_SURFACE) eglDestroySurface(g->display, g->surface);
        if (g->context != EGL_NO_CONTEXT) eglDestroyContext(g->display, g->context);
        eglTerminate(g->display);
    }
    if (g->window) ANativeWindow_release(g->window);
    g->display = EGL_NO_DISPLAY;
    g->context = EGL_NO_CONTEXT;
    g->surface = EGL_NO_SURFACE;
    g->config = nullptr;
    g->window = nullptr;
    g->framebuffer = 0;
    g->color = 0;
    g->depth = 0;
    g->active = 0;
    g->current = 0;
    g->gl_config = {};
}

MyxAndroidGles *myx_android_gles_create(void) {
    return new (std::nothrow) MyxAndroidGles();
}

void myx_android_gles_destroy(MyxAndroidGles *g) {
    if (!g) return;
    myx_android_gles_shutdown(g);
    delete g;
}
