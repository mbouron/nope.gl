/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <nopemedia/nopemedia.h>

#include <va/va.h>
#include <va/va_drmcommon.h>

#include <nopegpu/nopegpu.h>

#include "hwmap.h"
#include "image.h"
#include "internal.h"
#include "libnopeutil/utils.h"
#include "log.h"
#include "nopegl/nopegl.h"
#include "vaapi_ctx.h"

struct hwmap_vaapi {
    struct ngli_image_color_cache color_cache;
    struct nmd_frame *frame;
    struct ngpu_texture *planes[2];

    VADRMPRIMESurfaceDescriptor surface_descriptor;
    bool surface_acquired;
};

static bool support_direct_rendering(struct hwmap *hwmap)
{
    const struct hwmap_params *params = &hwmap->params;

    bool direct_rendering = NGLI_HAS_ALL_FLAGS(params->image_layouts, NGLI_IMAGE_LAYOUT_NV12_BIT);

    if (direct_rendering && params->texture_mipmap_filter) {
        LOG(WARNING,
            "vaapi direct rendering does not support mipmapping: "
            "disabling direct rendering");
        direct_rendering = false;
    }

    return direct_rendering;
}

static int vaapi_init(struct hwmap *hwmap, struct nmd_frame *frame)
{
    hwmap->require_hwconv = !support_direct_rendering(hwmap);

    return 0;
}

static void vaapi_release_frame_resources(struct hwmap *hwmap)
{
    struct hwmap_vaapi *vaapi = hwmap->hwmap_priv_data;

    if (vaapi->surface_acquired) {
        for (size_t i = 0; i < NGLI_ARRAY_SIZE(vaapi->planes); i++) {
            ngpu_texture_freep(&vaapi->planes[i]);
        }
        for (uint32_t i = 0; i < vaapi->surface_descriptor.num_objects; i++) {
            close(vaapi->surface_descriptor.objects[i].fd);
        }
        vaapi->surface_acquired = false;
    }

    nmd_frame_releasep(&vaapi->frame);
}

static void vaapi_uninit(struct hwmap *hwmap)
{
    vaapi_release_frame_resources(hwmap);
}

