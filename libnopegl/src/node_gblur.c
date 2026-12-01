/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2023 Nope Forge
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

#include <nopegpu/nopegpu.h>

#include "gaussian_blur.h"
#include "internal.h"
#include "log.h"
#include "node_texture.h"
#include "node_uniform.h"
#include "nopegl/nopegl.h"
#include "rtt.h"
#include "libnopeutil/utils.h"

#define _CONSTANT_TO_STR(v) #v
#define CONSTANT_TO_STR(v) _CONSTANT_TO_STR(v)

struct gblur_opts {
    struct ngl_node *source;
    struct ngl_node *destination;
    struct ngl_node *blurriness_node;
    float blurriness;
};

struct gblur_priv {
    float blurriness;

    /* Source image */
    struct image_resource *image;

    /* Render the vertical pass to the destination */
    int dst_is_resizable;
    struct rtt_ctx *dst_rtt_ctx;

    struct gaussian_blur *blur;
};

#define OFFSET(x) offsetof(struct gblur_opts, x)
static const struct node_param gblur_params[] = {
    {"source",            NGLI_PARAM_TYPE_NODE, OFFSET(source),
                          .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                          .flags=NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                          .desc=NGLI_DOCSTRING("source to use for the blur")},
    {"destination",       NGLI_PARAM_TYPE_NODE, OFFSET(destination),
                          .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                          .flags=NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                          .desc=NGLI_DOCSTRING("destination to use for the blur")},
    {"blurriness",        NGLI_PARAM_TYPE_F32, OFFSET(blurriness_node), {.f32=0.03f},
                          .flags=NGLI_PARAM_FLAG_ALLOW_NODE,
                          .desc=NGLI_DOCSTRING("amount of blurriness in the range [0,1] "
                                               "where 1 is equivalent of a blur radius of "
                                               CONSTANT_TO_STR(NGLI_GAUSSIAN_BLUR_MAX_RADIUS) "px")},
    {NULL}
};

static int update_kernel(struct ngl_node *node)
{
    struct gblur_priv *s = node->priv_data;
    const struct gblur_opts *o = node->opts;

    const float blurriness = *(float *)ngli_node_get_data_ptr(o->blurriness_node, &o->blurriness);
    if (blurriness < 0.0)
        return NGL_ERROR_INVALID_ARG;

    if (s->blurriness == blurriness)
        return 0;

    s->blurriness = blurriness;

    const float radius_f = NGLI_CLAMP(blurriness, 0.f, 1.f) * (float)NGLI_GAUSSIAN_BLUR_MAX_RADIUS;
    const int32_t radius_i = (int32_t)ceil(radius_f);
    const int32_t radius = NGLI_MIN(radius_i, NGLI_GAUSSIAN_BLUR_MAX_RADIUS);

    /*
     * Compute sigma for a given precision (1e-3f should be fine for up to
     * 10-bit image formats).
     * See:
     * - https://en.wikipedia.org/wiki/Talk%3AGaussian_blur#Radius_again
     * - https://en.wikipedia.org/wiki/68%E2%80%9395%E2%80%9399.7_rule
     */
    const float sigma = (radius_f + 1.f) / sqrtf(-2.f * logf(1e-3f));

    const float sigmas[] = {sigma, sigma};
    const int32_t radii[] = {radius, radius};
    return ngli_gaussian_blur_set_kernels(s->blur, sigmas, radii);
}

static int gblur_init(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct gblur_priv *s = node->priv_data;
    const struct gblur_opts *o = node->opts;

    struct texture_info *src_info = o->source->priv_data;
    s->image = ngli_image_resource_ref(src_info->resource);

    /* Disable direct rendering */
    src_info->supported_image_layouts = NGLI_IMAGE_LAYOUT_DEFAULT_BIT;

    /* Override texture params */
    src_info->params.min_filter = NGPU_FILTER_LINEAR;
    src_info->params.mag_filter = NGPU_FILTER_LINEAR;
    src_info->params.wrap_s     = NGPU_WRAP_MIRRORED_REPEAT;
    src_info->params.wrap_t     = NGPU_WRAP_MIRRORED_REPEAT;

    struct texture_info *dst_info = o->destination->priv_data;
    dst_info->params.usage |= NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;

    s->dst_is_resizable = (dst_info->params.width == 0 && dst_info->params.height == 0);

    int ret = ngli_rtt_check_dimensions(ctx->gpu_ctx, dst_info->params.width, dst_info->params.height);
    if (ret < 0)
        return ret;

    /* No kernel yet */
    s->blurriness = -1.f;

    s->blur = ngli_gaussian_blur_create(ctx);
    if (!s->blur)
        return NGL_ERROR_MEMORY;
    return ngli_gaussian_blur_init(s->blur, s->image, NGPU_WRAP_MIRRORED_REPEAT,
                                   src_info->params.format, dst_info->params.format, 1);
}

