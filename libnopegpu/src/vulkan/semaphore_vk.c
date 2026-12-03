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

#include "config.h"

#include <vulkan/vulkan.h>

#if defined(TARGET_ANDROID)
#include <unistd.h>
#endif

#include "libnopeutil/memory.h"
#include "libnopeutil/refcount.h"
#include "utils/log.h"
#include "vulkan/ctx_vk.h"
#include "vulkan/priv_vk.h"
#include "vulkan/semaphore_vk.h"
#include "vulkan/vkcontext.h"
#include "vulkan/vkutils.h"

static void semaphore_vk_freep(void **sp)
{
    struct ngpu_semaphore_vk *s = *sp;
    if (!s)
        return;

    struct vkcontext *vk = NGPU_PRIV_VK(s->gpu_ctx)->vkcontext;
    vk->funcs.DestroySemaphore(vk->device, s->sem, NULL);
    npriv_freep(sp);
}

struct ngpu_semaphore_vk *ngpu_semaphore_vk_create(struct ngpu_ctx *gpu_ctx)
{
    struct ngpu_semaphore_vk *s = npriv_calloc(1, sizeof(*s));
    s->rc = NPRIV_RC_CREATE(semaphore_vk_freep);
    s->gpu_ctx = gpu_ctx;
    return s;
}

int ngpu_semaphore_vk_init_from_sync_file(struct ngpu_semaphore_vk *s, int fence_fd)
{
#if defined(TARGET_ANDROID)
    struct vkcontext *vk = NGPU_PRIV_VK(s->gpu_ctx)->vkcontext;

    if (!vk->funcs.ImportSemaphoreFdKHR) {
        LOG(ERROR, "fence import is not supported");
        return NGPU_ERROR_GRAPHICS_UNSUPPORTED;
    }

    const VkSemaphoreCreateInfo sem_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };
    VkResult res = vk->funcs.CreateSemaphore(vk->device, &sem_info, NULL, &s->sem);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "could not create semaphore: %s", ngpu_vk_res2str(res));
        return NGPU_ERROR_GRAPHICS_GENERIC;
    }

    const int fd = dup(fence_fd);
    if (fd == -1) {
        LOG(ERROR, "could not dup file descriptor (fd=%d)", fence_fd);
        return NGPU_ERROR_EXTERNAL;
    }

    const VkImportSemaphoreFdInfoKHR import_info = {
        .sType      = VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_FD_INFO_KHR,
        .semaphore  = s->sem,
        .flags      = VK_SEMAPHORE_IMPORT_TEMPORARY_BIT,
        .handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
        .fd         = fd,
    };
    res = vk->funcs.ImportSemaphoreFdKHR(vk->device, &import_info);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "could not import semaphore fd: %s", ngpu_vk_res2str(res));
        close(fd);
        return NGPU_ERROR_GRAPHICS_GENERIC;
    }

    return 0;
#else
    return NGPU_ERROR_UNSUPPORTED;
#endif
}

struct ngpu_semaphore_vk *ngpu_semaphore_vk_ref(struct ngpu_semaphore_vk *s)
{
    return NPRIV_RC_REF(s);
}

void ngpu_semaphore_vk_unrefp(struct ngpu_semaphore_vk **sp)
{
    NPRIV_RC_UNREFP(sp);
}
