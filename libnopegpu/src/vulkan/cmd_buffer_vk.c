/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2022 GoPro Inc.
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

#include "vulkan/buffer_vk.h"
#include "vulkan/cmd_buffer_vk.h"
#include "vulkan/ctx_vk.h"
#include "vulkan/fence_vk.h"
#include "vulkan/priv_vk.h"
#include "vulkan/texture_vk.h"
#include "vulkan/vkutils.h"
#include "libnopeutil/darray.h"
#include "utils/log.h"
#include "libnopeutil/memory.h"

static void cmd_buffer_vk_freep(void **sp)
{
    struct ngpu_cmd_buffer_vk *s = *sp;
    if (!s)
        return;

    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    /*
     * A transient command buffer can still be in flight when its last
     * reference is dropped.
     */
    ngpu_cmd_buffer_vk_wait(s);

    npriv_darray_reset(&s->refs);
    npriv_darray_reset(&s->buffer_refs);
    npriv_darray_reset(&s->texture_refs);

    npriv_darray_reset(&s->wait_sems);
    npriv_darray_reset(&s->wait_stages);
    npriv_darray_reset(&s->wait_values);
    npriv_darray_reset(&s->signal_sems);
    npriv_darray_reset(&s->signal_values);

    vk->funcs.FreeCommandBuffers(vk->device, s->pool, 1, &s->cmd_buf);

    npriv_freep(sp);
}

struct ngpu_cmd_buffer_vk *ngpu_cmd_buffer_vk_create(struct ngpu_ctx *gpu_ctx)
{
    struct ngpu_cmd_buffer_vk *s = npriv_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->rc = NPRIV_RC_CREATE(cmd_buffer_vk_freep);
    s->gpu_ctx = gpu_ctx;
    return s;
}

static void unref_rc(void *user_arg, void *data)
{
    struct npriv_rc **rcp = data;
    NPRIV_RC_UNREFP(rcp);
}

static void unref_buffer(void *user_arg, void *data)
{
    struct ngpu_cmd_buffer_vk *cmd_buffer = user_arg;
    struct ngpu_buffer **bufferp = data;

    if (!*bufferp)
        return;

    ngpu_buffer_vk_unref_cmd_buffer(*bufferp, cmd_buffer);
    ngpu_buffer_freep(bufferp);
}

static void unref_texture(void *user_arg, void *data)
{
    struct ngpu_cmd_buffer_vk *cmd_buffer = user_arg;
    struct ngpu_texture **texturep = data;

    if (!*texturep)
        return;

    ngpu_texture_vk_unref_cmd_buffer(*texturep, cmd_buffer);
    ngpu_texture_freep(texturep);
}

void ngpu_cmd_buffer_vk_freep(struct ngpu_cmd_buffer_vk **sp)
{
    NPRIV_RC_UNREFP(sp);
}

VkResult ngpu_cmd_buffer_vk_init(struct ngpu_cmd_buffer_vk *s, int type)
{
    struct ngpu_ctx *gpu_ctx = s->gpu_ctx;
    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    s->type = type;
    s->pool = gpu_ctx_vk->cmd_pool;

    const VkCommandBufferAllocateInfo allocate_info = {
        .sType              = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO,
        .commandPool        = s->pool,
        .level              = VK_COMMAND_BUFFER_LEVEL_PRIMARY,
        .commandBufferCount = 1,
    };
    VkResult res = vk->funcs.AllocateCommandBuffers(vk->device, &allocate_info, &s->cmd_buf);
    if (res != VK_SUCCESS)
        return res;

    npriv_darray_set_free_func(&s->refs, unref_rc, NULL);
    npriv_darray_set_free_func(&s->buffer_refs, unref_buffer, s);
    npriv_darray_set_free_func(&s->texture_refs, unref_texture, s);

    return VK_SUCCESS;
}

void ngpu_cmd_buffer_vk_add_wait_sem(struct ngpu_cmd_buffer_vk *s, VkSemaphore sem, VkPipelineStageFlags stage)
{
    ngpu_cmd_buffer_vk_add_wait_timeline(s, sem, stage, 0);
}

void ngpu_cmd_buffer_vk_add_wait_timeline(struct ngpu_cmd_buffer_vk *s, VkSemaphore sem, VkPipelineStageFlags stage, uint64_t value)
{
    npriv_darray_push(&s->wait_sems, sem);
    npriv_darray_push(&s->wait_stages, stage);
    npriv_darray_push(&s->wait_values, value);
}

