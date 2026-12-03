/*
 * Copyright 2025-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#include "utils/log.h"
#include "opengl/ctx_gl.h"
#include "opengl/fence_gl.h"
#include "nopegpu/nopegpu_opengl.h"
#include "opengl/priv_gl.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

#if defined(TARGET_ANDROID)
#include "opengl/egl.h"
#endif

static void fence_gl_release(void **sp)
{
    struct ngpu_fence *s = *sp;
    if (!s)
        return;

    ngpu_fence_reset(s);

    npriv_freep(sp);
}

struct ngpu_fence *ngpu_fence_gl_create(struct ngpu_ctx *ctx)
{
    struct ngpu_fence_gl *s = npriv_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;

    s->parent.rc = NPRIV_RC_CREATE(fence_gl_release);
    s->parent.gpu_ctx = ctx;

    return (struct ngpu_fence *)s;
}

int ngpu_fence_gl_reset(struct ngpu_fence *s)
{
    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);
    struct ngpu_ctx_gl *gpu_ctx_gl = NGPU_PRIV_GL(s->gpu_ctx);
    struct glcontext *gl = gpu_ctx_gl->glcontext;

    if (s_priv->fence) {
        gl->funcs.DeleteSync(s_priv->fence);
        s_priv->fence = 0;
    }

    return 0;
}

int ngpu_fence_gl_insert(struct ngpu_fence *s)
{
    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);
    struct ngpu_ctx_gl *gpu_ctx_gl = NGPU_PRIV_GL(s->gpu_ctx);
    struct glcontext *gl = gpu_ctx_gl->glcontext;

    npriv_assert(s_priv->fence == 0);
    s_priv->fence = gl->funcs.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);

    /*
     * Ensure that the sync object is in the GPU's command queue so it is
     * observable from another context via glWaitSync() / glClientWaitSync().
     */
    gl->funcs.Flush();

    return 0;
}

int ngpu_fence_gl_wait_gpu(struct ngpu_fence *s)
{
    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);
    struct ngpu_ctx_gl *gpu_ctx_gl = NGPU_PRIV_GL(s->gpu_ctx);
    struct glcontext *gl = gpu_ctx_gl->glcontext;

    if (s_priv->fence == 0)
        return 0;

    gl->funcs.WaitSync(s_priv->fence, 0, GL_TIMEOUT_IGNORED);

    return 0;
}

int ngpu_fence_gl_wait(struct ngpu_fence *s)
{
    struct ngpu_ctx_gl *gpu_ctx_gl = NGPU_PRIV_GL(s->gpu_ctx);
    struct glcontext *gl = gpu_ctx_gl->glcontext;
    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);

    if (s_priv->fence == 0)
        return 0;

    GLenum ret = gl->funcs.ClientWaitSync(s_priv->fence, GL_SYNC_FLUSH_COMMANDS_BIT, UINT64_MAX);
    if (ret == GL_TIMEOUT_EXPIRED) {
        LOG(ERROR, "fence timeout expired");
        return NGPU_ERROR_GRAPHICS_GENERIC;
    } else if (ret == GL_WAIT_FAILED) {
        LOG(ERROR, "fence wait failed");
        return NGPU_ERROR_GRAPHICS_GENERIC;
    }

    return 0;
}

int ngpu_fence_gl_is_signaled(struct ngpu_fence *s)
{
    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);

    if (s_priv->fence == 0)
        return 0;

    struct ngpu_ctx_gl *gpu_ctx_gl = NGPU_PRIV_GL(s->gpu_ctx);
    struct glcontext *gl = gpu_ctx_gl->glcontext;

    GLenum ret = gl->funcs.ClientWaitSync(s_priv->fence, 0, 0);
    return ret == GL_ALREADY_SIGNALED || ret == GL_CONDITION_SATISFIED;
}

int ngpu_fence_gl_export_sync_file(struct ngpu_fence *s, int *fdp)
{
#if defined(TARGET_ANDROID)
    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);
    struct ngpu_ctx_gl *gpu_ctx_gl = NGPU_PRIV_GL(s->gpu_ctx);
    struct glcontext *gl = gpu_ctx_gl->glcontext;

    if (!s_priv->fence)
        return NGPU_ERROR_INVALID_USAGE;

    if (!NPRIV_HAS_ALL_FLAGS(gl->features, NGPU_FEATURE_GL_EGL_ANDROID_NATIVE_FENCE_SYNC))
        return NGPU_ERROR_GRAPHICS_UNSUPPORTED;

    EGLSyncKHR sync = ngpu_eglCreateSyncKHR(gl, EGL_SYNC_NATIVE_FENCE_ANDROID, NULL);
    if (sync == EGL_NO_SYNC_KHR) {
        LOG(ERROR, "could not create the native fence");
        return NGPU_ERROR_EXTERNAL;
    }

    gl->funcs.Flush();
    const EGLint fd = ngpu_eglDupNativeFenceFDANDROID(gl, sync);
    ngpu_eglDestroySyncKHR(gl, sync);
    if (fd == EGL_NO_NATIVE_FENCE_FD_ANDROID) {
        LOG(ERROR, "could not export the native fence");
        return NGPU_ERROR_EXTERNAL;
    }

    *fdp = fd;
    return 0;
#else
    return NGPU_ERROR_UNSUPPORTED;
#endif
}

void ngpu_fence_gl_freep(struct ngpu_fence **sp) { NPRIV_RC_UNREFP(sp); }

void *ngpu_fence_gl_get_sync(const struct ngpu_fence *s)
{
    const struct ngpu_fence_gl *s_priv = (const struct ngpu_fence_gl *)s;
    return s_priv->fence;
}

struct ngpu_fence *ngpu_fence_gl_create_from_sync(struct ngpu_ctx *ctx, void *sync)
{
    struct ngpu_fence *s = ngpu_fence_gl_create(ctx);
    if (!s)
        return NULL;

    struct ngpu_fence_gl *s_priv = NGPU_PRIV_GL(s);
    s_priv->fence = (GLsync)sync;

    return s;
}
