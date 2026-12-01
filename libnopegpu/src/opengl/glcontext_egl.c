/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2016-2022 GoPro Inc.
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements.  See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership.  The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License.  You may obtain a copy of the License at
 *
 *   http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied.  See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#include "config.h"

#include <stdio.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>

#if defined(TARGET_LINUX)
#include <X11/Xlib.h>
#endif

#if defined(HAVE_WAYLAND)
#include <wayland-client.h>
#include <wayland-egl.h>
#endif

#if defined(TARGET_ANDROID)
#include <android/native_window.h>
#include <android/hardware_buffer.h>
#endif

#include "opengl/egl.h"
#include "opengl/glcontext.h"
#include "utils/log.h"
#include "nopegpu/nopegpu.h"

#define EGL_PLATFORM_DEVICE_EXT 0x313F
#define EGL_PLATFORM_X11 0x31D5
#define EGL_PLATFORM_WAYLAND 0x31D8
#define EGL_PLATFORM_SURFACELESS_MESA 0x31DD
#define EGL_GL_COLORSPACE_KHR 0x309D
#define EGL_GL_COLORSPACE_SRGB_KHR 0x3089
#define EGL_GL_COLORSPACE_LINEAR_KHR 0x308A
#define EGL_TRACK_REFERENCES_KHR 0x3352

struct egl_priv {
    EGLNativeDisplayType native_display;
    int own_native_display;
    EGLNativeWindowType native_window;
    EGLDisplay display;
    EGLSurface surface;
    EGLContext handle;
    EGLConfig config;
    const char *extensions;
    EGLBoolean (*PresentationTimeANDROID)(EGLDisplay dpy, EGLSurface sur, khronos_stime_nanoseconds_t time);
    EGLDisplay (*GetPlatformDisplay)(EGLenum platform, void *native_display, const EGLint *attrib_list);
    EGLAPIENTRY EGLImageKHR (*CreateImageKHR)(EGLDisplay, EGLContext, EGLenum, EGLClientBuffer, const EGLint *);
    EGLAPIENTRY EGLBoolean (*DestroyImageKHR)(EGLDisplay, EGLImageKHR);
    EGLAPIENTRY EGLBoolean (*QueryDevices)(EGLint max_devices, EGLDeviceEXT *devices, EGLint *num_devices);
    EGLAPIENTRY const char* (*GetDisplayDriverName)(EGLDisplay dpy);
    EGLAPIENTRY EGLSyncKHR (*CreateSyncKHR)(EGLDisplay, EGLenum, const EGLint *);
    EGLAPIENTRY EGLBoolean (*DestroySyncKHR)(EGLDisplay, EGLSyncKHR);
    EGLAPIENTRY EGLint (*WaitSyncKHR)(EGLDisplay, EGLSyncKHR, EGLint);
#if defined(TARGET_ANDROID)
    EGLAPIENTRY EGLClientBuffer (*GetNativeClientBufferANDROID)(const struct AHardwareBuffer *);
    EGLAPIENTRY EGLint (*DupNativeFenceFDANDROID)(EGLDisplay, EGLSyncKHR);
#endif
    int has_platform_x11_ext;
    int has_platform_mesa_surfaceless_ext;
    int has_platform_wayland_ext;
    int has_surfaceless_context_ext;
    int has_device_base_ext;
    int has_create_context_ext;
    int has_image_dma_buf_import_modifiers_ext;
    int has_gl_colorspace_ext;
    int has_display_reference_ext;
    int has_display_reference;
#if defined(HAVE_WAYLAND)
    struct wl_egl_window *wl_egl_window;
#endif
};

EGLImageKHR ngpu_eglCreateImageKHR(struct glcontext *gl, EGLConfig context, EGLenum target, EGLClientBuffer buffer, const EGLint *attrib_list)
{
    struct egl_priv *egl = gl->priv_data;
    return egl->CreateImageKHR(egl->display, context, target, buffer, attrib_list);
}

