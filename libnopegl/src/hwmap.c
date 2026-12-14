/*
 * Copyright 2025-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2017-2022 GoPro Inc.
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

#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <nopemedia/nopemedia.h>

#include <nopegpu/nopegpu.h>

#include "colorconv.h"
#include "config.h"
#include "hwmap.h"
#include "icc.h"
#include "internal.h"
#include "libnopeutil/memory.h"
#include "log.h"
#include "nopegl/nopegl.h"

extern const struct hwmap_class ngli_hwmap_common_class;
extern const struct hwmap_class *ngli_hwmap_gl_classes[];
extern const struct hwmap_class *ngli_hwmap_vk_classes[];

static const struct hwmap_class *get_hwmap_class(const struct hwmap *hwmap, const struct nmd_frame *frame)
{
    const struct hwmap_class **hwmap_classes = hwmap->hwmap_classes;

    if (hwmap_classes) {
        for (size_t i = 0; hwmap_classes[i]; i++) {
            const struct hwmap_class *hwmap_class = hwmap_classes[i];
            if (hwmap_class->hwformat == frame->pix_fmt)
                return hwmap_class;
        }
    }

    return &ngli_hwmap_common_class;
}

static bool has_square_pixels(const int *sample_aspect_ratio)
{
    const int num = sample_aspect_ratio[0];
    const int den = sample_aspect_ratio[1];
    return num <= 0 || den <= 0 || num == den;
}

static void get_display_size(const struct hwmap *hwmap,
                             uint32_t width, uint32_t height,
                             uint32_t *dst_width, uint32_t *dst_height)
{
    *dst_width  = width;
    *dst_height = height;

    const int *sar = hwmap->sample_aspect_ratio;
    if (has_square_pixels(sar))
        return;

    double w = (double)width;
    double h = (double)height;
    if (sar[0] > sar[1])
        w = w * sar[0] / sar[1];
    else
        h = h * sar[1] / sar[0];

    const struct ngpu_limits *limits = ngpu_ctx_get_limits(hwmap->ctx->gpu_ctx);
    const double scale = fmin(1.0, (double)limits->max_texture_dimension_2d / fmax(w, h));
    *dst_width  = (uint32_t)fmax(round(w * scale), 1.0);
    *dst_height = (uint32_t)fmax(round(h * scale), 1.0);
}

static int init_hwconv(struct hwmap *hwmap, const struct ngli_image *mapped_image,
                       const struct ngli_colormap *colormap)
{
    struct ngl_ctx *ctx = hwmap->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    const struct hwmap_params *params = &hwmap->params;
    const struct ngli_image_params *mapped_params = ngli_image_get_params(mapped_image);
    struct hwconv *hwconv = &hwmap->hwconv;

    ngli_hwconv_reset(hwconv);
    ngli_image_unrefp(&hwmap->hwconv_image);
    ngpu_texture_freep(&hwmap->hwconv_texture);

    uint32_t width, height;
    get_display_size(hwmap, mapped_params->width, mapped_params->height, &width, &height);

    LOG(DEBUG, "converting texture '%s' from %s %ux%u to RGBA %ux%u", hwmap->params.label, hwmap->hwmap_class->name,
        mapped_params->width, mapped_params->height, width, height);

    const struct ngpu_texture_params texture_params = {
        .type          = NGPU_TEXTURE_TYPE_2D,
        .format        = NGPU_FORMAT_R8G8B8A8_UNORM,
        .width         = width,
        .height        = height,
        .min_filter    = params->texture_min_filter,
        .mag_filter    = params->texture_mag_filter,
        .mipmap_filter = params->texture_mipmap_filter,
        .wrap_s        = params->texture_wrap_s,
        .wrap_t        = params->texture_wrap_t,
        .usage         = params->texture_usage | NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT,
    };

    hwmap->hwconv_texture = ngpu_texture_create(gpu_ctx);
    if (!hwmap->hwconv_texture)
        return NGL_ERROR_MEMORY;
    int ret = ngpu_texture_init(hwmap->hwconv_texture, &texture_params);
    if (ret < 0)
        goto end;

    const struct ngli_image_params image_params = {
        .width                = width,
        .height               = height,
        .layout               = NGLI_IMAGE_LAYOUT_DEFAULT,
        .planes               = {hwmap->hwconv_texture},
        .color_scale          = 1.f,
        .color_info           = {
            .space     = NMD_COL_SPC_BT709,
            .range     = NMD_COL_RNG_UNSPECIFIED,
            .primaries = NMD_COL_PRI_BT709,
            .transfer  = NMD_COL_TRC_IEC61966_2_1, // sRGB
        },
        .color_matrix         = {.m = NGLI_MAT4_IDENTITY},
        .mapping_color_matrix = {.m = NGLI_MAT4_IDENTITY},
        .coordinates_matrix   = {.m = NGLI_MAT4_IDENTITY},
    };
    hwmap->hwconv_image = ngli_image_create(&image_params);
    if (!hwmap->hwconv_image) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }

    ret = ngli_hwconv_init(hwconv, ctx, hwmap->hwconv_image, mapped_params, colormap);
    if (ret < 0)
        goto end;

    return 0;

end:
    ngli_hwconv_reset(hwconv);
    ngli_image_unrefp(&hwmap->hwconv_image);
    ngpu_texture_freep(&hwmap->hwconv_texture);
    return ret;
}

static int exec_hwconv(struct hwmap *hwmap, const struct ngli_image *mapped_image)
{
    struct ngl_ctx *ctx = hwmap->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct ngpu_texture *texture = hwmap->hwconv_texture;
    const struct ngpu_texture_params *texture_params = ngpu_texture_get_params(texture);
    struct hwconv *hwconv = &hwmap->hwconv;

    int ret = ngli_hwconv_convert_image(hwconv, mapped_image);
    if (ret < 0)
        return ret;

    if (texture_params->mipmap_filter != NGPU_MIPMAP_FILTER_NONE)
        ngpu_ctx_generate_texture_mipmap(gpu_ctx, texture);

    return 0;
}

static const struct hwmap_class **get_backend_hwmap_classes(enum ngpu_backend_type backend)
{
#if defined(BACKEND_GL) || defined(BACKEND_GLES)
    if (backend == NGPU_BACKEND_OPENGL || backend == NGPU_BACKEND_OPENGLES)
        return ngli_hwmap_gl_classes;
#endif
#ifdef BACKEND_VK
    if (backend == NGPU_BACKEND_VULKAN)
        return ngli_hwmap_vk_classes;
#endif
    return NULL;
}

static int is_image_layout_supported(const struct hwmap_class **classes, enum ngli_image_layout image_layout)
{
    if (!classes)
        return 0;
    for (size_t i = 0; classes[i]; i++) {
        const enum ngli_image_layout *layouts = classes[i]->layouts;
        ngli_assert(layouts);
        for (size_t j = 0; layouts[j] != NGLI_IMAGE_LAYOUT_NONE; j++)
            if (layouts[j] == image_layout)
                return 1;
    }
    return 0;
}

int ngli_hwmap_is_image_layout_supported(enum ngpu_backend_type backend, enum ngli_image_layout image_layout)
{
    static const struct hwmap_class *default_hwmap_classes[] = {&ngli_hwmap_common_class, NULL};
    const struct hwmap_class **extra_hwmap_classes = get_backend_hwmap_classes(backend);
    return is_image_layout_supported(extra_hwmap_classes, image_layout) ||
           is_image_layout_supported(default_hwmap_classes, image_layout);
}

int ngli_hwmap_init(struct hwmap *hwmap, struct ngl_ctx *ctx, const struct hwmap_params *params)
{
    memset(hwmap, 0, sizeof(*hwmap));
    hwmap->ctx = ctx;
    hwmap->params = *params;
    hwmap->pix_fmt = NMD_PIXFMT_NONE;
    hwmap->sample_aspect_ratio[0] = 0;
    hwmap->sample_aspect_ratio[1] = 1;

    enum ngpu_backend_type backend = ngpu_ctx_get_backend_type(ctx->gpu_ctx);
    hwmap->hwmap_classes = get_backend_hwmap_classes(backend);

    return 0;
}

static void hwmap_reset(struct hwmap *hwmap)
{
    hwmap->require_hwconv = false;
    ngli_hwconv_reset(&hwmap->hwconv);
    ngli_image_unrefp(&hwmap->hwconv_image);
    ngpu_texture_freep(&hwmap->hwconv_texture);
    hwmap->hwconv_initialized = false;
    if (hwmap->hwmap_priv_data && hwmap->hwmap_class) {
        hwmap->hwmap_class->uninit(hwmap);
    }
    hwmap->hwmap_class = NULL;
    ngli_freep(&hwmap->hwmap_priv_data);
    hwmap->pix_fmt = NMD_PIXFMT_NONE;
    hwmap->width = 0;
    hwmap->height = 0;
    hwmap->sample_aspect_ratio[0] = 0;
    hwmap->sample_aspect_ratio[1] = 1;
}

static int is_hdr(int trc)
{
    switch (trc) {
    case NMD_COL_TRC_ARIB_STD_B67: // HLG
    case NMD_COL_TRC_SMPTE2084:    // PQ
        return 1;
    default:
        return 0;
    }
}

/*
 * Colors of a still image converted to sRGB: its ICC profile, or primaries
 * other than BT.709 (NULL if none)
 */
