/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2023 Nope Forge
 * Copyright 2018-2022 GoPro Inc.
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

#include <string.h>
#include <inttypes.h>
#include <stdlib.h>
#include <limits.h>

#include <vulkan/vulkan.h>

#include "libnopeutil/darray.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/time.h"
#include "utils/log.h"

#include "nopegpu/nopegpu_vulkan.h"
#include "vulkan/bindgroup_vk.h"
#include "vulkan/buffer_vk.h"
#include "vulkan/ctx_vk.h"
#include "vulkan/format_vk.h"
#include "vulkan/glslang_utils.h"
#include "vulkan/pipeline_vk.h"
#include "vulkan/priv_vk.h"
#include "vulkan/program_vk.h"
#include "vulkan/rendertarget_vk.h"
#include "vulkan/fence_vk.h"
#include "vulkan/texture_vk.h"
#include "vulkan/vkcontext.h"
#include "vulkan/vkutils.h"

#if DEBUG_GPU_CAPTURE
#include "capture.h"
#endif

static VkResult create_dummy_texture(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    s_priv->dummy_texture = ngpu_texture_create(s);
    if (!s_priv->dummy_texture)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    const struct ngpu_texture_params params = {
        .type    = NGPU_TEXTURE_TYPE_2D,
        .format  = NGPU_FORMAT_R8G8B8A8_UNORM,
        .width   = 1,
        .height  = 1,
        .samples = 1,
        .usage   = NGPU_TEXTURE_USAGE_SAMPLED_BIT |
                   NGPU_TEXTURE_USAGE_STORAGE_BIT |
                   NGPU_TEXTURE_USAGE_TRANSFER_DST_BIT,
    };

    int ret = ngpu_texture_init(s_priv->dummy_texture, &params);
    if (ret < 0)
        return VK_ERROR_UNKNOWN;

    const uint8_t buf[4] = {0};
    ret = ngpu_texture_upload(s_priv->dummy_texture, buf, 0);
    if (ret < 0)
        return VK_ERROR_UNKNOWN;

    return VK_SUCCESS;
}

static void destroy_dummy_texture(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    ngpu_texture_freep(&s_priv->dummy_texture);
}

static VkResult create_texture(struct ngpu_ctx *s, enum ngpu_format format, uint32_t samples, uint32_t usage, struct ngpu_texture **texturep)
{
    const struct ngpu_ctx_params *ctx_params = &s->params;

    struct ngpu_texture *texture = ngpu_texture_create(s);
    if (!texture)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    const struct ngpu_texture_params params = {
        .type    = NGPU_TEXTURE_TYPE_2D,
        .format  = format,
        .width   = ctx_params->width,
        .height  = ctx_params->height,
        .samples = samples,
        .usage   = usage,
    };

    int ret = ngpu_texture_init(texture, &params);
    if (ret < 0) {
        ngpu_texture_freep(&texture);
        return VK_ERROR_UNKNOWN;
    }

    *texturep = texture;

    return VK_SUCCESS;
}

static VkResult create_rendertarget(struct ngpu_ctx *s,
                                    struct ngpu_texture *color,
                                    struct ngpu_texture *resolve_color,
                                    struct ngpu_texture *depth_stencil,
                                    struct ngpu_rendertarget **rendertargetp)
{
    const struct ngpu_ctx_params *ctx_params = &s->params;

    struct ngpu_rendertarget *rendertarget = ngpu_rendertarget_create(s);
    if (!rendertarget)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    const struct ngpu_rendertarget_params params = {
        .width = ctx_params->width,
        .height = ctx_params->height,
        .nb_colors = 1,
        .colors[0] = {
            .attachment     = color,
            .resolve_target = resolve_color,
            .load_op        = NGPU_LOAD_OP_CLEAR,
            .clear_value[0] = ctx_params->clear_color[0],
            .clear_value[1] = ctx_params->clear_color[1],
            .clear_value[2] = ctx_params->clear_color[2],
            .clear_value[3] = ctx_params->clear_color[3],
            .store_op       = NGPU_STORE_OP_STORE,
        },
        .depth_stencil = {
            .attachment = depth_stencil,
            .load_op    = NGPU_LOAD_OP_CLEAR,
            .store_op   = NGPU_STORE_OP_STORE,
        },
    };

    int ret = ngpu_rendertarget_init(rendertarget, &params);
    if (ret < 0) {
        ngpu_rendertarget_freep(&rendertarget);
        return VK_ERROR_UNKNOWN;
    }

    *rendertargetp = rendertarget;

    return VK_SUCCESS;
}

static void free_texture(void *user_arg, void *data)
{
    struct ngpu_texture **texturep = data;
    ngpu_texture_freep(texturep);
}

static void free_rendertarget(void *user_arg, void *data)
{
    struct ngpu_rendertarget **rtp = data;
    ngpu_rendertarget_freep(rtp);
}

#define COLOR_USAGE (NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | NGPU_TEXTURE_USAGE_TRANSFER_SRC_BIT)
#define DEPTH_USAGE NGPU_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT

static VkResult create_render_resources(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    const struct ngpu_ctx_params *ctx_params = &s->params;

    ngpu_darray_set_free_func(&s_priv->colors, free_texture, NULL);
    ngpu_darray_set_free_func(&s_priv->ms_colors, free_texture, NULL);
    ngpu_darray_set_free_func(&s_priv->depth_stencils, free_texture, NULL);
    ngpu_darray_set_free_func(&s_priv->rts, free_rendertarget, NULL);

    const enum ngpu_format color_format = ctx_params->offscreen
                           ? NGPU_FORMAT_R8G8B8A8_UNORM
                           : ngpu_format_vk_to_ngl(s_priv->surface_format.format);
    const enum ngpu_format ds_format = vk->preferred_depth_stencil_format;

    const uint32_t nb_images = ctx_params->offscreen ? s->nb_in_flight_frames : s_priv->nb_images;
    for (uint32_t i = 0; i < nb_images; i++) {
        struct ngpu_texture *color = NULL;
        if (ctx_params->offscreen) {
            VkResult res = create_texture(s, color_format, 0, COLOR_USAGE | NGPU_TEXTURE_USAGE_SAMPLED_BIT, &color);
            if (res != VK_SUCCESS)
                return res;
        } else {
            color = ngpu_texture_create(s);
            if (!color)
                return VK_ERROR_OUT_OF_HOST_MEMORY;

            const struct ngpu_texture_params params = {
                .type             = NGPU_TEXTURE_TYPE_2D,
                .format           = color_format,
                .width            = ctx_params->width,
                .height           = ctx_params->height,
                .usage            = COLOR_USAGE,
            };

            const struct ngpu_texture_vk_wrap_params wrap_params = {
                .params       = &params,
                .image        = s_priv->images[i],
                .image_layout = VK_IMAGE_LAYOUT_UNDEFINED,
            };

            VkResult res = ngpu_texture_vk_wrap(color, &wrap_params);
            if (res != VK_SUCCESS) {
                ngpu_texture_vk_freep(&color);
                return res;
            }
        }

        if (ngpu_darray_try_push(&s_priv->colors, color) < 0) {
            ngpu_texture_freep(&color);
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }

        struct ngpu_texture *depth_stencil = NULL;
        VkResult res = create_texture(s, ds_format, ctx_params->samples, DEPTH_USAGE, &depth_stencil);
        if (res != VK_SUCCESS)
            return res;

        if (ngpu_darray_try_push(&s_priv->depth_stencils, depth_stencil) < 0) {
            ngpu_texture_freep(&depth_stencil);
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }

        struct ngpu_texture *ms_color = NULL;
        if (ctx_params->samples) {
            res = create_texture(s, color_format, ctx_params->samples, COLOR_USAGE, &ms_color);
            if (res != VK_SUCCESS)
                return res;

            if (ngpu_darray_try_push(&s_priv->ms_colors, ms_color) < 0) {
                ngpu_texture_freep(&ms_color);
                return VK_ERROR_OUT_OF_HOST_MEMORY;
            }
        }

        struct ngpu_texture *target_color = ms_color ? ms_color : color;
        struct ngpu_texture *resolve_color = ms_color ? color : NULL;

        struct ngpu_rendertarget *rt = NULL;
        res = create_rendertarget(s, target_color, resolve_color, depth_stencil, &rt);
        if (res != VK_SUCCESS)
            return res;

        if (ngpu_darray_try_push(&s_priv->rts, rt) < 0) {
            ngpu_rendertarget_freep(&rt);
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
    }

    return VK_SUCCESS;
}

static void destroy_render_resources(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    ngpu_darray_reset(&s_priv->colors);
    ngpu_darray_reset(&s_priv->ms_colors);
    ngpu_darray_reset(&s_priv->depth_stencils);
    ngpu_darray_reset(&s_priv->rts);
}

static VkResult create_query_pool(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    const VkQueryPoolCreateInfo create_info = {
        .sType      = VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO,
        .queryType  = VK_QUERY_TYPE_TIMESTAMP,
        .queryCount = 2,
    };

    return vk->funcs.CreateQueryPool(vk->device, &create_info, NULL, &s_priv->query_pool);
}

static void destroy_query_pool(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    vk->funcs.DestroyQueryPool(vk->device, s_priv->query_pool, NULL);
}

static VkResult create_command_pool_and_buffers(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    const VkCommandPoolCreateInfo cmd_pool_create_info = {
        .sType            = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO,
        .queueFamilyIndex = vk->graphics_queue_index,
        .flags            = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT,
    };

    VkResult res = vk->funcs.CreateCommandPool(vk->device, &cmd_pool_create_info, NULL, &s_priv->cmd_pool);
    if (res != VK_SUCCESS)
        return res;

    s_priv->cmd_buffers = ngpu_try_calloc(s->nb_in_flight_frames, sizeof(struct ngpu_cmd_buffer_vk *));
    s_priv->update_cmd_buffers = ngpu_try_calloc(s->nb_in_flight_frames, sizeof(struct ngpu_cmd_buffer_vk *));
    if (!s_priv->cmd_buffers || !s_priv->update_cmd_buffers)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    for (uint32_t i = 0; i < s->nb_in_flight_frames; i++) {
        s_priv->cmd_buffers[i] = ngpu_cmd_buffer_vk_create(s);
        if (!s_priv->cmd_buffers[i])
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        res = ngpu_cmd_buffer_vk_init(s_priv->cmd_buffers[i], 0);
        if (res != VK_SUCCESS)
            return res;

        s_priv->update_cmd_buffers[i] = ngpu_cmd_buffer_vk_create(s);
        if (!s_priv->update_cmd_buffers[i])
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        res = ngpu_cmd_buffer_vk_init(s_priv->update_cmd_buffers[i], 0);
        if (res != VK_SUCCESS)
            return res;
    }

    return VK_SUCCESS;
}

static void destroy_command_pool_and_buffers(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    if (s_priv->cmd_buffers) {
        for (uint32_t i = 0; i < s->nb_in_flight_frames; i++) {
            ngpu_cmd_buffer_vk_wait(s_priv->cmd_buffers[i]);
            ngpu_cmd_buffer_vk_freep(&s_priv->cmd_buffers[i]);
        }
        ngpu_freep(&s_priv->cmd_buffers);
    }

    if (s_priv->update_cmd_buffers) {
        for (uint32_t i = 0; i < s->nb_in_flight_frames; i++) {
            ngpu_cmd_buffer_vk_wait(s_priv->update_cmd_buffers[i]);
            ngpu_cmd_buffer_vk_freep(&s_priv->update_cmd_buffers[i]);
        }
        ngpu_freep(&s_priv->update_cmd_buffers);
    }

    vk->funcs.DestroyCommandPool(vk->device, s_priv->cmd_pool, NULL);

    ngpu_darray_reset(&s_priv->pending_cmd_buffers);
}

static VkResult create_timeline_semaphore(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    const VkSemaphoreTypeCreateInfo type_info = {
        .sType         = VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO,
        .semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE,
        .initialValue  = 0,
    };
    const VkSemaphoreCreateInfo sem_create_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &type_info,
    };
    return vk->funcs.CreateSemaphore(vk->device, &sem_create_info, NULL, &s_priv->timeline_sem);
}