EGLBoolean ngpu_eglDestroyImageKHR(struct glcontext *gl, EGLImageKHR image)
{
    struct egl_priv *egl = gl->priv_data;
    return egl->DestroyImageKHR(egl->display, image);
}

EGLSyncKHR ngpu_eglCreateSyncKHR(struct glcontext *gl, EGLenum type, const EGLint *attrib_list)
{
    struct egl_priv *egl = gl->priv_data;
    if (!egl->CreateSyncKHR)
        return EGL_NO_SYNC_KHR;
    return egl->CreateSyncKHR(egl->display, type, attrib_list);
}

EGLBoolean ngpu_eglDestroySyncKHR(struct glcontext *gl, EGLSyncKHR sync)
{
    struct egl_priv *egl = gl->priv_data;
    if (!egl->DestroySyncKHR)
        return EGL_FALSE;
    return egl->DestroySyncKHR(egl->display, sync);
}

EGLint ngpu_eglWaitSyncKHR(struct glcontext *gl, EGLSyncKHR sync, EGLint flags)
{
    struct egl_priv *egl = gl->priv_data;
    if (!egl->WaitSyncKHR)
        return EGL_FALSE;
    return egl->WaitSyncKHR(egl->display, sync, flags);
}

#if defined(TARGET_ANDROID)
EGLClientBuffer ngpu_eglGetNativeClientBufferANDROID(struct glcontext *gl, const struct AHardwareBuffer *buffer)
{
    struct egl_priv *egl = gl->priv_data;
    return egl->GetNativeClientBufferANDROID(buffer);
}

EGLint ngpu_eglDupNativeFenceFDANDROID(struct glcontext *gl, EGLSyncKHR sync)
{
    struct egl_priv *egl = gl->priv_data;
    if (!egl->DupNativeFenceFDANDROID)
        return EGL_NO_NATIVE_FENCE_FD_ANDROID;
    return egl->DupNativeFenceFDANDROID(egl->display, sync);
}
#endif

const char *ngpu_eglGetDisplayDriverName(struct glcontext *gl)
{
    struct egl_priv *egl = gl->priv_data;
    return egl->GetDisplayDriverName(egl->display);
}

#define EGL_ERROR_STR_CASE(value) case value: return #value
static const char *egl_error_to_str(GLint error)
{
    switch (error) {
    EGL_ERROR_STR_CASE(EGL_SUCCESS);
    EGL_ERROR_STR_CASE(EGL_NOT_INITIALIZED);
    EGL_ERROR_STR_CASE(EGL_BAD_ACCESS);
    EGL_ERROR_STR_CASE(EGL_BAD_ALLOC);
    EGL_ERROR_STR_CASE(EGL_BAD_ATTRIBUTE);
    EGL_ERROR_STR_CASE(EGL_BAD_CONFIG);
    EGL_ERROR_STR_CASE(EGL_BAD_CONTEXT);
    EGL_ERROR_STR_CASE(EGL_BAD_CURRENT_SURFACE);
    EGL_ERROR_STR_CASE(EGL_BAD_DISPLAY);
    EGL_ERROR_STR_CASE(EGL_BAD_MATCH);
    EGL_ERROR_STR_CASE(EGL_BAD_NATIVE_PIXMAP);
    EGL_ERROR_STR_CASE(EGL_BAD_NATIVE_WINDOW);
    EGL_ERROR_STR_CASE(EGL_BAD_PARAMETER);
    EGL_ERROR_STR_CASE(EGL_BAD_SURFACE);
    EGL_ERROR_STR_CASE(EGL_CONTEXT_LOST);
    default:
        return "EGL_UNKNOWN";
    }
}

static const char *ngpu_eglGetErrorStr(void)
{
    return egl_error_to_str(eglGetError());
}

