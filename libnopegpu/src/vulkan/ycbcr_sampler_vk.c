/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#include "config.h"

#include <stddef.h>

#if defined(TARGET_ANDROID)
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_android.h>
#endif

#include "utils/log.h"
#include "vulkan/ctx_vk.h"
#include "vulkan/priv_vk.h"
#include "vulkan/vkutils.h"
#include "vulkan/texture_vk.h"
#include "vulkan/ycbcr_sampler_vk.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

int ngpu_ycbcr_sampler_vk_params_from_ahb(struct ngpu_ctx *gpu_ctx, struct AHardwareBuffer *ahb, enum ngpu_filter filter, struct ngpu_ycbcr_sampler_vk_params *params)
{
#if defined(TARGET_ANDROID)
    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    VkAndroidHardwareBufferFormatPropertiesANDROID ahb_format_props = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_FORMAT_PROPERTIES_ANDROID,
    };

    VkAndroidHardwareBufferPropertiesANDROID ahb_props = {
        .sType = VK_STRUCTURE_TYPE_ANDROID_HARDWARE_BUFFER_PROPERTIES_ANDROID,
        .pNext = &ahb_format_props,
    };

    VkResult res =
        vk->funcs.GetAndroidHardwareBufferPropertiesANDROID(vk->device, ahb, &ahb_props);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "could not get android hardware buffer properties: %s", ngpu_vk_res2str(res));
        return NGPU_ERROR_GRAPHICS_GENERIC;
    }

    uint64_t external_format = 0;
    if (ahb_format_props.format == VK_FORMAT_UNDEFINED)
        external_format = ahb_format_props.externalFormat;

    const VkFormatFeatureFlags format_features = VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                                 VK_FORMAT_FEATURE_SAMPLED_IMAGE_YCBCR_CONVERSION_LINEAR_FILTER_BIT;
    VkFilter vk_filter = ngpu_vk_get_filter(filter);
    if (!NPRIV_HAS_ALL_FLAGS(ahb_format_props.formatFeatures, format_features))
        vk_filter = VK_FILTER_NEAREST;

    const struct ngpu_ycbcr_sampler_vk_params sampler_params = {
        /* Conversion params */
        .android_external_format = external_format,
        .format                  = VK_FORMAT_UNDEFINED,
        .ycbcr_model             = ahb_format_props.suggestedYcbcrModel,
        .ycbcr_range             = ahb_format_props.suggestedYcbcrRange,
        .components              = ahb_format_props.samplerYcbcrConversionComponents,
        .x_chroma_offset         = ahb_format_props.suggestedXChromaOffset,
        .y_chroma_offset         = ahb_format_props.suggestedYChromaOffset,
        /* Sampler params */
        .filter                  = vk_filter,
    };

    *params = sampler_params;

    return 0;
#else
    return NGPU_ERROR_UNSUPPORTED;
#endif
}

static void ycbcr_sampler_freep(void **texturep)
{
    struct ngpu_ycbcr_sampler_vk **sp = (struct ngpu_ycbcr_sampler_vk **)texturep;
    if (!*sp)
        return;

    struct ngpu_ycbcr_sampler_vk *s = *sp;
    struct ngpu_ctx *gpu_ctx = s->gpu_ctx;
    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;
    vk->funcs.DestroySampler(vk->device, s->sampler, NULL);
    vk->funcs.DestroySamplerYcbcrConversion(vk->device, s->conv, NULL);

    npriv_freep(sp);
}

struct ngpu_ycbcr_sampler_vk *ngpu_ycbcr_sampler_vk_create(struct ngpu_ctx *gpu_ctx)
{
    struct ngpu_ycbcr_sampler_vk *s = npriv_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->rc = NPRIV_RC_CREATE(ycbcr_sampler_freep);
    s->gpu_ctx = gpu_ctx;
    return s;
}