static void destroy_timeline_semaphore(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    if (s_priv->timeline_sem)
        vk->funcs.DestroySemaphore(vk->device, s_priv->timeline_sem, NULL);
}

static void destroy_export_semaphores(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    ngpu_darray_foreach(export_sem, &s_priv->export_sems)
        vk->funcs.DestroySemaphore(vk->device, export_sem->sem, NULL);
    ngpu_darray_reset(&s_priv->export_sems);
}

static VkResult get_export_sem(struct ngpu_ctx *s, uint64_t value, VkSemaphore *semp)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    uint64_t completed = 0;
    VkResult res = vk->funcs.GetSemaphoreCounterValue(vk->device, s_priv->timeline_sem, &completed);
    if (res != VK_SUCCESS)
        return res;

    size_t i = 0;
    while (i < s_priv->export_sems.count) {
        struct ngpu_export_sem_vk *export_sem = &s_priv->export_sems.data[i];
        if (export_sem->in_use || export_sem->value >= completed) {
            i++;
            continue;
        }
        if (export_sem->exported) {
            export_sem->value = value;
            export_sem->in_use = true;
            export_sem->exported = false;
            *semp = export_sem->sem;
            return VK_SUCCESS;
        }
        vk->funcs.DestroySemaphore(vk->device, export_sem->sem, NULL);
        ngpu_darray_remove(&s_priv->export_sems, i);
    }

    const VkExportSemaphoreCreateInfo export_info = {
        .sType       = VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO,
        .handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT,
    };
    const VkSemaphoreCreateInfo sem_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
        .pNext = &export_info,
    };
    VkSemaphore sem;
    res = vk->funcs.CreateSemaphore(vk->device, &sem_info, NULL, &sem);
    if (res != VK_SUCCESS)
        return res;

    const struct ngpu_export_sem_vk export_sem = {.sem = sem, .value = value, .in_use = true};
    if (ngpu_darray_try_push(&s_priv->export_sems, export_sem) < 0) {
        vk->funcs.DestroySemaphore(vk->device, sem, NULL);
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }

    *semp = sem;
    return VK_SUCCESS;
}

VkResult ngpu_ctx_vk_get_export_sem(struct ngpu_ctx *s, uint64_t value, VkSemaphore *semp)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    pthread_mutex_lock(&s_priv->export_sems_lock);
    VkResult res = get_export_sem(s, value, semp);
    pthread_mutex_unlock(&s_priv->export_sems_lock);
    return res;
}

void ngpu_ctx_vk_release_export_sem(struct ngpu_ctx *s, VkSemaphore sem, bool exported)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    pthread_mutex_lock(&s_priv->export_sems_lock);
    bool found = false;
    ngpu_darray_foreach(export_sem, &s_priv->export_sems) {
        if (export_sem->sem == sem) {
            export_sem->in_use = false;
            export_sem->exported = exported;
            found = true;
            break;
        }
    }
    pthread_mutex_unlock(&s_priv->export_sems_lock);
    ngpu_assert(found);
}

static VkResult create_swapchain_semaphores(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    s_priv->image_avail_sems = ngpu_try_calloc(s_priv->nb_images, sizeof(VkSemaphore));
    if (!s_priv->image_avail_sems)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    s_priv->image_present_sems = ngpu_try_calloc(s_priv->nb_images, sizeof(VkSemaphore));
    if (!s_priv->image_present_sems)
        return VK_ERROR_OUT_OF_HOST_MEMORY;

    const VkSemaphoreCreateInfo sem_create_info = {
        .sType = VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
    };

    VkResult res;
    for (uint32_t i = 0; i < s_priv->nb_images; i++) {
        if ((res = vk->funcs.CreateSemaphore(vk->device, &sem_create_info, NULL,
                                     &s_priv->image_avail_sems[i])) != VK_SUCCESS ||
            (res = vk->funcs.CreateSemaphore(vk->device, &sem_create_info, NULL,
                                     &s_priv->image_present_sems[i])) != VK_SUCCESS)
            return res;
    }

    return VK_SUCCESS;
}

static void destroy_swapchain_semaphores(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    if (s_priv->image_avail_sems) {
        for (uint32_t i = 0; i < s_priv->nb_images; i++)
            vk->funcs.DestroySemaphore(vk->device, s_priv->image_avail_sems[i], NULL);
        ngpu_freep(&s_priv->image_avail_sems);
    }

    if (s_priv->image_present_sems) {
        for (uint32_t i = 0; i < s_priv->nb_images; i++)
            vk->funcs.DestroySemaphore(vk->device, s_priv->image_present_sems[i], NULL);
        ngpu_freep(&s_priv->image_present_sems);
    }
}