static int egl_probe_extensions(struct glcontext *ctx)
{
    struct egl_priv *egl = ctx->priv_data;

#if defined(TARGET_ANDROID)
    if (ngpu_glcontext_check_extension("EGL_ANDROID_presentation_time", egl->extensions)) {
        egl->PresentationTimeANDROID = (void *)eglGetProcAddress("eglPresentationTimeANDROID");
        if (!egl->PresentationTimeANDROID) {
            LOG(ERROR, "could not retrieve eglPresentationTimeANDROID()");
            return NGPU_ERROR_EXTERNAL;
        }
    }

    if (ngpu_glcontext_check_extension("EGL_ANDROID_get_native_client_buffer", egl->extensions)) {
        egl->GetNativeClientBufferANDROID = (void *)eglGetProcAddress("eglGetNativeClientBufferANDROID");
        if (!egl->GetNativeClientBufferANDROID) {
            LOG(ERROR, "could not retrieve eglGetNativeClientBufferANDROID()");
            return NGPU_ERROR_EXTERNAL;
        }
        ctx->features |= NGPU_FEATURE_GL_EGL_ANDROID_GET_IMAGE_NATIVE_CLIENT_BUFFER;
    }

    if (ngpu_glcontext_check_extension("EGL_ANDROID_native_fence_sync", egl->extensions)) {
        egl->DupNativeFenceFDANDROID = (void *)eglGetProcAddress("eglDupNativeFenceFDANDROID");
        if (!egl->DupNativeFenceFDANDROID) {
            LOG(ERROR, "could not retrieve eglDupNativeFenceFDANDROID()");
            return NGPU_ERROR_EXTERNAL;
        }
    }
#endif

    if (ngpu_glcontext_check_extension("EGL_KHR_image_base", egl->extensions)) {
        egl->CreateImageKHR = (void *)eglGetProcAddress("eglCreateImageKHR");
        egl->DestroyImageKHR = (void *)eglGetProcAddress("eglDestroyImageKHR");
        if (!egl->CreateImageKHR || !egl->DestroyImageKHR) {
            LOG(ERROR, "could not retrieve egl{Create,Destroy}ImageKHR()");
            return NGPU_ERROR_EXTERNAL;
        }
        ctx->features |= NGPU_FEATURE_GL_EGL_IMAGE_BASE_KHR;
    }

    if (ngpu_glcontext_check_extension("EGL_KHR_fence_sync", egl->extensions) &&
        ngpu_glcontext_check_extension("EGL_KHR_wait_sync", egl->extensions)) {
        egl->CreateSyncKHR = (void *)eglGetProcAddress("eglCreateSyncKHR");
        egl->DestroySyncKHR = (void *)eglGetProcAddress("eglDestroySyncKHR");
        egl->WaitSyncKHR = (void *)eglGetProcAddress("eglWaitSyncKHR");
        if (!egl->CreateSyncKHR || !egl->DestroySyncKHR || !egl->WaitSyncKHR) {
            LOG(ERROR, "could not retrieve egl{Create,Destroy,Wait}SyncKHR()");
            return NGPU_ERROR_EXTERNAL;
        }
#if defined(TARGET_ANDROID)
        if (egl->DupNativeFenceFDANDROID)
            ctx->features |= NGPU_FEATURE_GL_EGL_ANDROID_NATIVE_FENCE_SYNC;
#endif
    }

    if (ngpu_glcontext_check_extension("EGL_EXT_image_dma_buf_import", egl->extensions)) {
        ctx->features |= NGPU_FEATURE_GL_EGL_EXT_IMAGE_DMA_BUF_IMPORT;
    }

    if (ngpu_glcontext_check_extension("EGL_KHR_surfaceless_context", egl->extensions)) {
        egl->has_surfaceless_context_ext = 1;
    }

    if (ngpu_glcontext_check_extension("EGL_MESA_query_driver", egl->extensions)) {
        egl->GetDisplayDriverName = (void *)eglGetProcAddress("eglGetDisplayDriverName");
        if (!egl->GetDisplayDriverName) {
            LOG(ERROR, "could not retrieve eglGetDisplayDriverName()");
            return NGPU_ERROR_EXTERNAL;
        }
        ctx->features |= NGPU_FEATURE_GL_EGL_MESA_QUERY_DRIVER;
    }

    if (ngpu_glcontext_check_extension("EGL_KHR_create_context", egl->extensions)) {
        egl->has_create_context_ext = 1;
    }

    if (ngpu_glcontext_check_extension("EGL_EXT_image_dma_buf_import_modifiers", egl->extensions)) {
        ctx->features |= NGPU_FEATURE_GL_EGL_EXT_IMAGE_DMA_BUF_IMPORT_MODIFIERS;
        egl->has_image_dma_buf_import_modifiers_ext = 1;
    }

    if (ngpu_glcontext_check_extension("EGL_KHR_gl_colorspace", egl->extensions)) {
        egl->has_gl_colorspace_ext = 1;
    }

    return 0;
}

