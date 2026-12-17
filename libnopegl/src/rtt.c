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

#include <stdlib.h>
#include <string.h>

#include <nopegpu/nopegpu.h>

#include "internal.h"
#include "libnopeutil/memory.h"
#include "log.h"
#include "rtt.h"

struct rtt_ctx {
    struct ngl_ctx *ctx;
    struct rtt_params params;

    struct ngpu_texture *color;

    struct ngpu_rendertarget *rt;
    struct ngpu_texture *depth;

    struct ngpu_texture *ms_colors[NGPU_MAX_COLOR_ATTACHMENTS];
    size_t nb_ms_colors;
    struct ngpu_texture *ms_depth;

    struct ngli_image *images[NGPU_MAX_COLOR_ATTACHMENTS];

    int started;
    struct ngpu_viewport prev_viewport;
    struct ngpu_scissor prev_scissor;
    struct ngpu_rendertarget *prev_rendertarget;
};

int ngli_rtt_check_dimensions(struct ngpu_ctx *gpu_ctx, uint32_t width, uint32_t height)
{
    const struct ngpu_limits *limits = ngpu_ctx_get_limits(gpu_ctx);
    if (width > limits->max_framebuffer_width || height > limits->max_framebuffer_height) {
        LOG(ERROR, "render target dimensions (%u,%u) exceed device limits (%u,%u)",
            width, height, limits->max_framebuffer_width, limits->max_framebuffer_height);
        return NGL_ERROR_GRAPHICS_LIMIT_EXCEEDED;
    }
    return 0;
}

struct rtt_ctx *ngli_rtt_create(struct ngl_ctx *ctx)
{
    struct rtt_ctx *s = ngli_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->ctx = ctx;
    return s;
}

int ngli_rtt_init(struct rtt_ctx *s, const struct rtt_params *params)
{
    struct ngl_ctx *ctx = s->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;

    s->params = *params;

    const uint32_t transient_usage = NGPU_TEXTURE_USAGE_TRANSIENT_ATTACHMENT_BIT;

    struct ngpu_rendertarget_params rt_params = {
        .width = s->params.width,
        .height = s->params.height,
    };

    for (size_t i = 0; i < s->params.nb_colors; i++) {
        struct ngpu_attachment *attachment = &s->params.colors[i];
        if (s->params.samples > 1) {
            struct ngpu_texture *texture = attachment->attachment;
            const uint32_t texture_layer = attachment->attachment_layer;

            struct ngpu_texture *ms_texture = ngpu_texture_create(gpu_ctx);
            if (!ms_texture)
                return NGL_ERROR_MEMORY;
            s->ms_colors[s->nb_ms_colors++] = ms_texture;

            struct ngpu_texture_params attachment_params = {
                .type    = NGPU_TEXTURE_TYPE_2D,
                .format  = ngpu_texture_get_params(texture)->format,
                .width   = s->params.width,
                .height  = s->params.height,
                .samples = s->params.samples,
                .usage   = NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | transient_usage,
            };
            int ret = ngpu_texture_init(ms_texture, &attachment_params);
            if (ret < 0)
                return ret;

            rt_params.colors[rt_params.nb_colors].attachment = ms_texture;
            rt_params.colors[rt_params.nb_colors].attachment_layer = 0;
            rt_params.colors[rt_params.nb_colors].resolve_target = texture;
            rt_params.colors[rt_params.nb_colors].resolve_target_layer = texture_layer;
            rt_params.colors[rt_params.nb_colors].load_op = NGPU_LOAD_OP_CLEAR;
            float *clear_value = rt_params.colors[rt_params.nb_colors].clear_value;
            memcpy(clear_value, attachment->clear_value, sizeof(attachment->clear_value));
            rt_params.colors[rt_params.nb_colors].store_op = NGPU_STORE_OP_DONT_CARE;
        } else {
            rt_params.colors[rt_params.nb_colors] = s->params.colors[i];
        }

        const struct ngli_image_params image_params = {
            .width                = s->params.width,
            .height               = s->params.height,
            .layout               = NGLI_IMAGE_LAYOUT_DEFAULT,
            .planes               = {rt_params.colors[i].attachment},
            .color_info           = NGLI_COLOR_INFO_DEFAULTS,
            .color_matrix         = {.m = NGLI_MAT4_IDENTITY},
            .mapping_color_matrix = {.m = NGLI_MAT4_IDENTITY},
            .coordinates_matrix   = {.m = NGLI_MAT4_IDENTITY},
        };
        struct ngli_image *image = ngli_image_create(&image_params);
        if (!image)
            return NGL_ERROR_MEMORY;
        ngli_image_unrefp(&s->images[i]);
        s->images[i] = image;

        rt_params.nb_colors++;
    }

    if (s->params.depth_stencil.attachment) {
        struct ngpu_attachment *attachment = &s->params.depth_stencil;
        if (s->params.samples > 1) {
            struct ngpu_texture *texture = attachment->attachment;
            const uint32_t texture_layer = attachment->attachment_layer;

            struct ngpu_texture *ms_texture = ngpu_texture_create(gpu_ctx);
            if (!ms_texture)
                return NGL_ERROR_MEMORY;
            s->ms_depth = ms_texture;

            struct ngpu_texture_params attachment_params = {
                .type    = NGPU_TEXTURE_TYPE_2D,
                .format  = ngpu_texture_get_params(texture)->format,
                .width   = s->params.width,
                .height  = s->params.height,
                .samples = s->params.samples,
                .usage   = NGPU_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | transient_usage,
            };
            int ret = ngpu_texture_init(ms_texture, &attachment_params);
            if (ret < 0)
                return ret;

            rt_params.depth_stencil.attachment = ms_texture;
            rt_params.depth_stencil.attachment_layer = 0;
            rt_params.depth_stencil.resolve_target = texture;
            rt_params.depth_stencil.resolve_target_layer = texture_layer;
            rt_params.depth_stencil.load_op = NGPU_LOAD_OP_CLEAR;
            rt_params.depth_stencil.store_op = NGPU_STORE_OP_DONT_CARE;
        } else {
            rt_params.depth_stencil = s->params.depth_stencil;
        }
    } else if (s->params.depth_stencil_format != NGPU_FORMAT_UNDEFINED) {
        struct ngpu_texture *depth = ngpu_texture_create(gpu_ctx);
        if (!depth)
            return NGL_ERROR_MEMORY;
        s->depth = depth;

        struct ngpu_texture_params attachment_params = {
            .type    = NGPU_TEXTURE_TYPE_2D,
            .format  = s->params.depth_stencil_format,
            .width   = s->params.width,
            .height  = s->params.height,
            .samples = s->params.samples,
            .usage   = NGPU_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | transient_usage,
        };
        int ret = ngpu_texture_init(depth, &attachment_params);
        if (ret < 0)
            return ret;

        rt_params.depth_stencil.attachment = depth;
        rt_params.depth_stencil.load_op = NGPU_LOAD_OP_CLEAR;
        rt_params.depth_stencil.store_op = NGPU_STORE_OP_DONT_CARE;
    }

    s->rt = ngpu_rendertarget_create(gpu_ctx);
    if (!s->rt)
        return NGL_ERROR_MEMORY;

    int ret = ngpu_rendertarget_init(s->rt, &rt_params);
    if (ret < 0)
        return ret;

    return 0;
}