static VkResult select_swapchain_surface_format(const VkSurfaceFormatKHR *surface_formats,
                                                uint32_t nb_surface_formats,
                                                VkSurfaceFormatKHR *format)
{
    LOG(DEBUG, "available surface formats:");
    for (uint32_t i = 0; i < nb_surface_formats; i++) {
        LOG(DEBUG, "\tformat: %u, colorspace: %u",
            surface_formats[i].format,
            surface_formats[i].colorSpace);
    }

    for (uint32_t i = 0; i < nb_surface_formats; i++) {
        switch (surface_formats[i].format) {
        case VK_FORMAT_UNDEFINED:
            *format = (VkSurfaceFormatKHR) {
                .format     = VK_FORMAT_B8G8R8A8_UNORM,
                .colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR,
            };
            return VK_SUCCESS;
        case VK_FORMAT_R8G8B8A8_UNORM:
        case VK_FORMAT_B8G8R8A8_UNORM:
            if (surface_formats[i].colorSpace == VK_COLORSPACE_SRGB_NONLINEAR_KHR)
                *format = surface_formats[i];
            return VK_SUCCESS;
        default:
            break;
        }
    }
    return VK_ERROR_FORMAT_NOT_SUPPORTED;
}

static const char *get_vk_present_mode_str(VkPresentModeKHR mode)
{
    switch (mode) {
    case VK_PRESENT_MODE_IMMEDIATE_KHR:                 return "immediate";
    case VK_PRESENT_MODE_MAILBOX_KHR:                   return "mailbox";
    case VK_PRESENT_MODE_FIFO_KHR:                      return "fifo";
    case VK_PRESENT_MODE_FIFO_RELAXED_KHR:              return "fifo_relaxed";
    case VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR:     return "shared_demand_refresh";
    case VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR: return "shared_continuous_refresh";
    default:                                            return "unknown";
    }
}

static int present_mode_supported(const VkPresentModeKHR *modes, uint32_t nb_modes, VkPresentModeKHR mode)
{
    for (uint32_t i = 0; i < nb_modes; i++) {
        if (modes[i] == mode)
            return 1;
    }
    return 0;
}

static VkPresentModeKHR select_swapchain_present_mode(const VkPresentModeKHR *present_modes,
                                                     uint32_t nb_present_modes,
                                                     int swap_interval)
{
    LOG(DEBUG, "available surface present modes:");
    for (uint32_t i = 0; i < nb_present_modes; i++) {
        LOG(DEBUG, "\tmode: %s", get_vk_present_mode_str(present_modes[i]));
    }

    if (!swap_interval) {
        /*
         * When vsync is disabled use VK_PRESENT_MODE_IMMEDIATE_KHR or
         * VK_PRESENT_MODE_MAILBOX_KHR if available, otherwise fall back to
         * VK_PRESENT_MODE_FIFO_KHR which is guaranteed to be supported.
         */
        if (present_mode_supported(present_modes, nb_present_modes, VK_PRESENT_MODE_IMMEDIATE_KHR))
            return VK_PRESENT_MODE_IMMEDIATE_KHR;

        if (present_mode_supported(present_modes, nb_present_modes, VK_PRESENT_MODE_MAILBOX_KHR))
            return VK_PRESENT_MODE_MAILBOX_KHR;
    }

    return VK_PRESENT_MODE_FIFO_KHR;
}

static VkCompositeAlphaFlagBitsKHR select_swapchain_composite_alpha(const VkSurfaceCapabilitiesKHR *caps)
{
    if (caps->supportedCompositeAlpha & VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR)
        return VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR;
    if (caps->supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR)
        return VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    ngpu_assert(0);
}

static VkResult create_swapchain(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    struct ngpu_ctx_params *ctx_params = &s->params;

    VkResult res = vk->funcs.GetPhysicalDeviceSurfaceCapabilitiesKHR(vk->phy_device, s_priv->surface, &s_priv->surface_caps);
    if (res != VK_SUCCESS)
        return res;

    res = select_swapchain_surface_format(s_priv->surface_formats, s_priv->nb_surface_formats, &s_priv->surface_format);
    if (res != VK_SUCCESS)
        return res;

    const VkSurfaceCapabilitiesKHR caps = s_priv->surface_caps;
    s_priv->present_mode = select_swapchain_present_mode(s_priv->present_modes, s_priv->nb_present_modes, ctx_params->swap_interval);

    /*
     * If no size is requested, use the surface size when possible, as the
     * OpenGL backend does. The Vulkan specification reserves a current extent
     * of 0xFFFFFFFF for surfaces whose size is determined by the extent of the
     * swapchain (e.g. Wayland): in this case, the surface size is unknown and
     * a size must be requested.
     * See: https://docs.vulkan.org/spec/latest/chapters/VK_KHR_surface/wsi.html
     */
    if (!ctx_params->width && !ctx_params->height && caps.currentExtent.width != UINT32_MAX) {
        ctx_params->width  = caps.currentExtent.width;
        ctx_params->height = caps.currentExtent.height;
    }

    ctx_params->width  = NGPU_CLAMP(ctx_params->width,  caps.minImageExtent.width,  caps.maxImageExtent.width);
    ctx_params->height = NGPU_CLAMP(ctx_params->height, caps.minImageExtent.height, caps.maxImageExtent.height);
    LOG(DEBUG, "current extent: %ux%u", ctx_params->width, ctx_params->height);

    uint32_t img_count = caps.minImageCount + 1;
    if (caps.maxImageCount && img_count > caps.maxImageCount)
        img_count = caps.maxImageCount;
    LOG(DEBUG, "swapchain image count: %u [%u-%u]", img_count, caps.minImageCount, caps.maxImageCount);

    VkSwapchainCreateInfoKHR swapchain_create_info = {
        .sType            = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
        .surface          = s_priv->surface,
        .minImageCount    = img_count,
        .imageFormat      = s_priv->surface_format.format,
        .imageColorSpace  = s_priv->surface_format.colorSpace,
        .imageExtent      = {
            .width  = ctx_params->width,
            .height = ctx_params->height
        },
        .imageArrayLayers = 1,
        .imageUsage       = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
        .imageSharingMode = VK_SHARING_MODE_EXCLUSIVE,
        .preTransform     = caps.currentTransform,
        .compositeAlpha   = select_swapchain_composite_alpha(&caps),
        .presentMode      = s_priv->present_mode,
        .clipped          = VK_TRUE,
    };

    const uint32_t queue_family_indices[2] = {
        vk->graphics_queue_index,
        vk->present_queue_index,
    };
    if (queue_family_indices[0] != queue_family_indices[1]) {
        swapchain_create_info.imageSharingMode = VK_SHARING_MODE_CONCURRENT;
        swapchain_create_info.queueFamilyIndexCount = (uint32_t)NGPU_ARRAY_SIZE(queue_family_indices);
        swapchain_create_info.pQueueFamilyIndices = queue_family_indices;
    }

    res = vk->funcs.CreateSwapchainKHR(vk->device, &swapchain_create_info, NULL, &s_priv->swapchain);
    if (res != VK_SUCCESS)
        return res;

    res = vk->funcs.GetSwapchainImagesKHR(vk->device, s_priv->swapchain, &s_priv->nb_images, NULL);
    if (res != VK_SUCCESS)
        return res;

    VkImage *images = ngpu_try_realloc(s_priv->images, s_priv->nb_images, sizeof(VkImage));
    if (!images)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    s_priv->images = images;

    res = vk->funcs.GetSwapchainImagesKHR(vk->device, s_priv->swapchain, &s_priv->nb_images, s_priv->images);
    if (res != VK_SUCCESS)
        return res;

    return create_swapchain_semaphores(s);
}

static void destroy_swapchain(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    destroy_swapchain_semaphores(s);

    vk->funcs.DestroySwapchainKHR(vk->device, s_priv->swapchain, NULL);
    s_priv->swapchain = VK_NULL_HANDLE;

    ngpu_freep(&s_priv->images);
    s_priv->nb_images = 0;
}

static VkResult recreate_swapchain(struct ngpu_ctx *gpu_ctx, struct vkcontext *vk)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(gpu_ctx);


    pthread_mutex_lock(&vk->queue_lock);
    VkResult res = vk->funcs.DeviceWaitIdle(vk->device);
    pthread_mutex_unlock(&vk->queue_lock);
    if (res != VK_SUCCESS)
        return res;

    VkSurfaceCapabilitiesKHR surface_caps;
    res = vk->funcs.GetPhysicalDeviceSurfaceCapabilitiesKHR(vk->phy_device, s_priv->surface, &surface_caps);
    if (res != VK_SUCCESS)
        return res;

    /*
     * According to the Vulkan specification, on Windows, the window size may
     * become (0, 0) if the window is minimized and so a swapchain cannot be
     * created until the size changes.
     * See: https://www.khronos.org/registry/vulkan/specs/1.3-extensions/html/chap33.html#platformCreateSurface_win32
     */
    if (!surface_caps.currentExtent.width || !surface_caps.currentExtent.height)
        return VK_SUCCESS;

    destroy_render_resources(gpu_ctx);
    destroy_swapchain(gpu_ctx);

    if ((res = create_swapchain(gpu_ctx)) != VK_SUCCESS ||
        (res = create_render_resources(gpu_ctx)) != VK_SUCCESS)
        return res;

    return VK_SUCCESS;
}