#if defined(TARGET_LINUX)
static int egl_probe_client_extensions(struct egl_priv *egl)
{
    const char *client_extensions = eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS);
    if (!client_extensions) {
        LOG(ERROR, "could not retrieve EGL client extensions");
        return NGPU_ERROR_EXTERNAL;
    }

    if (!ngpu_glcontext_check_extension("EGL_EXT_platform_base", client_extensions)) {
        LOG(ERROR, "EGL_EXT_platform_base is not supported");
        return NGPU_ERROR_GRAPHICS_UNSUPPORTED;
    }

    egl->GetPlatformDisplay = (void *)eglGetProcAddress("eglGetPlatformDisplayEXT");
    if (!egl->GetPlatformDisplay) {
        LOG(ERROR, "could not retrieve eglGetPlatformDisplayEXT()");
        return NGPU_ERROR_EXTERNAL;
    }

    if (ngpu_glcontext_check_extension("EGL_KHR_platform_x11", client_extensions) ||
        ngpu_glcontext_check_extension("EGL_EXT_platform_x11", client_extensions))
        egl->has_platform_x11_ext = 1;

    if (ngpu_glcontext_check_extension("EGL_MESA_platform_surfaceless", client_extensions))
        egl->has_platform_mesa_surfaceless_ext = 1;

    if (ngpu_glcontext_check_extension("EGL_KHR_platform_wayland", client_extensions) ||
        ngpu_glcontext_check_extension("EGL_EXT_platform_wayland", client_extensions))
        egl->has_platform_wayland_ext = 1;

    if ((ngpu_glcontext_check_extension("EGL_EXT_device_enumeration", client_extensions) &&
        ngpu_glcontext_check_extension("EGL_EXT_platform_device", client_extensions)) ||
        ngpu_glcontext_check_extension("EGL_EXT_device_base", client_extensions)) {
        egl->QueryDevices = (void *)eglGetProcAddress("eglQueryDevicesEXT");
        if (!egl->QueryDevices) {
            LOG(ERROR, "could not retrieve eglQueryDevicesEXT()");
            return NGPU_ERROR_EXTERNAL;
        }
        egl->has_device_base_ext = 1;
    }

    if (ngpu_glcontext_check_extension("EGL_KHR_display_reference", client_extensions)) {
        egl->has_display_reference_ext = 1;
        egl->has_display_reference = 1;
    }

    return 0;
}

static const EGLint *egl_get_display_attribs(const struct egl_priv *egl)
{
    static const EGLint attribs[] = {EGL_TRACK_REFERENCES_KHR, EGL_TRUE, EGL_NONE};
    return egl->has_display_reference_ext ? attribs : NULL;
}

static int egl_check_display(struct egl_priv *egl, EGLDisplay display)
{
    EGLint major, minor;
    EGLBoolean ret = eglInitialize(display, &major, &minor);
    if (!ret)
        return NGPU_ERROR_EXTERNAL;
    if (egl->has_display_reference)
        eglTerminate(display);
    return 0;
}

#define MAX_DEVICES 16

