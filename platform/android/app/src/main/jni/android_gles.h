/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef MYX_ANDROID_GLES_H
#define MYX_ANDROID_GLES_H

#include <jni.h>
#include "gles/m3_gles_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct MyxAndroidGles MyxAndroidGles;

MyxAndroidGles *myx_android_gles_create(void);
void myx_android_gles_destroy(MyxAndroidGles *graphics);

/* Must be called on the thread which will render and present frames. The
 * surface is borrowed only for the duration of initialize. */
int myx_android_gles_initialize(MyxAndroidGles *graphics, JNIEnv *env,
                                jobject surface, int width, int height);
MyxRendererBackend myx_android_gles_backend(MyxAndroidGles *graphics);
int myx_android_gles_active(const MyxAndroidGles *graphics);
/* Resize the offscreen GLES target to new physical pixel dimensions. Render
 * thread only, with the EGL context current. The framebuffer name is reused;
 * only renderbuffer storage is reallocated. Returns 1 on success. */
int myx_android_gles_resize(MyxAndroidGles *graphics, int width, int height);

/* When a renderer is installed, the caller must select software before this
 * function destroys EGL and its GL resources. Initialization failures may call
 * this directly because no renderer resource cache has been installed yet. */
void myx_android_gles_shutdown(MyxAndroidGles *graphics);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MYX_ANDROID_GLES_H */