static int vaapi_map_frame(struct hwmap *hwmap, struct nmd_frame *frame, struct ngli_image **imagep)
{
    struct ngl_ctx *ctx = hwmap->ctx;
    struct vaapi_ctx *vaapi_ctx = &ctx->vaapi_ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hwmap_vaapi *vaapi = hwmap->hwmap_priv_data;

    vaapi_release_frame_resources(hwmap);
    vaapi->frame = frame;

    VASurfaceID surface_id = (VASurfaceID)(intptr_t)frame->datap[0];
    VAStatus status = vaExportSurfaceHandle(vaapi_ctx->va_display,
                                            surface_id,
                                            VA_SURFACE_ATTRIB_MEM_TYPE_DRM_PRIME_2,
                                            VA_EXPORT_SURFACE_READ_ONLY |
                                            VA_EXPORT_SURFACE_SEPARATE_LAYERS,
                                            &vaapi->surface_descriptor);
    if (status != VA_STATUS_SUCCESS) {
        LOG(ERROR, "failed to export vaapi surface handle: %s", vaErrorStr(status));
        return NGL_ERROR_EXTERNAL;
    }
    vaapi->surface_acquired = true;

    status = vaSyncSurface(vaapi_ctx->va_display, surface_id);
    if (status != VA_STATUS_SUCCESS)
        LOG(WARNING, "failed to sync surface: %s", vaErrorStr(status));

    if (vaapi->surface_descriptor.fourcc != VA_FOURCC_NV12 &&
        vaapi->surface_descriptor.fourcc != VA_FOURCC_P010 &&
        vaapi->surface_descriptor.fourcc != VA_FOURCC_P016) {
        LOG(ERROR, "unsupported vaapi surface format: 0x%x", vaapi->surface_descriptor.fourcc);
        return NGL_ERROR_GRAPHICS_UNSUPPORTED;
    }

    size_t num_layers = vaapi->surface_descriptor.num_layers;
    if (num_layers > NGLI_ARRAY_SIZE(vaapi->planes)) {
        LOG(WARNING, "vaapi layer count (%zu) exceeds plane count (%zu)", num_layers, NGLI_ARRAY_SIZE(vaapi->planes));
        num_layers = NGLI_ARRAY_SIZE(vaapi->planes);
    }

    for (size_t i = 0; i < num_layers; i++) {
        const enum ngpu_format format = i == 0 ? NGPU_FORMAT_R8_UNORM : NGPU_FORMAT_R8G8_UNORM;
        const int32_t width = i == 0 ? frame->width : (frame->width + 1) >> 1;
        const int32_t height = i == 0 ? frame->height : (frame->height + 1) >> 1;
        const uint32_t object_index = vaapi->surface_descriptor.layers[i].object_index[0];
        const uint64_t drm_format_modifier = vaapi->surface_descriptor.objects[object_index].drm_format_modifier;

        const struct ngpu_texture_params texture_params = {
            .type   = NGPU_TEXTURE_TYPE_2D,
            .format = format,
            .width  = (uint32_t)width,
            .height = (uint32_t)height,
            .min_filter = hwmap->params.texture_min_filter,
            .mag_filter = hwmap->params.texture_mag_filter,
            .usage  = NGPU_TEXTURE_USAGE_SAMPLED_BIT,
            .import_params = {
                .type = NGPU_IMPORT_TYPE_DMA_BUF,
                .dma_buf = {
                    .fd = vaapi->surface_descriptor.objects[object_index].fd,
                    .offset         = vaapi->surface_descriptor.layers[i].offset[0],
                    .pitch          = vaapi->surface_descriptor.layers[i].pitch[0],
                    .drm_format     = vaapi->surface_descriptor.layers[i].drm_format,
                    .drm_format_mod = drm_format_modifier,
                },
            },
        };

        vaapi->planes[i] = ngpu_texture_create(gpu_ctx);
        if (!vaapi->planes[i])
            return NGL_ERROR_MEMORY;

        int ret = ngpu_texture_init(vaapi->planes[i], &texture_params);
        if (ret < 0)
            return ret;
    }

    int depth;
    float color_scale;
    ngli_vaapi_get_depth(vaapi->surface_descriptor.fourcc, &depth, &color_scale);
    const struct color_info color_info = ngli_color_info_from_nmd_frame(frame);
    ngli_image_color_cache_update(&vaapi->color_cache, NGLI_IMAGE_LAYOUT_NV12, &color_info, depth, color_scale);

    const struct ngli_image_params image_params = {
        .width                = (uint32_t)frame->width,
        .height               = (uint32_t)frame->height,
        .layout               = NGLI_IMAGE_LAYOUT_NV12,
        .planes               = {vaapi->planes[0], vaapi->planes[1]},
        .color_scale          = color_scale,
        .color_info           = color_info,
        .color_matrix         = vaapi->color_cache.color_matrix,
        .mapping_color_matrix = vaapi->color_cache.mapping_color_matrix,
        .coordinates_matrix   = {.m = NGLI_MAT4_IDENTITY},
        .ts                   = (float)frame->ts,
    };
    *imagep = ngli_image_create(&image_params);
    if (!*imagep)
        return NGL_ERROR_MEMORY;

    return 0;
}

const struct hwmap_class ngli_hwmap_vaapi_gl_class = {
    .name      = "vaapi (dma buf → egl image)",
    .hwformat  = NMD_PIXFMT_VAAPI,
    .layouts   = (const enum ngli_image_layout[]){
        NGLI_IMAGE_LAYOUT_NV12,
        NGLI_IMAGE_LAYOUT_NONE
    },
    .flags     = HWMAP_FLAG_FRAME_OWNER,
    .priv_size = sizeof(struct hwmap_vaapi),
    .init      = vaapi_init,
    .map_frame = vaapi_map_frame,
    .uninit    = vaapi_uninit,
};