void ngpu_cmd_buffer_vk_add_signal_sem(struct ngpu_cmd_buffer_vk *s, VkSemaphore sem)
{
    ngpu_cmd_buffer_vk_add_signal_timeline(s, sem, 0);
}

void ngpu_cmd_buffer_vk_add_signal_timeline(struct ngpu_cmd_buffer_vk *s, VkSemaphore sem, uint64_t value)
{
    npriv_darray_push(&s->signal_sems, sem);
    npriv_darray_push(&s->signal_values, value);
}

void ngpu_cmd_buffer_vk_ref(struct ngpu_cmd_buffer_vk *s, struct npriv_rc *rc)
{
    npriv_darray_push(&s->refs, rc);
    NPRIV_RC_REF(rc);
}

void ngpu_cmd_buffer_vk_ref_buffer(struct ngpu_cmd_buffer_vk *s, struct ngpu_buffer *buffer)
{
    ngpu_cmd_buffer_vk_ref(s, (struct npriv_rc *)buffer);

    npriv_darray_push(&s->buffer_refs, buffer);
    NPRIV_RC_REF(buffer);

    ngpu_buffer_vk_ref_cmd_buffer(buffer, s);
}

void ngpu_cmd_buffer_vk_ref_texture(struct ngpu_cmd_buffer_vk *s, struct ngpu_texture *texture)
{
    ngpu_cmd_buffer_vk_ref(s, (struct npriv_rc *)texture);

    npriv_darray_push(&s->texture_refs, texture);
    NPRIV_RC_REF(texture);

    ngpu_texture_vk_ref_cmd_buffer(texture, s);
}

VkResult ngpu_cmd_buffer_vk_begin(struct ngpu_cmd_buffer_vk *s)
{
    s->applied_bindgroup = NULL;
    s->applied_bindgroup_pipeline = NULL;
    npriv_darray_clear(&s->refs);
    npriv_darray_clear(&s->buffer_refs);
    npriv_darray_clear(&s->texture_refs);

    npriv_darray_clear(&s->wait_sems);
    npriv_darray_clear(&s->wait_stages);
    npriv_darray_clear(&s->wait_values);
    npriv_darray_clear(&s->signal_sems);
    npriv_darray_clear(&s->signal_values);

    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    vk->funcs.ResetCommandBuffer(s->cmd_buf, 0);

    const VkCommandBufferBeginInfo cmd_buf_begin_info = {
        .sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT,
    };
    return vk->funcs.BeginCommandBuffer(s->cmd_buf, &cmd_buf_begin_info);
}

/* The recorded commands cannot be dropped (e.g. the ownership transfers of the imported textures) */
static VkResult abort_on_oom(VkResult res)
{
    if (res == VK_ERROR_OUT_OF_HOST_MEMORY || res == VK_ERROR_OUT_OF_DEVICE_MEMORY)
        npriv_oom();
    return res;
}