static EGLDisplay egl_get_device_display(struct egl_priv *egl)
{
    EGLint nb_devices;
    EGLDeviceEXT devices[MAX_DEVICES];
    if (!egl->QueryDevices(MAX_DEVICES, devices, &nb_devices)) {
        LOG(ERROR, "failed to query available devices");
        return EGL_NO_DISPLAY;
    }

    for (EGLint i = 0; i < nb_devices; i++) {
        EGLDisplay display = egl->GetPlatformDisplay(EGL_PLATFORM_DEVICE_EXT, devices[i], egl_get_display_attribs(egl));
        if (!display)
            continue;

        if (egl_check_display(egl, display) < 0)
            continue;

        return display;
    }

    return EGL_NO_DISPLAY;
}
#endif

static EGLDisplay egl_get_display(struct glcontext *ctx, EGLNativeDisplayType native_display, int offscreen)
{
#if defined(TARGET_ANDROID)
    struct egl_priv *egl = ctx->priv_data;
    egl->has_display_reference = 1; /* Android EGL is always refcounted */
    egl->native_display = native_display ? native_display : EGL_DEFAULT_DISPLAY;
    return eglGetDisplay(egl->native_display);
#elif defined(TARGET_LINUX)
    struct egl_priv *egl = ctx->priv_data;
    int ret = egl_probe_client_extensions(egl);
    if (ret < 0)
        return EGL_NO_DISPLAY;

    egl->native_display = native_display ? native_display : EGL_NO_DISPLAY;

    if (ctx->platform == NGPU_PLATFORM_XLIB) {
        if (!egl->native_display) {
            egl->native_display = XOpenDisplay(NULL);
            egl->own_native_display = egl->native_display ? 1 : 0;
        }

        if (egl->native_display) {
            if (!egl->has_platform_x11_ext) {
                LOG(ERROR, "EGL_EXT_platform_x11 is not supported");
                return EGL_NO_DISPLAY;
            }
            return egl->GetPlatformDisplay(EGL_PLATFORM_X11, egl->native_display, egl_get_display_attribs(egl));
        }
    } else if (ctx->platform == NGPU_PLATFORM_WAYLAND) {
#if defined(HAVE_WAYLAND)
        if (!egl->native_display) {
            LOG(ERROR, "no Wayland display specified");
            return EGL_NO_DISPLAY;
        }

        if (!egl->has_platform_wayland_ext) {
            LOG(ERROR, "EGL_EXT_platform_wayland is not supported");
            return EGL_NO_DISPLAY;
        }
        return egl->GetPlatformDisplay(EGL_PLATFORM_WAYLAND, egl->native_display, egl_get_display_attribs(egl));
#else
        LOG(ERROR, "Wayland platform is not supported");
        return EGL_NO_DISPLAY;
#endif
    }

    if (offscreen) {
        if (egl->has_device_base_ext) {
            LOG(DEBUG, "no display available, falling back on device platform");
            EGLDisplay display = egl_get_device_display(egl);
            if (display)
                return display;
        }

        if (egl->has_platform_mesa_surfaceless_ext) {
            LOG(DEBUG, "no display available, falling back on Mesa surfaceless platform");
            return egl->GetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, egl_get_display_attribs(egl));
        }
    }
    return EGL_NO_DISPLAY;
#else
    return EGL_NO_DISPLAY;
#endif
}