static int get_colormap(const struct nmd_frame *frame, const struct color_info *color_info,
                        struct ngli_colormap **colormapp)
{
    *colormapp = NULL;
    const bool has_mapping = ngli_colorconv_has_mapping(color_info, NMD_COL_PRI_BT709);
    if (!frame->icc_profile && !has_mapping)
        return 0;

    struct ngli_colormap *colormap = ngli_try_malloc(sizeof(*colormap));
    if (!colormap)
        return NGL_ERROR_MEMORY;

    if (frame->icc_profile) {
        int ret = ngli_icc_get_colormap(frame->icc_profile, frame->icc_profile_size, colormap);
        if (ret >= 0) {
            if (ngli_colormap_is_srgb(colormap))
                ngli_freep(&colormap);
            *colormapp = colormap;
            return 0;
        }
        if (ret == NGL_ERROR_MEMORY) {
            ngli_freep(&colormap);
            return ret;
        }
        LOG(WARNING, "unsupported ICC profile, %s", has_mapping ? "only its primaries are converted"
                                                                : "the colors are not converted");
    }

    if (!has_mapping) {
        ngli_freep(&colormap);
        return 0;
    }
    ngli_colorconv_get_colormap(color_info, colormap);
    *colormapp = colormap;
    return 0;
}