static VkResult swapchain_acquire_image(struct ngpu_ctx *s, uint32_t *image_index)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    if (s_priv->recreate_swapchain) {
        VkResult res = recreate_swapchain(s, vk);
        if (res != VK_SUCCESS)
            return res;
        s_priv->recreate_swapchain = 0;
    }

    VkSemaphore sem = s_priv->image_avail_sems[s->current_frame_index];
    VkResult res = vk->funcs.AcquireNextImageKHR(vk->device, s_priv->swapchain,
                                         UINT64_MAX, sem, VK_NULL_HANDLE, image_index);
    switch (res) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
        break;
    case VK_ERROR_OUT_OF_DATE_KHR:
        res = recreate_swapchain(s, vk);
        if (res != VK_SUCCESS)
            return res;

        res = vk->funcs.AcquireNextImageKHR(vk->device, s_priv->swapchain,
                                    UINT64_MAX, sem, VK_NULL_HANDLE, image_index);
        if (res != VK_SUCCESS)
            return res;
        break;
    default:
        LOG(ERROR, "failed to acquire swapchain image: %s", ngpu_vk_res2str(res));
        return res;
    }

    const VkPipelineStageFlags stage_flags =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;

    ngpu_cmd_buffer_vk_add_wait_sem(s_priv->cur_cmd_buffer, sem, stage_flags);
    ngpu_cmd_buffer_vk_add_signal_sem(s_priv->cur_cmd_buffer, s_priv->image_present_sems[*image_index]);

    return VK_SUCCESS;
}

static VkResult swapchain_present_buffer(struct ngpu_ctx *s, double t)
{
    const struct ngpu_ctx_params *ctx_params = &s->params;
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    VkSemaphore sem = s_priv->image_present_sems[s_priv->cur_image_index];

    VkPresentInfoKHR present_info = {
        .sType              = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
        .waitSemaphoreCount = 1,
        .pWaitSemaphores    = &sem,
        .swapchainCount     = 1,
        .pSwapchains        = &s_priv->swapchain,
        .pImageIndices      = &s_priv->cur_image_index,
    };

    VkPresentTimeGOOGLE present_time = {
        .presentID = 0,
    };

    VkPresentTimesInfoGOOGLE present_time_info = {
        .sType = VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE,
        .swapchainCount = 1,
        .pTimes = &present_time,
    };

    if (ctx_params->set_surface_pts) {
        /*
         * On first frame, compute the presentation time offset based on
         * ngpu_gettime_relative() result converted to ns. This is mandatory as
         * setting desiredPresentTime to 0 specifies that the presentation
         * engine may display the image at any time. In practice, when
         * desiredPresentTime is set to 0 for the first frame, the Mediacodec
         * encoder providing the surface only encodes the first frame and
         * discards the others.
         */
        if (s_priv->present_time_offset == 0)
            s_priv->present_time_offset = ngpu_gettime_relative() * 1000;
        present_time.desiredPresentTime = (uint64_t)(s_priv->present_time_offset + (int64_t)(t * 1000000000));
        present_info.pNext = &present_time_info;
    }

    pthread_mutex_lock(&vk->queue_lock);
    VkResult res = vk->funcs.QueuePresentKHR(vk->present_queue, &present_info);
    pthread_mutex_unlock(&vk->queue_lock);
    switch (res) {
    case VK_SUCCESS:
    case VK_SUBOPTIMAL_KHR:
        break;
    case VK_ERROR_OUT_OF_DATE_KHR:
        /*
         * Silently ignore this error since the swapchain will be re-created on
         * the next frame.
         */
        break;
    default:
        LOG(ERROR, "failed to present image %s", ngpu_vk_res2str(res));
        return res;
    }

    return VK_SUCCESS;
}

static struct ngpu_ctx *vk_create(const struct ngpu_ctx_params *params)
{
    struct ngpu_ctx_vk *s = ngpu_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    if (pthread_mutex_init(&s->export_sems_lock, NULL)) {
        ngpu_freep(&s);
        return NULL;
    }
    return (struct ngpu_ctx *)s;
}

static uint32_t get_max_supported_samples(const VkPhysicalDeviceLimits *limits)
{
    const uint32_t max_color_samples = ngpu_vk_samples_to_ngl(limits->framebufferColorSampleCounts);
    const uint32_t max_depth_samples = ngpu_vk_samples_to_ngl(limits->framebufferDepthSampleCounts);
    const uint32_t max_stencil_samples = ngpu_vk_samples_to_ngl(limits->framebufferStencilSampleCounts);
    return NGPU_MIN(max_color_samples, NGPU_MIN(max_depth_samples, max_stencil_samples));
}

static uint32_t get_max_color_attachments(const VkPhysicalDeviceLimits *limits)
{
    return NGPU_MIN(limits->maxColorAttachments, NGPU_MAX_COLOR_ATTACHMENTS);
}

static uint32_t get_max_vertex_attributes(const VkPhysicalDeviceLimits *limits)
{
    return NGPU_MIN(limits->maxVertexInputAttributes, NGPU_MAX_VERTEX_BUFFERS);
}

static int vk_init(struct ngpu_ctx *s)
{
    const struct ngpu_ctx_params *ctx_params = &s->params;
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    if (ctx_params->offscreen) {
        if (ctx_params->width <= 0 || ctx_params->height <= 0) {
            LOG(ERROR, "could not create offscreen context with invalid dimensions (%ux%u)",
                ctx_params->width, ctx_params->height);
            return NGPU_ERROR_INVALID_ARG;
        }
    } else {
        if (ctx_params->capture_buffer) {
            LOG(ERROR, "capture_buffer is not supported by onscreen context");
            return NGPU_ERROR_INVALID_ARG;
        }
    }

#if DEBUG_GPU_CAPTURE
    const char *var = getenv("NGPU_GPU_CAPTURE");
    s->gpu_capture = var && !strcmp(var, "yes");
    if (s->gpu_capture) {
        s->gpu_capture_ctx = ngpu_capture_ctx_create(s);
        if (!s->gpu_capture_ctx) {
            LOG(ERROR, "could not create GPU capture context");
            return NGPU_ERROR_MEMORY;
        }
        int ret = ngpu_capture_init(s->gpu_capture_ctx);
        if (ret < 0) {
            LOG(ERROR, "could not initialize GPU capture");
            s->gpu_capture = 0;
            return ret;
        }
    }
#endif

    if (ctx_params->shared_ctx) {
        if (!NGPU_PRIV_VK(ctx_params->shared_ctx)->vkcontext) {
            LOG(ERROR, "shared_ctx is not initialized");
            return NGPU_ERROR_INVALID_USAGE;
        }
        s_priv->vkcontext = NGPU_PRIV_VK(ctx_params->shared_ctx)->vkcontext;
        s_priv->own_vkcontext = false;
    } else {
        s_priv->vkcontext = ngpu_vkcontext_create();
        if (!s_priv->vkcontext)
            return NGPU_ERROR_MEMORY;
        s_priv->own_vkcontext = true;
    }

    VkResult res = ngpu_vkcontext_init(s_priv->vkcontext, ctx_params, &s_priv->surface);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "unable to initialize Vulkan context: %s", ngpu_vk_res2str(res));
        if (s_priv->own_vkcontext)
            ngpu_vkcontext_freep(&s_priv->vkcontext);
        else
            s_priv->vkcontext = NULL;
        return ngpu_vk_res2ret(res);
    }

    res = ngpu_vkcontext_query_swapchain_support(s_priv->vkcontext, s_priv->surface, &s_priv->surface_caps,
                                                 &s_priv->surface_formats, &s_priv->nb_surface_formats,
                                                 &s_priv->present_modes, &s_priv->nb_present_modes);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "failed to query swapchain support: %s", ngpu_vk_res2str(res));
        return ngpu_vk_res2ret(res);
    }

#if DEBUG_GPU_CAPTURE
    if (s->gpu_capture)
        ngpu_capture_begin(s->gpu_capture_ctx);