int ngli_rtt_from_texture_params(struct rtt_ctx *s, const struct ngpu_texture_params *params)
{
    return ngli_rtt_from_texture_params_with_depth_stencil(s, params, NGPU_FORMAT_UNDEFINED);
}

int ngli_rtt_from_texture_params_with_depth_stencil(struct rtt_ctx *s, const struct ngpu_texture_params *params,
                                                    enum ngpu_format depth_stencil_format)
{
    struct ngl_ctx *ctx = s->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;

    s->color = ngpu_texture_create(gpu_ctx);
    if (!s->color)
        return NGL_ERROR_MEMORY;

    int ret = ngpu_texture_init(s->color, params);
    if (ret < 0)
        return ret;

    const struct rtt_params rtt_params = (struct rtt_params) {
        .width = params->width,
        .height = params->height,
        .nb_colors = 1,
        .colors[0] = {
            .attachment = s->color,
            .load_op = NGPU_LOAD_OP_CLEAR,
            .store_op = NGPU_STORE_OP_STORE,
        },
        .depth_stencil_format = depth_stencil_format,
    };

    return ngli_rtt_init(s, &rtt_params);
}

void ngli_rtt_get_dimensions(struct rtt_ctx *s, uint32_t *width, uint32_t *height)
{
    *width = s->params.width;
    *height = s->params.height;
}

struct ngpu_texture *ngli_rtt_get_texture(struct rtt_ctx *s, size_t index)
{
    ngli_assert(index < s->params.nb_colors);
    return s->params.colors[index].attachment;
}

struct ngli_image *ngli_rtt_get_image(struct rtt_ctx *s, size_t index)
{
    ngli_assert(index < s->params.nb_colors);
    return s->images[index];
}

void ngli_rtt_begin(struct rtt_ctx *s)
{
    struct ngl_ctx *ctx = s->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;

    ngli_assert(!s->started);
    s->started = 1;
    s->prev_viewport = ctx->viewport;
    s->prev_scissor = ctx->scissor;
    s->prev_rendertarget = ctx->current_rendertarget;

    if (ngpu_ctx_is_render_pass_active(gpu_ctx)) {
        ngpu_ctx_end_render_pass(gpu_ctx);
    }

    const uint32_t width = s->params.width;
    const uint32_t height = s->params.height;
    ctx->viewport = (struct ngpu_viewport){0.f, 0.f, (float)width, (float)height};
    ctx->scissor = (struct ngpu_scissor){0, 0, width, height};

    ctx->current_rendertarget = s->rt;
}

void ngli_rtt_end(struct rtt_ctx *s)
{
    struct ngl_ctx *ctx = s->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;

    ngli_assert(s->started);
    s->started = 0;

    if (!ngpu_ctx_is_render_pass_active(gpu_ctx)) {
        ngpu_ctx_begin_render_pass(gpu_ctx, ctx->current_rendertarget);
    }
    ngpu_ctx_end_render_pass(gpu_ctx);

    ctx->current_rendertarget = s->prev_rendertarget;
    ctx->viewport = s->prev_viewport;
    ctx->scissor = s->prev_scissor;

    for (size_t i = 0; i < s->params.nb_colors; i++) {
        struct ngpu_texture *texture = s->params.colors[i].attachment;
        const struct ngpu_texture_params *texture_params = ngpu_texture_get_params(texture);
        if (texture_params->mipmap_filter != NGPU_MIPMAP_FILTER_NONE)
            ngpu_ctx_generate_texture_mipmap(gpu_ctx, texture);
    }
}

void ngli_rtt_freep(struct rtt_ctx **sp)
{
    struct rtt_ctx *s = *sp;
    if (!s)
        return;

    ngpu_rendertarget_freep(&s->rt);
    ngpu_texture_freep(&s->depth);

    for (size_t i = 0; i < s->nb_ms_colors; i++)
        ngpu_texture_freep(&s->ms_colors[i]);
    s->nb_ms_colors = 0;
    ngpu_texture_freep(&s->ms_depth);
    ngpu_texture_freep(&s->color);

    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->images); i++)
        ngli_image_unrefp(&s->images[i]);
    ngli_freep(sp);
}