VkResult ngpu_cmd_buffer_vk_submit(struct ngpu_cmd_buffer_vk *s, struct ngpu_fence *wait_fence, struct ngpu_fence *signal_fence)
{
    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    VkResult res = vk->funcs.EndCommandBuffer(s->cmd_buf);
    if (res != VK_SUCCESS)
        return abort_on_oom(res);

    if (wait_fence) {
        const VkSemaphore timeline_sem = NGPU_PRIV_VK(wait_fence->gpu_ctx)->timeline_sem;
        const uint64_t wait_value = NGPU_PRIV_VK(wait_fence)->value;
        const VkPipelineStageFlags stage_flags = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        ngpu_cmd_buffer_vk_add_wait_timeline(s, timeline_sem, stage_flags, wait_value);

        if (wait_fence->gpu_ctx != s->gpu_ctx)
            NGPU_CMD_BUFFER_VK_REF(s, wait_fence->gpu_ctx);
    }

    if (signal_fence) {
        int ret = ngpu_fence_reset(signal_fence);
        if (ret < 0)
            return VK_ERROR_UNKNOWN;
    }

    s->signal_value = ++gpu_ctx_vk->timeline_value;

    ngpu_cmd_buffer_vk_add_signal_timeline(s, gpu_ctx_vk->timeline_sem, s->signal_value);

#if defined(TARGET_ANDROID)
    if (signal_fence && vk->funcs.GetSemaphoreFdKHR) {
        res = ngpu_fence_vk_signal_export_sem(signal_fence, s);
        if (res != VK_SUCCESS)
            LOG(WARNING, "the fence cannot be exported: %s", ngpu_vk_res2str(res));
    }
#endif

    const VkTimelineSemaphoreSubmitInfo timeline_info = {
        .sType                     = VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO,
        .waitSemaphoreValueCount   = (uint32_t)s->wait_values.count,
        .pWaitSemaphoreValues      = s->wait_values.data,
        .signalSemaphoreValueCount = (uint32_t)s->signal_values.count,
        .pSignalSemaphoreValues    = s->signal_values.data,
    };

    const VkSubmitInfo submit_info = {
        .sType                = VK_STRUCTURE_TYPE_SUBMIT_INFO,
        .pNext                = &timeline_info,
        .waitSemaphoreCount   = (uint32_t)s->wait_sems.count,
        .pWaitSemaphores      = s->wait_sems.data,
        .pWaitDstStageMask    = s->wait_stages.data,
        .commandBufferCount   = 1,
        .pCommandBuffers      = &s->cmd_buf,
        .signalSemaphoreCount = (uint32_t)s->signal_sems.count,
        .pSignalSemaphores    = s->signal_sems.data,
    };

    pthread_mutex_lock(&vk->queue_lock);
    res = vk->funcs.QueueSubmit(vk->graphic_queue, 1, &submit_info, VK_NULL_HANDLE);
    pthread_mutex_unlock(&vk->queue_lock);
    if (res != VK_SUCCESS)
        return abort_on_oom(res);

    s->submitted = VK_TRUE;

    npriv_darray_push(&gpu_ctx_vk->pending_cmd_buffers, s);

    npriv_darray_clear(&s->wait_sems);
    npriv_darray_clear(&s->wait_stages);
    npriv_darray_clear(&s->wait_values);
    npriv_darray_clear(&s->signal_sems);
    npriv_darray_clear(&s->signal_values);

    return VK_SUCCESS;
}

VkResult ngpu_cmd_buffer_vk_wait(struct ngpu_cmd_buffer_vk *s)
{
    if (!s->submitted)
        return VK_SUCCESS;
    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(s->gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    if (s->submitted) {
        const VkSemaphoreWaitInfo wait_info = {
            .sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
            .semaphoreCount = 1,
            .pSemaphores    = &gpu_ctx_vk->timeline_sem,
            .pValues        = &s->signal_value,
        };
        VkResult res = vk->funcs.WaitSemaphores(vk->device, &wait_info, UINT64_MAX);
        if (res != VK_SUCCESS)
            return res;
    }
    s->submitted = VK_FALSE;

    npriv_darray_clear(&s->refs);
    npriv_darray_clear(&s->buffer_refs);
    npriv_darray_clear(&s->texture_refs);

    size_t i = 0;
    while (i < gpu_ctx_vk->pending_cmd_buffers.count) {
        if (gpu_ctx_vk->pending_cmd_buffers.data[i] == s) {
            npriv_darray_remove(&gpu_ctx_vk->pending_cmd_buffers, i);
            continue;
        }
        i++;
    }

    return VK_SUCCESS;
}

VkResult ngpu_cmd_buffer_vk_begin_transient(struct ngpu_ctx *gpu_ctx, int type, struct ngpu_cmd_buffer_vk **sp)
{
    struct ngpu_cmd_buffer_vk *s = ngpu_cmd_buffer_vk_create(gpu_ctx);
    if (!s)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    VkResult res = ngpu_cmd_buffer_vk_init(s, type);
    if (res != VK_SUCCESS)
        goto fail;

    res = ngpu_cmd_buffer_vk_begin(s);
    if (res != VK_SUCCESS)
        goto fail;

    *sp = s;
    return VK_SUCCESS;

fail:
    ngpu_cmd_buffer_vk_freep(&s);
    return res;
}

VkResult ngpu_cmd_buffer_vk_execute_transient(struct ngpu_cmd_buffer_vk **sp)
{
    struct ngpu_cmd_buffer_vk *s = *sp;
    if (!s)
        return VK_SUCCESS;

    VkResult res = ngpu_cmd_buffer_vk_submit(s, NULL, NULL);
    if (res != VK_SUCCESS)
        goto done;

    res = ngpu_cmd_buffer_vk_wait(s);

done:
    ngpu_cmd_buffer_vk_freep(sp);
    return res;
}