#endif

    struct vkcontext *vk = s_priv->vkcontext;
    const int major_version = VK_API_VERSION_MAJOR(vk->api_version);
    const int minor_version = VK_API_VERSION_MINOR(vk->api_version);

    s->version = major_version * 100 + minor_version * 10;
    s->language_version = 450;

    s->features = NGPU_FEATURE_COMPUTE_BIT |
                  NGPU_FEATURE_BUFFER_MAP_PERSISTENT_BIT;

    if (vk->phy_device_props.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU)
        s->features |= NGPU_FEATURE_SOFTWARE_BIT;

    static const char * const dmabuf_required_extensions[] = {
        VK_KHR_EXTERNAL_MEMORY_FD_EXTENSION_NAME,
        VK_EXT_EXTERNAL_MEMORY_DMA_BUF_EXTENSION_NAME,
        VK_EXT_IMAGE_DRM_FORMAT_MODIFIER_EXTENSION_NAME,
    };
    if ((s->params.platform == NGPU_PLATFORM_XLIB || s->params.platform == NGPU_PLATFORM_WAYLAND) &&
        ngpu_vkcontext_has_extensions(vk, NGPU_ARRAY_SIZE(dmabuf_required_extensions), dmabuf_required_extensions, 1))
        s->features |= NGPU_FEATURE_IMPORT_DMA_BUF_BIT;

    static const char * const ahb_required_extensions[] = {
        VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME,
        VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
    };
    if (s->params.platform == NGPU_PLATFORM_ANDROID &&
        ngpu_vkcontext_has_extensions(vk, NGPU_ARRAY_SIZE(ahb_required_extensions), ahb_required_extensions, 1))
        s->features |= NGPU_FEATURE_IMPORT_AHARDWARE_BUFFER_BIT;

    if (s->params.platform == NGPU_PLATFORM_MACOS || s->params.platform == NGPU_PLATFORM_IOS) {
        s->features |= NGPU_FEATURE_IMPORT_METAL_TEXTURE_BIT;
    }

    const VkPhysicalDeviceLimits *limits = &vk->phy_device_props.limits;
    s->limits.max_vertex_attributes              = get_max_vertex_attributes(limits);
    s->limits.max_vertex_output_components       = limits->maxVertexOutputComponents;
    s->limits.max_fragment_input_components      = limits->maxFragmentInputComponents;
    s->limits.max_color_attachments              = get_max_color_attachments(limits);
    s->limits.max_texture_dimension_1d           = limits->maxImageDimension1D;
    s->limits.max_texture_dimension_2d           = limits->maxImageDimension2D;
    s->limits.max_texture_dimension_3d           = limits->maxImageDimension3D;
    s->limits.max_texture_dimension_cube         = limits->maxImageDimensionCube;
    s->limits.max_texture_array_layers           = limits->maxImageArrayLayers;
    s->limits.max_compute_work_group_count[0]    = limits->maxComputeWorkGroupCount[0];
    s->limits.max_compute_work_group_count[1]    = limits->maxComputeWorkGroupCount[1];
    s->limits.max_compute_work_group_count[2]    = limits->maxComputeWorkGroupCount[2];
    s->limits.max_compute_work_group_invocations = limits->maxComputeWorkGroupInvocations;
    s->limits.max_compute_work_group_size[0]     = limits->maxComputeWorkGroupSize[0];
    s->limits.max_compute_work_group_size[1]     = limits->maxComputeWorkGroupSize[1];
    s->limits.max_compute_work_group_size[2]     = limits->maxComputeWorkGroupSize[2];
    s->limits.max_compute_shared_memory_size     = limits->maxComputeSharedMemorySize;
    s->limits.max_draw_buffers                   = limits->maxColorAttachments;
    s->limits.max_framebuffer_width              = limits->maxFramebufferWidth;
    s->limits.max_framebuffer_height             = limits->maxFramebufferHeight;
    s->limits.max_samples                        = (uint32_t)get_max_supported_samples(limits);
    /* max_texture_image_units and max_image_units are specific to the OpenGL
     * backend and have no direct Vulkan equivalent so use sane default values */
    s->limits.max_texture_image_units            = 32;
    s->limits.max_image_units                    = 32;
    s->limits.max_uniform_block_size             = limits->maxUniformBufferRange;
    s->limits.max_storage_block_size             = limits->maxStorageBufferRange;
    s->limits.min_uniform_block_offset_alignment = limits->minUniformBufferOffsetAlignment;
    s->limits.min_storage_block_offset_alignment = limits->minStorageBufferOffsetAlignment;

#if !defined(TARGET_ANDROID)
    /*
     * The Android loader stamps the presented buffer with
     * VkPresentTimesInfoGOOGLE whether it lists the extension or not.
     */
    if (ctx_params->set_surface_pts &&
        !ngpu_vkcontext_has_extension(vk, VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME, 1)) {
        LOG(ERROR, "context does not support setting surface pts: %s is not supported",
            VK_GOOGLE_DISPLAY_TIMING_EXTENSION_NAME);
        return NGPU_ERROR_GRAPHICS_UNSUPPORTED;
    }
#endif

    s->nb_in_flight_frames = 2;

    int ret = ngpu_glslang_init();
    if (ret < 0)
        return ret;

    res = create_query_pool(s);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    res = create_timeline_semaphore(s);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    res = create_command_pool_and_buffers(s);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    res = create_dummy_texture(s);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    if (ctx_params->offscreen) {
        if (ctx_params->capture_buffer_type != NGPU_CAPTURE_BUFFER_TYPE_CPU) {
            LOG(ERROR, "unsupported capture buffer type");
            return NGPU_ERROR_UNSUPPORTED;
        }
    } else {
        res = create_swapchain(s);
        if (res != VK_SUCCESS)
            return ngpu_vk_res2ret(res);
    }

    res = create_render_resources(s);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    if (ctx_params->offscreen) {
        s_priv->default_rt_layout.samples               = ctx_params->samples;
        s_priv->default_rt_layout.nb_colors             = 1;
        s_priv->default_rt_layout.colors[0].format      = NGPU_FORMAT_R8G8B8A8_UNORM;
        s_priv->default_rt_layout.colors[0].resolve     = ctx_params->samples > 0 ? 1 : 0;
        s_priv->default_rt_layout.depth_stencil.format  = vk->preferred_depth_stencil_format;
        s_priv->default_rt_layout.depth_stencil.resolve = 0;
    } else {
        s_priv->default_rt_layout.samples               = ctx_params->samples;
        s_priv->default_rt_layout.nb_colors             = 1;
        s_priv->default_rt_layout.colors[0].format      = ngpu_format_vk_to_ngl(s_priv->surface_format.format);
        s_priv->default_rt_layout.colors[0].resolve     = ctx_params->samples > 0 ? 1 : 0;
        s_priv->default_rt_layout.depth_stencil.format  = vk->preferred_depth_stencil_format;
        s_priv->default_rt_layout.depth_stencil.resolve = 0;
    }

    return 0;
}

static int vk_resize(struct ngpu_ctx *s, uint32_t width, uint32_t height)
{
    struct ngpu_ctx_params *ctx_params = &s->params;
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    if (ctx_params->offscreen) {
        if (ctx_params->capture_buffer) {
            LOG(ERROR, "resize is not supported while a capture buffer is set");
            return NGPU_ERROR_UNSUPPORTED;
        }
        pthread_mutex_lock(&vk->queue_lock);
        VkResult res = vk->funcs.DeviceWaitIdle(vk->device);
        pthread_mutex_unlock(&vk->queue_lock);
        if (res != VK_SUCCESS)
            return ngpu_vk_res2ret(res);

        destroy_render_resources(s);

        ctx_params->width = width;
        ctx_params->height = height;
        res = create_render_resources(s);
        if (res != VK_SUCCESS)
            return ngpu_vk_res2ret(res);
        return 0;
    }

    s_priv->recreate_swapchain = 1;
    ctx_params->width = width;
    ctx_params->height = height;

    return 0;
}

static int vk_set_capture_buffer(struct ngpu_ctx *s, void *capture_buffer)
{
    struct ngpu_ctx_params *ctx_params = &s->params;

    if (!ctx_params->offscreen) {
        LOG(ERROR, "capture_buffer is not supported by onscreen context");
        return NGPU_ERROR_UNSUPPORTED;
    }

    ctx_params->capture_buffer = capture_buffer;
    return 0;
}

static void vk_add_pending_wait_value(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    if (!s_priv->pending_wait_value)
        return;

    const VkPipelineStageFlags stage_flags =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
        VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT |
        VK_PIPELINE_STAGE_TRANSFER_BIT;

    ngpu_cmd_buffer_vk_add_wait_timeline(s_priv->cur_cmd_buffer, s_priv->timeline_sem,
                                         stage_flags, s_priv->pending_wait_value);

    s_priv->pending_wait_value = 0;
}

static int vk_begin_update(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    struct ngpu_cmd_buffer_vk *cmd_buffers[] = {
        s_priv->update_cmd_buffers[s->current_frame_index],
        s_priv->cmd_buffers[s->current_frame_index],
    };
    for (size_t i = 0; i < NGPU_ARRAY_SIZE(cmd_buffers); i++) {
        VkResult res = ngpu_cmd_buffer_vk_wait(cmd_buffers[i]);
        if (res != VK_SUCCESS)
            return ngpu_vk_res2ret(res);
    }

    struct ngpu_cmd_buffer_vk *cmd_buffer = s_priv->update_cmd_buffers[s->current_frame_index];
    VkResult res = ngpu_cmd_buffer_vk_begin(cmd_buffer);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);
    s_priv->cur_cmd_buffer = cmd_buffer;

    vk_add_pending_wait_value(s);

    return 0;
}