static int egl_init(struct glcontext *ctx, uintptr_t display, uintptr_t window, uintptr_t other)
{
    struct egl_priv *egl = ctx->priv_data;

    egl->display = egl_get_display(ctx, (EGLNativeDisplayType)display, ctx->offscreen);
    if (!egl->display) {
        LOG(ERROR, "could not retrieve EGL display");
        return NGPU_ERROR_EXTERNAL;
    }

    EGLint egl_minor;
    EGLint egl_major;
    EGLBoolean egl_ret = eglInitialize(egl->display, &egl_major, &egl_minor);
    if (!egl_ret) {
        LOG(ERROR, "could not initialize EGL: %s", ngpu_eglGetErrorStr());
        return NGPU_ERROR_EXTERNAL;
    }

    egl->extensions = eglQueryString(egl->display, EGL_EXTENSIONS);
    if (!egl->extensions) {
        LOG(ERROR, "could not retrieve EGL extensions");
        return NGPU_ERROR_EXTERNAL;
    }

    int ret = egl_probe_extensions(ctx);
    if (ret < 0)
        return ret;

    if (egl_major < 1 || egl_minor < 4) {
        LOG(ERROR, "unsupported EGL version %d.%d, only 1.4+ is supported", egl_major, egl_minor);
        return NGPU_ERROR_UNSUPPORTED;
    }

    const EGLenum api = ctx->backend == NGPU_BACKEND_OPENGL ? EGL_OPENGL_API : EGL_OPENGL_ES_API;
    if (!eglBindAPI(api)) {
        LOG(ERROR, "could not bind OpenGL%s API", ctx->backend == NGPU_BACKEND_OPENGL ? "" : "ES");
        return NGPU_ERROR_EXTERNAL;
    }

    const EGLint type = ctx->backend == NGPU_BACKEND_OPENGL ? EGL_OPENGL_BIT : EGL_OPENGL_ES2_BIT;
    EGLint surface_type = ctx->offscreen ? EGL_PBUFFER_BIT : EGL_WINDOW_BIT;

try_again:;

    EGLint config_attribs[] = {
        EGL_RENDERABLE_TYPE, type,
        EGL_SURFACE_TYPE, surface_type,
        EGL_RED_SIZE,   8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE,  8,
        EGL_ALPHA_SIZE, 8,
        EGL_DEPTH_SIZE, 16,
        EGL_STENCIL_SIZE, 8,
        EGL_SAMPLE_BUFFERS, ctx->offscreen ? 0 : (ctx->samples > 0),
        EGL_SAMPLES, ctx->offscreen ? 0 : (EGLint)ctx->samples,
        EGL_NONE
    };

    EGLint nb_configs;
    egl_ret = eglChooseConfig(egl->display, config_attribs, &egl->config, 1, &nb_configs);
    if (egl_ret && nb_configs == 0) {
        /* Fallback to EGL_WINDOW_BIT if the driver do not advertize any
         * pbuffer configurations. This happens on Wayland with Mesa. */
        if (surface_type == EGL_PBUFFER_BIT) {
            surface_type = EGL_WINDOW_BIT;
            goto try_again;
        }
    }

    if (!egl_ret || !nb_configs) {
        LOG(ERROR, "could not choose a valid EGL configuration: %s", ngpu_eglGetErrorStr());
        return NGPU_ERROR_EXTERNAL;
    }

    EGLContext shared_context = other ? (EGLContext)other : NULL;

    if (egl->has_create_context_ext) {
        const EGLint context_flags = ctx->debug ? EGL_CONTEXT_OPENGL_DEBUG_BIT_KHR : 0;
        /*
         * Work around an Android emulator issue where eglCreateContext() fails
         * with EGL_BAD_ATTRIBUTE when EGL_CONTEXT_FLAGS_KHR is set to 0.
         */
        const EGLint context_flags_attrib = context_flags ? EGL_CONTEXT_FLAGS_KHR : EGL_NONE;

        if (ctx->backend == NGPU_BACKEND_OPENGL) {
            const EGLint ctx_attribs[] = {
                EGL_CONTEXT_MAJOR_VERSION_KHR, 4,
                EGL_CONTEXT_MINOR_VERSION_KHR, 5,
                EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR,
                context_flags_attrib, context_flags,
                EGL_NONE
            };

            egl->handle = eglCreateContext(egl->display, egl->config, shared_context, ctx_attribs);
            if (!egl->handle)
                LOG(ERROR, "could not create an OpenGL 4.5 core profile context");
        } else if (ctx->backend == NGPU_BACKEND_OPENGLES) {
            const EGLint ctx_attribs[] = {
                EGL_CONTEXT_MAJOR_VERSION_KHR, 2,
                EGL_CONTEXT_MINOR_VERSION_KHR, 0,
                context_flags_attrib, context_flags,
                EGL_NONE,
            };

            egl->handle = eglCreateContext(egl->display, egl->config, shared_context, ctx_attribs);
        }
    } else {
        static const EGLint ctx_attribs[] = {
            EGL_CONTEXT_CLIENT_VERSION, 2,
            EGL_NONE
        };

        egl->handle = eglCreateContext(egl->display, egl->config, shared_context, ctx_attribs);
    }

    if (!egl->handle) {
        LOG(ERROR, "could not create EGL context: %s", ngpu_eglGetErrorStr());
        return NGPU_ERROR_EXTERNAL;
    }

    if (ctx->offscreen) {
        if (egl->has_surfaceless_context_ext) {
            egl->surface = EGL_NO_SURFACE;
        } else {
            const EGLint attribs[] = {
                EGL_WIDTH, 1,
                EGL_HEIGHT, 1,
                EGL_NONE
            };

            egl->surface = eglCreatePbufferSurface(egl->display, egl->config, attribs);
            if (!egl->surface) {
                LOG(ERROR, "could not create EGL window surface: %s", ngpu_eglGetErrorStr());
                return NGPU_ERROR_EXTERNAL;
            }
        }
    } else {
        if (ctx->platform == NGPU_PLATFORM_XLIB ||
            ctx->platform == NGPU_PLATFORM_ANDROID) {
            egl->native_window = (EGLNativeWindowType)window;
        } else if (ctx->platform == NGPU_PLATFORM_WAYLAND) {
#if defined(HAVE_WAYLAND)
            struct wl_surface *wl_surface = (struct wl_surface *)window;
            if (!wl_surface) {
                LOG(ERROR, "no Wayland display specified");
                return NGPU_ERROR_INVALID_ARG;
            }
            egl->wl_egl_window = wl_egl_window_create(wl_surface, (EGLint)ctx->width, (EGLint)ctx->height);
            if (!egl->wl_egl_window) {
                LOG(ERROR, "could not create Wayland EGL window");
                return NGPU_ERROR_EXTERNAL;
            }
            egl->native_window = (uintptr_t)egl->wl_egl_window;
#endif
        }
        if (!egl->native_window) {
            LOG(ERROR, "could not retrieve EGL native window");
            return NGPU_ERROR_EXTERNAL;
        }
        const EGLint surface_attribs[] = {
            EGL_GL_COLORSPACE_KHR, EGL_GL_COLORSPACE_LINEAR_KHR,
            EGL_NONE,
        };
        egl->surface = eglCreateWindowSurface(egl->display, egl->config, egl->native_window,
                                              egl->has_gl_colorspace_ext ? surface_attribs : NULL);
        if (!egl->surface) {
            LOG(ERROR, "could not create EGL window surface: %s", ngpu_eglGetErrorStr());
            return NGPU_ERROR_EXTERNAL;
        }
    }

    return 0;
}