static int resize(struct ngl_node *node)
{
    int ret = 0;
    struct ngl_ctx *ctx = node->ctx;
    struct gblur_priv *s = node->priv_data;
    const struct gblur_opts *o = node->opts;

    ngli_node_pre_draw(o->source);
    ngli_node_draw(o->source);

    struct texture_info *src_info = o->source->priv_data;
    const uint32_t width = ngli_image_get_params(src_info->image)->width;
    const uint32_t height = ngli_image_get_params(src_info->image)->height;
    if (s->dst_rtt_ctx) {
        uint32_t current_width, current_height;
        ngli_rtt_get_dimensions(s->dst_rtt_ctx, &current_width, &current_height);
        if (!s->dst_is_resizable || (current_width == width && current_height == height))
            return 0;
    }

    struct texture_info *dst_info = o->destination->priv_data;
    struct ngpu_texture *dst = NULL;
    struct ngli_image *dst_image = NULL;
    struct rtt_ctx *dst_rtt_ctx = NULL;

    dst = dst_info->texture;
    if (s->dst_is_resizable) {
        dst = ngpu_texture_create(ctx->gpu_ctx);
        if (!dst) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }

        struct ngpu_texture_params params = dst_info->params;
        params.width = width;
        params.height = height;
        ret = ngpu_texture_init(dst, &params);
        if (ret < 0)
            goto fail;
    }

    dst_rtt_ctx = ngli_rtt_create(ctx);
    if (!dst_rtt_ctx) {
        ret = NGL_ERROR_MEMORY;
        goto fail;
    }

    const struct rtt_params rtt_params = (struct rtt_params) {
        .width  = ngpu_texture_get_params(dst)->width,
        .height = ngpu_texture_get_params(dst)->height,
        .nb_colors = 1,
        .colors[0] = {
            .attachment = dst,
            .load_op = NGPU_LOAD_OP_CLEAR,
            .store_op = NGPU_STORE_OP_STORE,
        },
    };

    ret = ngli_rtt_init(dst_rtt_ctx, &rtt_params);
    if (ret < 0)
        goto fail;

    if (s->dst_is_resizable) {
        struct ngli_image_params image_params = *ngli_image_get_params(dst_info->image);
        image_params.width = ngpu_texture_get_params(dst)->width;
        image_params.height = ngpu_texture_get_params(dst)->height;
        image_params.planes[0] = dst;
        dst_image = ngli_image_create(&image_params);
        if (!dst_image) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }

        struct ngpu_texture *old_texture = dst_info->texture;
        dst_info->texture = dst;
        ngli_image_unrefp(&dst_info->image);
        dst_info->image = dst_image;
        ngli_image_resource_set(dst_info->resource, dst_info->image);
        ngpu_texture_freep(&old_texture);
    }

    ngli_rtt_freep(&s->dst_rtt_ctx);
    s->dst_rtt_ctx = dst_rtt_ctx;

    return 0;

fail:
    ngli_image_unrefp(&dst_image);
    ngli_rtt_freep(&dst_rtt_ctx);
    if (s->dst_is_resizable)
        ngpu_texture_freep(&dst);

    LOG(ERROR, "failed to resize blur: %ux%u", width, height);
    return ret;
}

static void gblur_pre_draw(struct ngl_node *node)
{
    struct gblur_priv *s = node->priv_data;

    int ret = resize(node);
    if (ret < 0)
        return;

    ret = update_kernel(node);
    if (ret < 0)
        return;

    ngli_gaussian_blur_draw(s->blur, s->dst_rtt_ctx);
}

static void gblur_release(struct ngl_node *node)
{
    struct gblur_priv *s = node->priv_data;
    ngli_gaussian_blur_release(s->blur);
    ngli_rtt_freep(&s->dst_rtt_ctx);
}

static void gblur_uninit(struct ngl_node *node)
{
    struct gblur_priv *s = node->priv_data;
    ngli_gaussian_blur_freep(&s->blur);
    ngli_image_resource_unrefp(&s->image);
}

const struct node_class ngli_gblur_class = {
    .id        = NGL_NODE_GAUSSIANBLUR,
    .name      = "GaussianBlur",
    .init      = gblur_init,
    .update    = ngli_node_update_children,
    .pre_draw  = gblur_pre_draw,
    .release   = gblur_release,
    .uninit    = gblur_uninit,
    .opts_size = sizeof(struct gblur_opts),
    .priv_size = sizeof(struct gblur_priv),
    .params    = gblur_params,
    .file      = __FILE__,
};