static int vk_end_update(struct ngpu_ctx *s, struct ngpu_fence *wait_fence, struct ngpu_fence **signal_fencep)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    if (signal_fencep)
        *signal_fencep = ngpu_fence_create(s);

    struct ngpu_fence *signal_fence = signal_fencep ? *signal_fencep : NULL;

    VkResult res = ngpu_cmd_buffer_vk_submit(s_priv->cur_cmd_buffer, wait_fence, signal_fence);
    if (res != VK_SUCCESS) {
        s_priv->cur_cmd_buffer = NULL;
        if (signal_fencep)
            ngpu_fence_freep(signal_fencep);
        return ngpu_vk_res2ret(res);
    }

    s_priv->pending_wait_value = s_priv->cur_cmd_buffer->signal_value;

    s_priv->cur_cmd_buffer = NULL;

    if (signal_fencep && !signal_fence)
        return NGPU_ERROR_MEMORY;

    return 0;
}

static int vk_begin_draw(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    const struct ngpu_ctx_params *ctx_params = &s->params;

    struct ngpu_cmd_buffer_vk *cmd_buffer = s_priv->cmd_buffers[s->current_frame_index];
    VkResult res = ngpu_cmd_buffer_vk_wait(cmd_buffer);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    res = ngpu_cmd_buffer_vk_begin(cmd_buffer);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);
    s_priv->cur_cmd_buffer = cmd_buffer;

    vk_add_pending_wait_value(s);

    if (ctx_params->offscreen) {
        s_priv->default_rt = s_priv->rts.data[s->current_frame_index];
    } else {
        res = swapchain_acquire_image(s, &s_priv->cur_image_index);
        if (res != VK_SUCCESS) {
            s_priv->cur_cmd_buffer = NULL;
            return ngpu_vk_res2ret(res);
        }

        s_priv->default_rt = s_priv->rts.data[s_priv->cur_image_index];
        s_priv->default_rt->width = ctx_params->width;
        s_priv->default_rt->height = ctx_params->height;
    }

    if (ctx_params->timer_queries) {
        struct vkcontext *vk = s_priv->vkcontext;
        vk->funcs.CmdResetQueryPool(s_priv->cur_cmd_buffer->cmd_buf, s_priv->query_pool, 0, 2);
        vk->funcs.CmdWriteTimestamp(s_priv->cur_cmd_buffer->cmd_buf, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, s_priv->query_pool, 0);
    }

    return 0;
}

static int vk_query_draw_time(struct ngpu_ctx *s, int64_t *time)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    const struct ngpu_ctx_params *ctx_params = &s->params;

    if (!ctx_params->timer_queries)
        return NGPU_ERROR_INVALID_USAGE;

    ngpu_assert(s_priv->cur_cmd_buffer->cmd_buf);
    VkCommandBuffer cmd_buf = s_priv->cur_cmd_buffer->cmd_buf;
    vk->funcs.CmdWriteTimestamp(cmd_buf, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, s_priv->query_pool, 1);

    VkResult res = ngpu_cmd_buffer_vk_submit(s_priv->cur_cmd_buffer, NULL, NULL);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    res = ngpu_cmd_buffer_vk_wait(s_priv->cur_cmd_buffer);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    uint64_t results[2];
    vk->funcs.GetQueryPoolResults(vk->device,
                          s_priv->query_pool, 0, 2,
                          sizeof(results), results, sizeof(results[0]),
                          VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);

    *time = (int64_t)(results[1] - results[0]);

    res = ngpu_cmd_buffer_vk_begin(s_priv->cur_cmd_buffer);
    if (res != VK_SUCCESS)
        return ngpu_vk_res2ret(res);

    return 0;
}

static int vk_end_draw(struct ngpu_ctx *s, double t, struct ngpu_fence *wait_fence, struct ngpu_fence **signal_fencep)
{
    const struct ngpu_ctx_params *ctx_params = &s->params;
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    int ret = 0;
    if (signal_fencep) {
        *signal_fencep = ngpu_fence_create(s);
        if (!*signal_fencep) {
            ret = NGPU_ERROR_MEMORY;
            goto fail;
        }
    }

    struct ngpu_fence *signal_fence = signal_fencep ? *signal_fencep : NULL;

    if (ctx_params->offscreen) {
        VkResult res = ngpu_cmd_buffer_vk_submit(s_priv->cur_cmd_buffer, wait_fence, signal_fence);
        if (res != VK_SUCCESS) {
            ret = ngpu_vk_res2ret(res);
            goto fail;
        }

        if (ctx_params->capture_buffer) {
            res = ngpu_cmd_buffer_vk_wait(s_priv->cur_cmd_buffer);
            if (res != VK_SUCCESS) {
                ret = ngpu_vk_res2ret(res);
                goto fail;
            }

            struct ngpu_texture *color = s_priv->colors.data[s->current_frame_index];
            ret = ngpu_texture_read_pixels(color, ctx_params->capture_buffer);
            if (ret < 0)
                goto fail;
        }
    } else {
        ngpu_texture_vk_transition_layout(s_priv->colors.data[s_priv->cur_image_index], VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
        VkResult res = ngpu_cmd_buffer_vk_submit(s_priv->cur_cmd_buffer, wait_fence, signal_fence);
        if (res != VK_SUCCESS) {
            ret = ngpu_vk_res2ret(res);
            goto fail;
        }

        res = swapchain_present_buffer(s, t);
        if (res != VK_SUCCESS) {
            ret = ngpu_vk_res2ret(res);
            goto fail;
        }
    }

    s_priv->cur_cmd_buffer = NULL;

    return 0;

fail:
    s_priv->cur_cmd_buffer = NULL;
    if (signal_fencep)
        ngpu_fence_freep(signal_fencep);
    return ret;
}

static void vk_destroy(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    if (!vk) {
        pthread_mutex_destroy(&s_priv->export_sems_lock);
        return;
    }

    if (s_priv->timeline_sem) {
        const VkSemaphoreWaitInfo wait_info = {
            .sType          = VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO,
            .semaphoreCount = 1,
            .pSemaphores    = &s_priv->timeline_sem,
            .pValues        = &s_priv->timeline_value,
        };
        vk->funcs.WaitSemaphores(vk->device, &wait_info, UINT64_MAX);
    }

    /*
     * Drain any pending present/acquire operations on the swapchain semaphores
     * (binary, not tracked by the timeline semaphore) before destroying the
     * swapchain.
     */
    pthread_mutex_lock(&vk->queue_lock);
    vk->funcs.DeviceWaitIdle(vk->device);
    pthread_mutex_unlock(&vk->queue_lock);

#if DEBUG_GPU_CAPTURE
    if (s->gpu_capture)
        ngpu_capture_end(s->gpu_capture_ctx);
    ngpu_capture_freep(&s->gpu_capture_ctx);
#endif

    destroy_command_pool_and_buffers(s);
    destroy_timeline_semaphore(s);
    destroy_export_semaphores(s);
    pthread_mutex_destroy(&s_priv->export_sems_lock);
    destroy_dummy_texture(s);
    destroy_render_resources(s);
    destroy_swapchain(s);
    destroy_query_pool(s);

    ngpu_freep(&s_priv->present_modes);
    ngpu_freep(&s_priv->surface_formats);
    if (s_priv->surface)
        vk->funcs.DestroySurfaceKHR(vk->instance, s_priv->surface, NULL);

    if (s_priv->own_vkcontext)
        ngpu_vkcontext_freep(&s_priv->vkcontext);
    else
        s_priv->vkcontext = NULL;
}

static void vk_wait_idle(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    pthread_mutex_lock(&vk->queue_lock);
    vk->funcs.DeviceWaitIdle(vk->device);
    pthread_mutex_unlock(&vk->queue_lock);
}

static enum ngpu_cull_mode vk_get_cull_mode(struct ngpu_ctx *s, enum ngpu_cull_mode cull_mode)
{
    static const enum ngpu_cull_mode cull_mode_map[NGPU_CULL_MODE_NB] = {
        [NGPU_CULL_MODE_NONE]      = NGPU_CULL_MODE_NONE,
        [NGPU_CULL_MODE_FRONT_BIT] = NGPU_CULL_MODE_BACK_BIT,
        [NGPU_CULL_MODE_BACK_BIT]  = NGPU_CULL_MODE_FRONT_BIT,
    };
    return cull_mode_map[cull_mode];
}

static void vk_get_projection_matrix(struct ngpu_ctx *s, float *dst)
{
    static const NGPU_ALIGNED_MAT(matrix) = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f,-1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 0.5f, 0.0f,
        0.0f, 0.0f, 0.5f, 1.0f,
    };
    memcpy(dst, matrix, 4 * 4 * sizeof(float));
}

