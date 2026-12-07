/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2020-2022 GoPro Inc.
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
#include <stdio.h>
#include <string.h>
#include <nopemedia/nopemedia.h>

#include <CoreVideo/CoreVideo.h>
#if defined(TARGET_DARWIN)
#include <IOSurface/IOSurface.h>
#elif defined(TARGET_IPHONE)
#include <IOSurface/IOSurfaceObjC.h>
#endif
#include <Metal/Metal.h>

#include <nopegpu/nopegpu.h>

#include "hwmap.h"
#include "image.h"
#include "internal.h"
#include "log.h"
#include "math_utils.h"
#include "nopegl/nopegl.h"
#include "nopegpu/nopegpu_vulkan.h"

struct format_desc {
    enum ngli_image_layout layout;
    size_t nb_planes;
    struct {
        enum ngpu_format format;
    } planes[2];
    int depth;
    float color_scale;
};

static MTLPixelFormat vt_get_mtl_format(enum ngpu_format format)
{
    switch (format) {
    case NGPU_FORMAT_B8G8R8A8_UNORM:  return MTLPixelFormatBGRA8Unorm;
    case NGPU_FORMAT_R8_UNORM:        return MTLPixelFormatR8Unorm;
    case NGPU_FORMAT_R16_UNORM:       return MTLPixelFormatR16Unorm;
    case NGPU_FORMAT_R8G8_UNORM:      return MTLPixelFormatRG8Unorm;
    case NGPU_FORMAT_R16G16_UNORM:    return MTLPixelFormatRG16Unorm;
    default: ngli_assert(0);
    }
}

static int vt_get_format_desc(OSType format, struct format_desc *desc)
{
    switch (format) {
    case kCVPixelFormatType_32BGRA:
        desc->layout = NGLI_IMAGE_LAYOUT_DEFAULT;
        desc->nb_planes = 1;
        desc->planes[0].format = NGPU_FORMAT_B8G8R8A8_UNORM;
        desc->depth = 8;
        desc->color_scale = 1.f;
        break;
    case kCVPixelFormatType_420YpCbCr8BiPlanarFullRange:
    case kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange:
        desc->layout = NGLI_IMAGE_LAYOUT_NV12;
        desc->nb_planes = 2;
        desc->planes[0].format = NGPU_FORMAT_R8_UNORM;
        desc->planes[1].format = NGPU_FORMAT_R8G8_UNORM;
        desc->depth = 8;
        desc->color_scale = 1.f;
        break;
    case kCVPixelFormatType_420YpCbCr10BiPlanarFullRange:
    case kCVPixelFormatType_420YpCbCr10BiPlanarVideoRange:
        /* The 10 bits are the most significant ones */
        desc->layout = NGLI_IMAGE_LAYOUT_NV12;
        desc->nb_planes = 2;
        desc->planes[0].format = NGPU_FORMAT_R16_UNORM;
        desc->planes[1].format = NGPU_FORMAT_R16G16_UNORM;
        desc->depth = 10;
        desc->color_scale = 65535.f / (float)(1023 << 6);
        break;
    default:
        LOG(ERROR, "unsupported pixel format %d", format);
        return NGL_ERROR_UNSUPPORTED;
    }

    return 0;
}

struct hwmap_vt_darwin {
    struct ngli_image_color_cache color_cache;
    struct nmd_frame *frame;
    struct ngpu_texture *planes[2];
    OSType format;
    struct format_desc format_desc;
    id<MTLDevice> device;
    CVMetalTextureCacheRef texture_cache;
};