static void egl_uninit(struct glcontext *ctx)
{
    struct egl_priv *egl = ctx->priv_data;

    eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);

    if (egl->surface)
        eglDestroySurface(egl->display, egl->surface);

    if (egl->handle)
        eglDestroyContext(egl->display, egl->handle);

    if (egl->display && egl->has_display_reference)
        eglTerminate(egl->display);

#if defined(TARGET_LINUX)
    if (ctx->platform == NGPU_PLATFORM_XLIB) {
        if (egl->own_native_display)
            XCloseDisplay(egl->native_display);
    } else if (ctx->platform == NGPU_PLATFORM_WAYLAND) {
#if defined(HAVE_WAYLAND)
        if (egl->wl_egl_window)
            wl_egl_window_destroy(egl->wl_egl_window);
#endif
    }
#endif
}

static int egl_resize(struct glcontext *ctx, uint32_t width, uint32_t height)
{
    struct egl_priv *egl = ctx->priv_data;

#if defined(TARGET_ANDROID)
    const int w_width = ANativeWindow_getWidth(egl->native_window);
    const int w_height = ANativeWindow_getHeight(egl->native_window);
    if (w_width < 0 || w_height < 0) {
        LOG(ERROR, "could not get the native window size: %dx%d", w_width, w_height);
        return NGPU_ERROR_EXTERNAL;
    }
    GLint format;
    eglGetConfigAttrib(egl->display, egl->config, EGL_NATIVE_VISUAL_ID, &format);
    /* Resize the native window buffers to the native window size. This
     * ensures that the current EGL buffer will be of the same size as the
     * native window after a resize. See:
     * https://www.khronos.org/registry/EGL/sdk/docs/man/html/eglSwapBuffers.xhtml */
    int ret = ANativeWindow_setBuffersGeometry(egl->native_window, w_width, w_height, format);
    if (ret < 0)
        return NGPU_ERROR_EXTERNAL;
#endif

#if defined(HAVE_WAYLAND)
    if (ctx->platform == NGPU_PLATFORM_WAYLAND)
        wl_egl_window_resize(egl->wl_egl_window, (EGLint)width, (EGLint)height, 0, 0);
#endif

    EGLint cur_width, cur_height;
    if (!eglQuerySurface(egl->display, egl->surface, EGL_WIDTH, &cur_width) ||
        !eglQuerySurface(egl->display, egl->surface, EGL_HEIGHT, &cur_height)) {
        LOG(ERROR, "could not query surface dimensions: %s", ngpu_eglGetErrorStr());
        return NGPU_ERROR_EXTERNAL;
    }
    if (cur_width < 0 || cur_height < 0) {
        LOG(ERROR, "invalid surface dimensions: %dx%d", cur_width, cur_height);
        return NGPU_ERROR_EXTERNAL;
    }
    ctx->width = (uint32_t)cur_width;
    ctx->height = (uint32_t)cur_height;

    return 0;
}