static void vk_get_projection_matrix_inverse(struct ngpu_ctx *s, float *dst)
{
    static const NGPU_ALIGNED_MAT(matrix) = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f,-1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 2.0f, 0.0f,
        0.0f, 0.0f,-1.0f, 1.0f,
    };
    memcpy(dst, matrix, 4 * 4 * sizeof(float));
}

static void vk_get_rendertarget_uvcoord_matrix(struct ngpu_ctx *s, float *dst)
{
    static const NGPU_ALIGNED_MAT(matrix) = {
        1.0f, 0.0f, 0.0f, 0.0f,
        0.0f, 1.0f, 0.0f, 0.0f,
        0.0f, 0.0f, 1.0f, 0.0f,
        0.0f, 0.0f, 0.0f, 1.0f,
    };
    memcpy(dst, matrix, 4 * 4 * sizeof(float));
}

static struct ngpu_rendertarget *vk_get_default_rendertarget(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    return s_priv->default_rt;
}

static const struct ngpu_rendertarget_layout *vk_get_default_rendertarget_layout(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    return &s_priv->default_rt_layout;
}

static void vk_get_default_rendertarget_size(struct ngpu_ctx *s, uint32_t *width, uint32_t *height)
{
    *width = s->params.width;
    *height = s->params.height;
}

static void ref_attachment(struct ngpu_cmd_buffer_vk *cmd_buffer, const struct ngpu_attachment *attachment)
{
    if (attachment->attachment)
        ngpu_cmd_buffer_vk_ref_texture(cmd_buffer, attachment->attachment);
    if (attachment->resolve_target)
        ngpu_cmd_buffer_vk_ref_texture(cmd_buffer, attachment->resolve_target);
}

static void vk_begin_render_pass(struct ngpu_ctx *s, struct ngpu_rendertarget *rt)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    const struct ngpu_rendertarget_params *params = &rt->params;
    const struct ngpu_rendertarget_vk *rt_vk = NGPU_PRIV_VK(rt);

    if (!s_priv->cur_cmd_buffer) {
        VkResult res = ngpu_cmd_buffer_vk_begin_transient(s, 0, &s_priv->cur_cmd_buffer);
        ngpu_assert(res == VK_SUCCESS);
        s_priv->cur_cmd_buffer_is_transient = 1;
    }

    for (size_t i = 0; i < params->nb_colors; i++) {
        struct ngpu_texture *attachment = params->colors[i].attachment;
        ngpu_texture_vk_transition_layout(attachment, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        struct ngpu_texture *resolve_target = params->colors[i].resolve_target;
        if (resolve_target)
            ngpu_texture_vk_transition_layout(resolve_target, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    }

    struct ngpu_texture *attachment = params->depth_stencil.attachment;
    if (attachment) {
        ngpu_texture_vk_transition_layout(attachment, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        struct ngpu_texture *resolve_target = params->depth_stencil.resolve_target;
        if (resolve_target) {
            ngpu_texture_vk_transition_layout(resolve_target, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
        }
    }

    NGPU_CMD_BUFFER_VK_REF(s_priv->cur_cmd_buffer, rt);
    for (size_t i = 0; i < params->nb_colors; i++)
        ref_attachment(s_priv->cur_cmd_buffer, &params->colors[i]);
    ref_attachment(s_priv->cur_cmd_buffer, &params->depth_stencil);

    VkCommandBuffer cmd_buf = s_priv->cur_cmd_buffer->cmd_buf;
    const VkRenderPassBeginInfo render_pass_begin_info = {
        .sType       = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass  = rt_vk->render_pass,
        .framebuffer = rt_vk->framebuffer,
        .renderArea  = {
            .extent.width  = rt->width,
            .extent.height = rt->height,
        },
        .clearValueCount = rt_vk->nb_clear_values,
        .pClearValues    = rt_vk->clear_values,
    };
    struct vkcontext *vk = s_priv->vkcontext;
    vk->funcs.CmdBeginRenderPass(cmd_buf, &render_pass_begin_info, VK_SUBPASS_CONTENTS_INLINE);

    const VkViewport viewport = {
        .x        = 0.f,
        .y        = 0.f,
        .width    = (float)rt->width,
        .height   = (float)rt->height,
        .minDepth = 0.f,
        .maxDepth = 1.f,
    };
    vk->funcs.CmdSetViewport(cmd_buf, 0, 1, &viewport);

    const VkRect2D scissor = {
        .offset.x      = 0,
        .offset.y      = 0,
        .extent.width  = rt->width,
        .extent.height = rt->height,
    };
    vk->funcs.CmdSetScissor(cmd_buf, 0, 1, &scissor);

    vk->funcs.CmdSetLineWidth(cmd_buf, 1.0f);
}

static void vk_end_render_pass(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    struct vkcontext *vk = s_priv->vkcontext;
    VkCommandBuffer cmd_buf = s_priv->cur_cmd_buffer->cmd_buf;
    vk->funcs.CmdEndRenderPass(cmd_buf);

    const struct ngpu_rendertarget *rt = s->rendertarget;
    const struct ngpu_rendertarget_params *params = &rt->params;

    for (size_t i = 0; i < params->nb_colors; i++) {
        struct ngpu_texture *texture = params->colors[i].attachment;
        ngpu_texture_vk_transition_to_default_layout(texture);
        struct ngpu_texture *resolve_target = params->colors[i].resolve_target;
        if (resolve_target) {
            ngpu_texture_vk_transition_to_default_layout(resolve_target);
        }
    }

    struct ngpu_texture *attachment = params->depth_stencil.attachment;
    if (attachment) {
        ngpu_texture_vk_transition_to_default_layout(attachment);
        struct ngpu_texture *resolve_target = params->depth_stencil.resolve_target;
        if (resolve_target) {
            ngpu_texture_vk_transition_to_default_layout(resolve_target);
        }
    }

    if (s_priv->cur_cmd_buffer_is_transient) {
        ngpu_cmd_buffer_vk_execute_transient(&s_priv->cur_cmd_buffer);
        s_priv->cur_cmd_buffer_is_transient = 0;
    }
}

static void vk_set_viewport(struct ngpu_ctx *s, const struct ngpu_viewport *viewport)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    VkCommandBuffer cmd_buf = s_priv->cur_cmd_buffer->cmd_buf;

    const VkViewport vp = {
        .x        = viewport->x,
        .y        = viewport->y,
        .width    = viewport->width,
        .height   = viewport->height,
        .minDepth = 0.f,
        .maxDepth = 1.f,
    };
    vk->funcs.CmdSetViewport(cmd_buf, 0, 1, &vp);
}

static void vk_set_scissor(struct ngpu_ctx *s, const struct ngpu_scissor *scissor)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    VkCommandBuffer cmd_buf = s_priv->cur_cmd_buffer->cmd_buf;

    struct ngpu_rendertarget *rt = s->rendertarget;

    const uint32_t top = NGPU_MIN(scissor->y + scissor->height, rt->height);
    const uint32_t bottom = NGPU_MIN(scissor->y, rt->height);
    const VkRect2D sc = {
        .offset.x      = (int32_t)scissor->x,
        .offset.y      = (int32_t)(rt->height - top),
        .extent.width  = scissor->width,
        .extent.height = top - bottom,
    };
    vk->funcs.CmdSetScissor(cmd_buf, 0, 1, &sc);
}

static enum ngpu_format vk_get_preferred_depth_format(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    return vk->preferred_depth_format;
}

static enum ngpu_format vk_get_preferred_depth_stencil_format(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;
    return vk->preferred_depth_stencil_format;
}

static uint32_t vk_get_format_features(struct ngpu_ctx *s, enum ngpu_format format)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    VkFormat vk_format = ngpu_format_ngl_to_vk(format);
    VkFormatProperties properties;
    vk->funcs.GetPhysicalDeviceFormatProperties(vk->phy_device, vk_format, &properties);

    return ngpu_format_feature_vk_to_ngl(properties.optimalTilingFeatures);
}

static void vk_generate_texture_mipmap(struct ngpu_ctx *s, struct ngpu_texture *texture)
{
    ngpu_texture_generate_mipmap(texture);
}

static void vk_set_bindgroup(struct ngpu_ctx *s, struct ngpu_bindgroup *bindgroup, const uint32_t *offsets, size_t nb_offsets)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    NGPU_CMD_BUFFER_VK_REF(s_priv->cur_cmd_buffer, bindgroup);
}