static int vt_darwin_map_frame(struct hwmap *hwmap, struct nmd_frame *frame, struct ngli_image **imagep)
{
    struct ngl_ctx *ctx = hwmap->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hwmap_vt_darwin *vt = hwmap->hwmap_priv_data;

    nmd_frame_releasep(&vt->frame);
    vt->frame = frame;

    CVPixelBufferRef cvpixbuf = (CVPixelBufferRef)frame->datap[0];
    IOSurfaceRef surface = CVPixelBufferGetIOSurface(cvpixbuf);
    if (!surface) {
        LOG(ERROR, "could not get IOSurface from buffer");
        return NGL_ERROR_GRAPHICS_GENERIC;
    }

    for (size_t i = 0; i < NGLI_ARRAY_SIZE(vt->planes); i++) {
        ngpu_texture_freep(&vt->planes[i]);
    }

    for (size_t i = 0; i < vt->format_desc.nb_planes; i++) {
        const size_t width = CVPixelBufferGetWidthOfPlane(cvpixbuf, i);
        const size_t height = CVPixelBufferGetHeightOfPlane(cvpixbuf, i);
        const enum ngpu_format format = vt->format_desc.planes[i].format;
        const MTLPixelFormat mtl_format = vt_get_mtl_format(format);

        CVMetalTextureRef texture_ref = NULL;
        CVReturn status = CVMetalTextureCacheCreateTextureFromImage(NULL, vt->texture_cache, cvpixbuf, NULL, mtl_format, width, height, i, &texture_ref);
        if (status != kCVReturnSuccess) {
            LOG(ERROR, "could not create texture from image on plane %zu: %d", i, status);
            return NGL_ERROR_GRAPHICS_GENERIC;
        }

        struct ngpu_texture_params texture_params = {
            .type       = NGPU_TEXTURE_TYPE_2D,
            .format     = format,
            .width      = (uint32_t)width,
            .height     = (uint32_t)height,
            .min_filter = hwmap->params.texture_min_filter,
            .mag_filter = hwmap->params.texture_mag_filter,
            .usage      = NGPU_TEXTURE_USAGE_SAMPLED_BIT,
            .import_params = {
                .type = NGPU_IMPORT_TYPE_METAL_TEXTURE,
                .metal_texture = {
                    .metal_texture = CVMetalTextureGetTexture(texture_ref),
                },
            },
        };

        vt->planes[i] = ngpu_texture_create(gpu_ctx);
        if (!vt->planes[i])
            return NGL_ERROR_MEMORY;

        int ret = ngpu_texture_init(vt->planes[i], &texture_params);
        if (ret < 0) {
            CFRelease(texture_ref);
            return ret;
        }

        CFRelease(texture_ref);
    }

    const struct color_info color_info = ngli_color_info_from_nmd_frame(frame);
    ngli_image_color_cache_update(&vt->color_cache, vt->format_desc.layout, &color_info,
                                  vt->format_desc.depth, vt->format_desc.color_scale);

    const struct ngli_image_params image_params = {
        .ts                   = (float)frame->ts,
        .planes               = {vt->planes[0], vt->planes[1]},
        .coordinates_matrix   = {.m = NGLI_MAT4_IDENTITY},
        .width                = (uint32_t)frame->width,
        .height               = (uint32_t)frame->height,
        .layout               = vt->format_desc.layout,
        .color_scale          = vt->format_desc.color_scale,
        .color_info           = color_info,
        .color_matrix         = vt->color_cache.color_matrix,
        .mapping_color_matrix = vt->color_cache.mapping_color_matrix,
    };
    *imagep = ngli_image_create(&image_params);
    if (!*imagep)
        return NGL_ERROR_MEMORY;

    return 0;
}

static bool support_direct_rendering(struct hwmap *hwmap)
{
    const struct hwmap_params *params = &hwmap->params;

    bool direct_rendering = NGLI_HAS_ALL_FLAGS(params->image_layouts, NGLI_IMAGE_LAYOUT_NV12_BIT);

    if (direct_rendering && params->texture_mipmap_filter) {
        LOG(WARNING, "IOSurface buffers do not support mipmapping: "
            "disabling direct rendering");
        direct_rendering = false;
    }

    return direct_rendering;
}

static int vt_darwin_init(struct hwmap *hwmap, struct nmd_frame * frame)
{
    struct ngl_ctx *ctx = hwmap->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hwmap_vt_darwin *vt = hwmap->hwmap_priv_data;

    CVPixelBufferRef cvpixbuf = (CVPixelBufferRef)frame->datap[0];
    vt->format = CVPixelBufferGetPixelFormatType(cvpixbuf);

    int ret = vt_get_format_desc(vt->format, &vt->format_desc);
    if (ret < 0)
        return ret;

    vt->device = ngpu_ctx_vk_get_mtl_device(gpu_ctx);

    CVReturn status = CVMetalTextureCacheCreate(NULL, NULL, vt->device, NULL, &vt->texture_cache);
    if (status != kCVReturnSuccess) {
        LOG(ERROR, "could not create Metal texture cache: %d", status);
        return NGL_ERROR_GRAPHICS_GENERIC;
    }

    hwmap->require_hwconv = !support_direct_rendering(hwmap);

    return 0;
}

static void vt_darwin_uninit(struct hwmap *hwmap)
{
    struct hwmap_vt_darwin *vt = hwmap->hwmap_priv_data;

    for (size_t i = 0; i < 2; i++)
        ngpu_texture_freep(&vt->planes[i]);

    if (vt->texture_cache) {
        CVMetalTextureCacheFlush(vt->texture_cache, 0);
        CFRelease(vt->texture_cache);
    }

    nmd_frame_releasep(&vt->frame);
}

const struct hwmap_class ngli_hwmap_vt_darwin_vk_class = {
    .name      = "videotoolbox (iosurface → nv12)",
    .hwformat  = NMD_PIXFMT_VT,
    .layouts   = (const enum ngli_image_layout[]){
        NGLI_IMAGE_LAYOUT_DEFAULT,
        NGLI_IMAGE_LAYOUT_NV12,
        NGLI_IMAGE_LAYOUT_NONE
    },
    .flags     = HWMAP_FLAG_FRAME_OWNER,
    .priv_size = sizeof(struct hwmap_vt_darwin),
    .init      = vt_darwin_init,
    .map_frame = vt_darwin_map_frame,
    .uninit    = vt_darwin_uninit,
};