VkResult ngpu_ycbcr_sampler_vk_init(struct ngpu_ycbcr_sampler_vk *s, const struct ngpu_ycbcr_sampler_vk_params *params)
{
    struct ngpu_ctx *gpu_ctx = s->gpu_ctx;
    struct ngpu_ctx_vk *gpu_ctx_vk = NGPU_PRIV_VK(gpu_ctx);
    struct vkcontext *vk = gpu_ctx_vk->vkcontext;

    s->params = *params;

    const VkExternalFormatANDROID external_format = {
        .sType = VK_STRUCTURE_TYPE_EXTERNAL_FORMAT_ANDROID,
        .externalFormat = params->android_external_format,
    };

    const VkSamplerYcbcrConversionCreateInfo sampler_ycbcr_info = {
        .sType         = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_CREATE_INFO,
        .pNext         = &external_format,
        .format        = params->format,
        .ycbcrModel    = params->ycbcr_model,
        .ycbcrRange    = params->ycbcr_range,
        .components    = params->components,
        .xChromaOffset = params->x_chroma_offset,
        .yChromaOffset = params->y_chroma_offset,
        .chromaFilter  = params->filter,
        .forceExplicitReconstruction = VK_FALSE,
    };

    VkResult res = vk->funcs.CreateSamplerYcbcrConversion(vk->device, &sampler_ycbcr_info, 0, &s->conv);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "could not create sampler YCbCr conversion: %s", ngpu_vk_res2str(res));
        return res;
    }

    const VkSamplerYcbcrConversionInfo sampler_ycbcr_conv_info = {
        .sType = VK_STRUCTURE_TYPE_SAMPLER_YCBCR_CONVERSION_INFO,
        .conversion = s->conv,
    };

    const VkSamplerCreateInfo sampler_info = {
        .sType                   = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .pNext                   = &sampler_ycbcr_conv_info,
        .magFilter               = params->filter,
        .minFilter               = params->filter,
        .mipmapMode              = VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU            = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeV            = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .addressModeW            = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .mipLodBias              = 0.0f,
        .anisotropyEnable        = VK_FALSE,
        .maxAnisotropy           = 1.0f,
        .compareEnable           = VK_FALSE,
        .compareOp               = VK_COMPARE_OP_NEVER,
        .minLod                  = 0.0f,
        .maxLod                  = 0.0f,
        .borderColor             = VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK,
        .unnormalizedCoordinates = VK_FALSE,
    };

    res = vk->funcs.CreateSampler(vk->device, &sampler_info, 0, &s->sampler);
    if (res != VK_SUCCESS) {
        LOG(ERROR, "could not create sampler: %s", ngpu_vk_res2str(res));
        return res;
    }

    return VK_SUCCESS;
}

static int ycbcr_sampler_vk_params_eq(const struct ngpu_ycbcr_sampler_vk_params *p0,
                                      const struct ngpu_ycbcr_sampler_vk_params *p1)
{
    return p0->android_external_format == p1->android_external_format &&
           p0->format                  == p1->format &&
           p0->ycbcr_model             == p1->ycbcr_model &&
           p0->ycbcr_range             == p1->ycbcr_range &&
           p0->components.r            == p1->components.r &&
           p0->components.g            == p1->components.g &&
           p0->components.b            == p1->components.b &&
           p0->components.a            == p1->components.a &&
           p0->x_chroma_offset         == p1->x_chroma_offset &&
           p0->y_chroma_offset         == p1->y_chroma_offset &&
           p0->filter                  == p1->filter;
}

int ngpu_ycbcr_sampler_vk_is_compat(const struct ngpu_ycbcr_sampler_vk *s,
                                    const struct ngpu_ycbcr_sampler_vk_params *params)
{
    return ycbcr_sampler_vk_params_eq(&s->params, params);
}

struct ngpu_ycbcr_sampler_vk *ngpu_ycbcr_sampler_vk_ref(struct ngpu_ycbcr_sampler_vk *s)
{
    return NPRIV_RC_REF(s);
}

void ngpu_ycbcr_sampler_vk_unrefp(struct ngpu_ycbcr_sampler_vk **sp)
{
    NPRIV_RC_UNREFP(sp);
}