static void vk_set_pipeline(struct ngpu_ctx *s, struct ngpu_pipeline *pipeline)
{
}

static void vk_draw(struct ngpu_ctx *s, uint32_t nb_vertices, uint32_t nb_instances, uint32_t first_vertex)
{
    struct ngpu_pipeline *pipeline = s->pipeline;

    ngpu_pipeline_vk_draw(pipeline, nb_vertices, nb_instances, first_vertex);
}

static void vk_draw_indexed(struct ngpu_ctx *s, uint32_t nb_indices, uint32_t nb_instances, uint32_t first_index)
{
    struct ngpu_pipeline *pipeline = s->pipeline;

    ngpu_pipeline_vk_draw_indexed(pipeline, nb_indices, nb_instances, first_index);
}

static void vk_dispatch(struct ngpu_ctx *s, uint32_t nb_group_x, uint32_t nb_group_y, uint32_t nb_group_z)
{
    struct ngpu_pipeline *pipeline = s->pipeline;

    ngpu_pipeline_vk_dispatch(pipeline, nb_group_x, nb_group_y, nb_group_z);
}

static void vk_set_vertex_buffer(struct ngpu_ctx *s, uint32_t index, const struct ngpu_buffer *buffer)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    struct ngpu_cmd_buffer_vk *cmd_buffer = s_priv->cur_cmd_buffer;
    ngpu_assert(cmd_buffer);

    NGPU_CMD_BUFFER_VK_REF(cmd_buffer, buffer);

    VkCommandBuffer cmd_buf = cmd_buffer->cmd_buf;
    const struct ngpu_buffer_vk *buffer_vk = NGPU_PRIV_VK(buffer);
    const VkBuffer vertex_buffer = buffer_vk->buffer;
    const VkDeviceSize vertex_offset = 0;
    struct vkcontext *vk = s_priv->vkcontext;
    vk->funcs.CmdBindVertexBuffers(cmd_buf, index, 1, &vertex_buffer, &vertex_offset);
}

static const VkIndexType vk_indices_type_map[NGPU_FORMAT_NB] = {
    [NGPU_FORMAT_R16_UNORM] = VK_INDEX_TYPE_UINT16,
    [NGPU_FORMAT_R32_UINT]  = VK_INDEX_TYPE_UINT32,
};

static VkIndexType get_vk_indices_type(enum ngpu_format indices_format)
{
    return vk_indices_type_map[indices_format];
}

static void vk_set_index_buffer(struct ngpu_ctx *s, const struct ngpu_buffer *buffer, enum ngpu_format format)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);

    struct ngpu_cmd_buffer_vk *cmd_buffer = s_priv->cur_cmd_buffer;
    ngpu_assert(cmd_buffer);

    NGPU_CMD_BUFFER_VK_REF(cmd_buffer, buffer);

    VkCommandBuffer cmd_buf = cmd_buffer->cmd_buf;
    const struct ngpu_buffer_vk *index_buffer = NGPU_PRIV_VK(buffer);
    const VkIndexType indices_type = get_vk_indices_type(format);
    struct vkcontext *vk = s_priv->vkcontext;
    vk->funcs.CmdBindIndexBuffer(cmd_buf, index_buffer->buffer, 0, indices_type);
}

VkDevice ngpu_ctx_vk_get_device(struct ngpu_ctx *s)
{
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    return s_priv->vkcontext->device;
}

void *ngpu_ctx_vk_get_mtl_device(struct ngpu_ctx *s)
{
#if defined(TARGET_DARWIN) || defined(TARGET_IPHONE)
    struct ngpu_ctx_vk *s_priv = NGPU_PRIV_VK(s);
    struct vkcontext *vk = s_priv->vkcontext;

    VkExportMetalDeviceInfoEXT mtl_device_info = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_METAL_DEVICE_INFO_EXT,
    };

    VkExportMetalObjectsInfoEXT mtl_objects_info = {
        .sType = VK_STRUCTURE_TYPE_EXPORT_METAL_OBJECTS_INFO_EXT,
        .pNext = &mtl_device_info,
    };

    vk->funcs.ExportMetalObjectsEXT(vk->device, &mtl_objects_info);

    return mtl_device_info.mtlDevice;
#else
    return NULL;
#endif
}

const struct ngpu_ctx_class ngpu_ctx_vk = {
    .id                                 = NGPU_BACKEND_VULKAN,
    .create                             = vk_create,
    .init                               = vk_init,
    .resize                             = vk_resize,
    .set_capture_buffer                 = vk_set_capture_buffer,
    .begin_update                       = vk_begin_update,
    .end_update                         = vk_end_update,
    .begin_draw                         = vk_begin_draw,
    .query_draw_time                    = vk_query_draw_time,
    .end_draw                           = vk_end_draw,
    .wait_idle                          = vk_wait_idle,
    .destroy                            = vk_destroy,

    .get_cull_mode                      = vk_get_cull_mode,
    .get_projection_matrix              = vk_get_projection_matrix,
    .get_projection_matrix_inverse      = vk_get_projection_matrix_inverse,
    .get_rendertarget_uvcoord_matrix    = vk_get_rendertarget_uvcoord_matrix,

    .get_default_rendertarget           = vk_get_default_rendertarget,
    .get_default_rendertarget_layout    = vk_get_default_rendertarget_layout,
    .get_default_rendertarget_size      = vk_get_default_rendertarget_size,

    .begin_render_pass                  = vk_begin_render_pass,
    .end_render_pass                    = vk_end_render_pass,

    .set_viewport                       = vk_set_viewport,
    .set_scissor                        = vk_set_scissor,

    .get_preferred_depth_format         = vk_get_preferred_depth_format,
    .get_preferred_depth_stencil_format = vk_get_preferred_depth_stencil_format,
    .get_format_features                = vk_get_format_features,

    .generate_texture_mipmap            = vk_generate_texture_mipmap,

    .set_bindgroup                      = vk_set_bindgroup,

    .set_pipeline                       = vk_set_pipeline,
    .draw                               = vk_draw,
    .draw_indexed                       = vk_draw_indexed,
    .dispatch                           = vk_dispatch,

    .set_vertex_buffer                  = vk_set_vertex_buffer,
    .set_index_buffer                   = vk_set_index_buffer,

    .fence_create                       = ngpu_fence_vk_create,
    .fence_reset                        = ngpu_fence_vk_reset,
    .fence_wait                         = ngpu_fence_vk_wait,
    .fence_is_signaled                  = ngpu_fence_vk_is_signaled,
    .fence_export_sync_file             = ngpu_fence_vk_export_sync_file,
    .fence_freep                        = ngpu_fence_vk_freep,

    .buffer_create                      = ngpu_buffer_vk_create,
    .buffer_init                        = ngpu_buffer_vk_init,
    .buffer_wait                        = ngpu_buffer_vk_wait,
    .buffer_upload                      = ngpu_buffer_vk_upload,
    .buffer_map                         = ngpu_buffer_vk_map,
    .buffer_unmap                       = ngpu_buffer_vk_unmap,
    .buffer_freep                       = ngpu_buffer_vk_freep,

    .bindgroup_layout_create            = ngpu_bindgroup_layout_vk_create,
    .bindgroup_layout_init              = ngpu_bindgroup_layout_vk_init,
    .bindgroup_layout_freep             = ngpu_bindgroup_layout_vk_freep,

    .bindgroup_create                   = ngpu_bindgroup_vk_create,
    .bindgroup_init                     = ngpu_bindgroup_vk_init,
    .bindgroup_reset                    = ngpu_bindgroup_vk_reset,
    .bindgroup_freep                    = ngpu_bindgroup_vk_freep,

    .pipeline_create                    = ngpu_pipeline_vk_create,
    .pipeline_init                      = ngpu_pipeline_vk_init,
    .pipeline_freep                     = ngpu_pipeline_vk_freep,

    .program_create                     = ngpu_program_vk_create,
    .program_init                       = ngpu_program_vk_init,
    .program_freep                      = ngpu_program_vk_freep,

    .rendertarget_create                = ngpu_rendertarget_vk_create,
    .rendertarget_init                  = ngpu_rendertarget_vk_init,
    .rendertarget_freep                 = ngpu_rendertarget_vk_freep,

    .texture_create                     = ngpu_texture_vk_create,
    .texture_init                       = ngpu_texture_vk_init,
    .texture_import                     = ngpu_texture_vk_import,
    .texture_upload                     = ngpu_texture_vk_upload,
    .texture_upload_with_params         = ngpu_texture_vk_upload_with_params,
    .texture_read_pixels                = ngpu_texture_vk_read_pixels,
    .texture_generate_mipmap            = ngpu_texture_vk_generate_mipmap,
    .texture_freep                      = ngpu_texture_vk_freep,
};