static int egl_make_current(struct glcontext *ctx, int current)
{
    EGLBoolean ret;
    struct egl_priv *egl = ctx->priv_data;

    if (current) {
        ret = eglMakeCurrent(egl->display, egl->surface, egl->surface, egl->handle);
    } else {
        ret = eglMakeCurrent(egl->display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    }

    return ret ? 0 : NGPU_ERROR_EXTERNAL;
}

static void egl_swap_buffers(struct glcontext *ctx)
{
    struct egl_priv *egl = ctx->priv_data;

    if (ctx->offscreen)
        return;

    EGLBoolean ret = eglSwapBuffers(egl->display, egl->surface);
    if (!ret)
        LOG(ERROR, "could not swap buffers: %s", ngpu_eglGetErrorStr());
}

static int egl_set_swap_interval(struct glcontext *ctx, int interval)
{
    struct egl_priv *egl = ctx->priv_data;

    if (!ctx->offscreen)
        eglSwapInterval(egl->display, interval);

    return 0;
}

static void egl_set_surface_pts(struct glcontext *ctx, double t)
{
#if defined(TARGET_ANDROID)
    if (ctx->offscreen) {
        LOG(WARNING, "setting surface pts is not supported with offscreen rendering");
        return;
    }

    struct egl_priv *egl = ctx->priv_data;

    if (egl->PresentationTimeANDROID) {
        EGLnsecsANDROID pts = (EGLnsecsANDROID)(t * 1000000000);
        egl->PresentationTimeANDROID(egl->display, egl->surface, pts);
    }
#endif
}

static void *egl_get_proc_address(struct glcontext *ctx, const char *name)
{
    return eglGetProcAddress(name);
}

static uintptr_t get_display(struct glcontext *ctx)
{
    struct egl_priv *egl = ctx->priv_data;
    return (uintptr_t)egl->native_display;
}

static uintptr_t egl_get_handle(struct glcontext *ctx)
{
    struct egl_priv *egl = ctx->priv_data;
    return (uintptr_t)egl->handle;
}

const struct glcontext_class ngpu_glcontext_egl_class = {
    .init = egl_init,
    .uninit = egl_uninit,
    .resize = egl_resize,
    .make_current = egl_make_current,
    .swap_buffers = egl_swap_buffers,
    .set_swap_interval = egl_set_swap_interval,
    .set_surface_pts = egl_set_surface_pts,
    .get_proc_address = egl_get_proc_address,
    .get_handle = egl_get_handle,
    .get_display = get_display,
    .priv_size = sizeof(struct egl_priv),
};
