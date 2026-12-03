/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#include <vulkan/vulkan.h>

#include "utils/log.h"
#include "libnopeutil/utils.h"
#include "vulkan/cmd_buffer_vk.h"
#include "vulkan/ctx_vk.h"
#include "vulkan/fence_vk.h"
#include "vulkan/priv_vk.h"
#include "vulkan/vkcontext.h"
#include "vulkan/vkutils.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/refcount.h"

#if defined(TARGET_ANDROID)
#include <fcntl.h>
#include <unistd.h>
#endif

static void release_export_sem(struct ngpu_fence *s)
{
    struct ngpu_fence_vk *s_priv = NGPU_PRIV_VK(s);
    if (s_priv->export_sem == VK_NULL_HANDLE)
        return;
    ngpu_ctx_vk_release_export_sem(s->gpu_ctx, s_priv->export_sem, s_priv->exported);
    s_priv->export_sem = VK_NULL_HANDLE;
    s_priv->exported = false;
#if defined(TARGET_ANDROID)
    if (s_priv->sync_fd >= 0)
        close(s_priv->sync_fd);
    s_priv->sync_fd = -1;
#endif
}

static void fence_vk_release(void **sp)
{
    struct ngpu_fence *s = *sp;
    if (!s)
        return;

    release_export_sem(s);
    npriv_freep(sp);
}

struct ngpu_fence *ngpu_fence_vk_create(struct ngpu_ctx *ctx)
{
    struct ngpu_fence_vk *s = npriv_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;

    s->parent.rc = NPRIV_RC_CREATE(fence_vk_release);
    s->parent.gpu_ctx = ctx;
#if defined(TARGET_ANDROID)
    s->sync_fd = -1;
#endif

    return (struct ngpu_fence *)s;
}

int ngpu_fence_vk_reset(struct ngpu_fence *s)
{
    struct ngpu_fence_vk *s_priv = NGPU_PRIV_VK(s);
    struct ngpu_ctx_vk *ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);

    s_priv->value = ++ctx_vk->timeline_value;
    release_export_sem(s);

    return 0;
}

int ngpu_fence_vk_wait(struct ngpu_fence *s)
{
    struct ngpu_fence_vk *s_priv = NGPU_PRIV_VK(s);
    struct ngpu_ctx_vk *ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = ctx_vk->vkcontext;

    const VkSemaphoreWaitInfo wait_info = {
        .sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
        .semaphoreCount = 1,
        .pSemaphores    = &ctx_vk->timeline_sem,
        .pValues        = &s_priv->value,
    };
    VkResult res = vk->funcs.WaitSemaphores(vk->device, &wait_info, UINT64_MAX);
    return ngpu_vk_res2ret(res);
}

int ngpu_fence_vk_is_signaled(struct ngpu_fence *s)
{
    struct ngpu_fence_vk *s_priv = NGPU_PRIV_VK(s);
    struct ngpu_ctx_vk *ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = ctx_vk->vkcontext;

    uint64_t value = 0;
    VkResult res = vk->funcs.GetSemaphoreCounterValue(vk->device, ctx_vk->timeline_sem, &value);
    if (res != VK_SUCCESS)
        return 0;
    return value >= s_priv->value;
}

VkResult ngpu_fence_vk_signal_export_sem(struct ngpu_fence *s, struct ngpu_cmd_buffer_vk *cmd_buffer)
{
    struct ngpu_fence_vk *s_priv = NGPU_PRIV_VK(s);

    npriv_assert(s_priv->export_sem == VK_NULL_HANDLE);
    VkResult res = ngpu_ctx_vk_get_export_sem(s->gpu_ctx, cmd_buffer->signal_value, &s_priv->export_sem);
    if (res != VK_SUCCESS)
        return res;

    ngpu_cmd_buffer_vk_add_signal_sem(cmd_buffer, s_priv->export_sem);
    return VK_SUCCESS;
}

int ngpu_fence_vk_export_sync_file(struct ngpu_fence *s, int *fdp)
{
#if defined(TARGET_ANDROID)
    struct ngpu_fence_vk *s_priv = NGPU_PRIV_VK(s);
    struct ngpu_ctx_vk *ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = ctx_vk->vkcontext;

    if (!vk->funcs.GetSemaphoreFdKHR)
        return NGPU_ERROR_UNSUPPORTED;
    if (s_priv->export_sem == VK_NULL_HANDLE)
        return NGPU_ERROR_INVALID_USAGE;

    int ret = 0;
    pthread_mutex_lock(&ctx_vk->export_sems_lock);
    if (!s_priv->exported) {
        const VkSemaphoreGetFdInfoKHR fd_info = {
            .sType      = VK_STRUCTURE_TYPE_SEMAPHORE_GET_FD_INFO_KHR,
            .semaphore  = s_priv->export_sem,
            .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        };
        int fd;
        VkResult res = vk->funcs.GetSemaphoreFdKHR(vk->device, &fd_info, &fd);
        if (res != VK_SUCCESS) {
            LOG(ERROR, "could not export the fence: %s", ngpu_vk_res2str(res));
            ret = ngpu_vk_res2ret(res);
            goto end;
        }
        s_priv->sync_fd = fd;
        s_priv->exported = true;
    }

    /* Vulkan can return -1 if the fence is already signaled */
    if (s_priv->sync_fd >= 0) {
        *fdp = fcntl(s_priv->sync_fd, F_DUPFD_CLOEXEC, 0);
        if (*fdp < 0)
            ret = NGPU_ERROR_EXTERNAL;
    }
end:
    pthread_mutex_unlock(&ctx_vk->export_sems_lock);
    return ret;
#else
    return NGPU_ERROR_UNSUPPORTED;
#endif
}

void ngpu_fence_vk_freep(struct ngpu_fence **sp) { NPRIV_RC_UNREFP(sp); }