int ngli_hwmap_map_frame(struct hwmap *hwmap, struct nmd_frame *frame, bool is_image, struct ngli_image **imagep)
{
    /* A replacement image may have a different color profile at the same size. */
    if (is_image ||
        frame->width  != hwmap->width ||
        frame->height != hwmap->height ||
        frame->pix_fmt != hwmap->pix_fmt ||
        frame->sample_aspect_ratio[0] != hwmap->sample_aspect_ratio[0] ||
        frame->sample_aspect_ratio[1] != hwmap->sample_aspect_ratio[1]) {
        hwmap_reset(hwmap);

        const struct hwmap_class *hwmap_class = get_hwmap_class(hwmap, frame);
        ngli_assert(hwmap_class);
        ngli_assert(hwmap_class->priv_size);
        hwmap->hwmap_class = hwmap_class;

        hwmap->hwmap_priv_data = ngli_try_calloc(1, hwmap_class->priv_size);
        if (!hwmap->hwmap_priv_data) {
            nmd_frame_releasep(&frame);
            return NGL_ERROR_MEMORY;
        }

        int ret = hwmap_class->init(hwmap, frame);
        if (ret < 0) {
            nmd_frame_releasep(&frame);
            return ret;
        }
        hwmap->pix_fmt = frame->pix_fmt;
        hwmap->width = frame->width;
        hwmap->height = frame->height;
        hwmap->sample_aspect_ratio[0] = frame->sample_aspect_ratio[0];
        hwmap->sample_aspect_ratio[1] = frame->sample_aspect_ratio[1];

        LOG(DEBUG, "mapping texture '%s' with method: %s", hwmap->params.label, hwmap_class->name);
    }

    // Access frame properties prior to map_frame() call as it may take ownership of the frame
    const struct color_info color_info = ngli_color_info_from_nmd_frame(frame);
    struct ngli_colormap *colormap = NULL;
    int ret = is_image ? get_colormap(frame, &color_info, &colormap) : 0;
    if (ret < 0) {
        nmd_frame_releasep(&frame);
        return ret;
    }

    struct ngli_image *image = NULL;
    ret = hwmap->hwmap_class->map_frame(hwmap, frame, &image);
    if (ret < 0)
        goto end;
    ngli_assert(image);

    if (is_hdr(color_info.transfer) || colormap)
        hwmap->require_hwconv = true;

    if (!has_square_pixels(hwmap->sample_aspect_ratio)) {
        const enum ngli_image_layout layout = ngli_image_get_params(image)->layout;
        if (ngli_hwconv_is_layout_supported(layout)) {
            hwmap->require_hwconv = true;
        } else if (!hwmap->sample_aspect_ratio_warned) {
            LOG(WARNING, "cannot correct sample aspect ratio %d:%d for texture '%s' mapped with %s; "
                "using square pixels", hwmap->sample_aspect_ratio[0],
                hwmap->sample_aspect_ratio[1], hwmap->params.label, hwmap->hwmap_class->name);
            hwmap->sample_aspect_ratio_warned = true;
        }
    }

    if (hwmap->require_hwconv) {
        if (!hwmap->hwconv_initialized) {
            ret = init_hwconv(hwmap, image, colormap);
            if (ret < 0)
                goto end;
            hwmap->hwconv_initialized = true;
        }
        ret = exec_hwconv(hwmap, image);
        if (ret < 0)
            goto end;
        struct ngli_image_params image_params = *ngli_image_get_params(hwmap->hwconv_image);
        image_params.ts = ngli_image_get_params(image)->ts;
        struct ngli_image *converted_image = ngli_image_create(&image_params);
        if (!converted_image) {
            ret = NGL_ERROR_MEMORY;
            goto end;
        }
        ngli_image_unrefp(&image);
        image = converted_image;
    }

    ngli_image_unrefp(imagep);
    *imagep = image;
    image = NULL;

end:
    ngli_freep(&colormap);
    ngli_image_unrefp(&image);
    if (!(hwmap->hwmap_class->flags &  HWMAP_FLAG_FRAME_OWNER))
        nmd_frame_releasep(&frame);
    return ret;
}

void ngli_hwmap_uninit(struct hwmap *hwmap)
{
    hwmap_reset(hwmap);
    memset(hwmap, 0, sizeof(*hwmap));
}
