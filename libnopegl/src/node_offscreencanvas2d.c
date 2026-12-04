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

#include <stddef.h>
#include <string.h>

#include <nopegpu/nopegpu.h>

#include "internal.h"
#include "node2d.h"
#include "log.h"
#include "math_utils.h"
#include "node_texture.h"
#include "node_textureview.h"
#include "nopegl/nopegl.h"
#include "rtt.h"
#include "libnopeutil/darray.h"
#include "libnopeutil/utils.h"

struct offscreencanvas2d_opts {
    struct ngli_node_darray children;
    int32_t width;
    int32_t height;
    struct ngli_node_darray color_textures;
    struct ngl_node *depth_texture;
    uint32_t samples;
    float clear_color[4];
};

struct offscreencanvas2d_priv {
    struct ngli_node2d_info node2d_info;

    uint32_t rtt_width;
    uint32_t rtt_height;
    int resizable;
    struct ngpu_rendertarget_layout layout;
    struct rtt_params rtt_params;
    struct rtt_ctx *rtt_ctx;
};

#define OFFSET(x) offsetof(struct offscreencanvas2d_opts, x)
static const struct node_param offscreencanvas2d_params[] = {
    {
        .key        = "children",
        .type       = NGLI_PARAM_TYPE_NODELIST,
        .offset     = OFFSET(children),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .node_types = NGLI_NODE2D_TYPES_LIST,
        .desc       = NGLI_DOCSTRING("2D scenes to render offscreen"),
    }, {
        .key        = "width",
        .type       = NGLI_PARAM_TYPE_I32,
        .offset     = OFFSET(width),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc       = NGLI_DOCSTRING("canvas width in pixels (0 inherits the parent canvas width, "
                                     "or falls back to the render target width)"),
    }, {
        .key        = "height",
        .type       = NGLI_PARAM_TYPE_I32,
        .offset     = OFFSET(height),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc       = NGLI_DOCSTRING("canvas height in pixels (0 inherits the parent canvas height, "
                                     "or falls back to the render target height)"),
    }, {
        .key        = "color_textures",
        .type       = NGLI_PARAM_TYPE_NODELIST,
        .offset     = OFFSET(color_textures),
        .node_types = (const uint32_t[]){
            NGL_NODE_TEXTURE2D,
            NGL_NODE_TEXTURE2DARRAY,
            NGL_NODE_TEXTURE3D,
            NGL_NODE_TEXTURECUBE,
            NGL_NODE_TEXTUREVIEW,
            NGLI_NODE_NONE
        },
        .desc       = NGLI_DOCSTRING("destination color texture"),
    }, {
        .key        = "depth_texture",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(depth_texture),
        .flags      = NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
        .node_types = (const uint32_t[]){NGL_NODE_TEXTURE2D, NGL_NODE_TEXTUREVIEW, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("destination depth (and potentially combined stencil) texture"),
    }, {
        .key        = "samples",
        .type       = NGLI_PARAM_TYPE_I32,
        .offset     = OFFSET(samples),
        .desc       = NGLI_DOCSTRING("number of samples used for multisampling anti-aliasing"),
    }, {
        .key        = "clear_color",
        .type       = NGLI_PARAM_TYPE_VEC4,
        .offset     = OFFSET(clear_color),
        .desc       = NGLI_DOCSTRING("color used to clear the color texture"),
    },
    {NULL}
};
#undef OFFSET

struct rtt_texture_info {
    struct ngl_node *node;
    struct texture_info *info;
    uint32_t layer_base;
    uint32_t layer_count;
};

static struct rtt_texture_info get_rtt_texture_info(struct ngl_node *node)
{
    if (node->cls->id == NGL_NODE_TEXTUREVIEW) {
        const struct textureview_opts *v = node->opts;
        struct texture_info *info = v->texture->priv_data;
        return (struct rtt_texture_info){node, info, v->layer, 1};
    }
    struct texture_info *info = node->priv_data;
    const uint32_t nb_layers = info->params.type == NGPU_TEXTURE_TYPE_CUBE ? 6 : 1;
    return (struct rtt_texture_info){node, info, 0, nb_layers};
}

static int offscreencanvas2d_init(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    const struct ngpu_limits *limits = ngpu_ctx_get_limits(gpu_ctx);
    struct offscreencanvas2d_priv *s = node->priv_data;
    const struct offscreencanvas2d_opts *o = node->opts;

    if (!o->color_textures.count) {
        LOG(ERROR, "at least one color texture must be specified");
        return NGL_ERROR_INVALID_ARG;
    }

    s->layout.samples = o->samples;

    size_t nb_color_attachments = 0;
    for (size_t i = 0; i < o->color_textures.count; i++) {
        const struct rtt_texture_info texture_info = get_rtt_texture_info(o->color_textures.data[i]);
        nb_color_attachments += texture_info.layer_count;
        if (nb_color_attachments > limits->max_color_attachments) {
            LOG(ERROR, "context does not support more than %u color attachments", limits->max_color_attachments);
            return NGL_ERROR_UNSUPPORTED;
        }

        if (ngli_node_texture_has_media_data_src(texture_info.node)) {
            LOG(ERROR, "render targets cannot have a data source");
            return NGL_ERROR_INVALID_ARG;
        }

        struct ngpu_texture_params *params = &texture_info.info->params;
        if (i == 0) {
            s->rtt_width = params->width;
            s->rtt_height = params->height;
            s->resizable = (s->rtt_width == 0 && s->rtt_height == 0);
        } else if (s->rtt_width != params->width || s->rtt_height != params->height) {
            LOG(ERROR, "all color texture dimensions do not match: %ux%u != %ux%u",
                s->rtt_width, s->rtt_height, params->width, params->height);
            return NGL_ERROR_INVALID_ARG;
        }

        params->usage |= NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;
        for (uint32_t j = 0; j < texture_info.layer_count; j++) {
            s->layout.colors[s->layout.nb_colors].format = params->format;
            s->layout.colors[s->layout.nb_colors].resolve = o->samples > 1;
            s->layout.nb_colors++;
        }
    }

    int ret = ngli_rtt_check_dimensions(gpu_ctx, s->rtt_width, s->rtt_height);
    if (ret < 0)
        return ret;

    if (o->depth_texture) {
        const struct rtt_texture_info texture_info = get_rtt_texture_info(o->depth_texture);

        if (ngli_node_texture_has_media_data_src(texture_info.node)) {
            LOG(ERROR, "render targets cannot have a data source");
            return NGL_ERROR_INVALID_ARG;
        }

        struct ngpu_texture_params *params = &texture_info.info->params;
        if (s->rtt_width != params->width || s->rtt_height != params->height) {
            LOG(ERROR, "color and depth texture dimensions do not match: %ux%u != %ux%u",
                s->rtt_width, s->rtt_height, params->width, params->height);
            return NGL_ERROR_INVALID_ARG;
        }

        const uint64_t features = ngpu_ctx_get_features(gpu_ctx);
        if (!(features & NGPU_FEATURE_DEPTH_STENCIL_RESOLVE_BIT) && o->samples > 0) {
            LOG(ERROR, "context does not support resolving depth/stencil attachments");
            return NGL_ERROR_GRAPHICS_UNSUPPORTED;
        }

        params->usage |= NGPU_TEXTURE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT;
        s->layout.depth_stencil.format = params->format;
        s->layout.depth_stencil.resolve = o->samples > 1;
    }

    return 0;
}

static void offscreencanvas2d_get_rendertarget_layout(const struct ngl_node *node,
                                                      struct ngpu_rendertarget_layout *layout)
{
    const struct offscreencanvas2d_priv *s = node->priv_data;
    *layout = s->layout;
}

static int offscreencanvas2d_prefetch(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct offscreencanvas2d_priv *s = node->priv_data;
    const struct offscreencanvas2d_opts *o = node->opts;

    s->rtt_params = (struct rtt_params) {
        .width = s->rtt_width,
        .height = s->rtt_height,
        .samples = o->samples,
    };

    for (size_t i = 0; i < o->color_textures.count; i++) {
        const struct rtt_texture_info rti = get_rtt_texture_info(o->color_textures.data[i]);
        struct ngpu_texture *texture = rti.info->texture;
        const uint32_t layer_end = rti.layer_base + rti.layer_count;
        for (uint32_t j = rti.layer_base; j < layer_end; j++) {
            s->rtt_params.colors[s->rtt_params.nb_colors++] = (struct ngpu_attachment) {
                .attachment       = texture,
                .attachment_layer = j,
                .load_op          = NGPU_LOAD_OP_CLEAR,
                .clear_value      = {NGLI_ARG_VEC4(o->clear_color)},
                .store_op         = NGPU_STORE_OP_STORE,
            };
        }
        struct ngli_mat4 coordinates;
        ngpu_ctx_get_rendertarget_uvcoord_matrix(gpu_ctx, coordinates.m);
        ngli_image_set_coordinates_matrix(rti.info->image, &coordinates);
    }

    if (o->depth_texture) {
        const struct rtt_texture_info rti = get_rtt_texture_info(o->depth_texture);
        s->rtt_params.depth_stencil = (struct ngpu_attachment) {
            .attachment       = rti.info->texture,
            .attachment_layer = rti.layer_base,
            .load_op          = NGPU_LOAD_OP_CLEAR,
            .store_op         = NGPU_STORE_OP_STORE,
        };
    }

    if (s->resizable)
        return 0;

    s->rtt_ctx = ngli_rtt_create(ctx);
    if (!s->rtt_ctx)
        return NGL_ERROR_MEMORY;

    return ngli_rtt_init(s->rtt_ctx, &s->rtt_params);
}

static int offscreencanvas2d_resize(struct ngl_node *node)
{
    int ret = 0;
    struct ngl_ctx *ctx = node->ctx;
    struct offscreencanvas2d_priv *s = node->priv_data;
    const struct offscreencanvas2d_opts *o = node->opts;

    const uint32_t width = NGLI_MAX((uint32_t)ctx->viewport.width, 1);
    const uint32_t height = NGLI_MAX((uint32_t)ctx->viewport.height, 1);
    if (s->rtt_ctx) {
        uint32_t current_width, current_height;
        ngli_rtt_get_dimensions(s->rtt_ctx, &current_width, &current_height);
        if (current_width == width && current_height == height)
            return 0;
    }

    struct ngpu_texture *textures[NGPU_MAX_COLOR_ATTACHMENTS] = {NULL};
    struct ngpu_texture *depth_texture = NULL;
    struct ngli_image *images[NGPU_MAX_COLOR_ATTACHMENTS] = {NULL};
    struct ngli_image *depth_image = NULL;
    struct rtt_ctx *rtt_ctx = NULL;

    for (size_t i = 0; i < o->color_textures.count; i++) {
        textures[i] = ngpu_texture_create(ctx->gpu_ctx);
        if (!textures[i]) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }

        const struct rtt_texture_info info = get_rtt_texture_info(o->color_textures.data[i]);
        struct ngpu_texture_params texture_params = info.info->params;
        texture_params.width = width;
        texture_params.height = height;

        ret = ngpu_texture_init(textures[i], &texture_params);
        if (ret < 0)
            goto fail;
    }

    if (o->depth_texture) {
        depth_texture = ngpu_texture_create(ctx->gpu_ctx);
        if (!depth_texture) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }

        const struct rtt_texture_info info = get_rtt_texture_info(o->depth_texture);
        struct ngpu_texture_params texture_params = info.info->params;
        texture_params.width = width;
        texture_params.height = height;

        ret = ngpu_texture_init(depth_texture, &texture_params);
        if (ret < 0)
            goto fail;
    }

    rtt_ctx = ngli_rtt_create(ctx);
    if (!rtt_ctx) {
        ret = NGL_ERROR_MEMORY;
        goto fail;
    }

    struct rtt_params params = s->rtt_params;
    params.width  = width;
    params.height = height;

    for (size_t i = 0; i < o->color_textures.count; i++)
        params.colors[i].attachment = textures[i];
    params.depth_stencil.attachment = depth_texture;

    ret = ngli_rtt_init(rtt_ctx, &params);
    if (ret < 0)
        goto fail;

    for (size_t i = 0; i < o->color_textures.count; i++) {
        const struct rtt_texture_info info = get_rtt_texture_info(o->color_textures.data[i]);
        struct ngli_image_params image_params = *ngli_image_get_params(info.info->image);
        image_params.width = width;
        image_params.height = height;
        image_params.planes[0] = textures[i];
        images[i] = ngli_image_create(&image_params);
        if (!images[i]) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }
    }
    if (o->depth_texture) {
        const struct rtt_texture_info info = get_rtt_texture_info(o->depth_texture);
        struct ngli_image_params image_params = *ngli_image_get_params(info.info->image);
        image_params.width = width;
        image_params.height = height;
        image_params.planes[0] = depth_texture;
        depth_image = ngli_image_create(&image_params);
        if (!depth_image) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }
    }

    ngli_rtt_freep(&s->rtt_ctx);

    s->rtt_width = width;
    s->rtt_height = height;
    s->rtt_params = params;
    s->rtt_ctx = rtt_ctx;

    for (size_t i = 0; i < o->color_textures.count; i++) {
        const struct rtt_texture_info info = get_rtt_texture_info(o->color_textures.data[i]);
        struct texture_info *texture_info = info.info;
        struct ngpu_texture *old_texture = texture_info->texture;
        texture_info->texture = textures[i];
        ngli_image_unrefp(&texture_info->image);
        texture_info->image = images[i];
        ngli_image_resource_set(texture_info->resource, texture_info->image);
        ngpu_texture_freep(&old_texture);
    }

    if (o->depth_texture) {
        const struct rtt_texture_info info = get_rtt_texture_info(o->depth_texture);
        struct texture_info *texture_info = info.info;
        struct ngpu_texture *old_texture = texture_info->texture;
        texture_info->texture = depth_texture;
        ngli_image_unrefp(&texture_info->image);
        texture_info->image = depth_image;
        ngli_image_resource_set(texture_info->resource, texture_info->image);
        ngpu_texture_freep(&old_texture);
    }

    return 0;

fail:
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(images); i++)
        ngli_image_unrefp(&images[i]);
    ngli_image_unrefp(&depth_image);
    for (size_t i = 0; i < o->color_textures.count; i++)
        ngpu_texture_freep(&textures[i]);
    ngpu_texture_freep(&depth_texture);
    ngli_rtt_freep(&rtt_ctx);

    LOG(ERROR, "failed to resize offscreen canvas: %ux%u", width, height);
    return ret;
}

static void offscreencanvas2d_pre_draw(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct offscreencanvas2d_priv *s = node->priv_data;
    const struct offscreencanvas2d_opts *o = node->opts;

    /* This node draws only offscreen and must not affect ancestor bounds. */
    s->node2d_info.screen_aabb = NGLI_AABB_EMPTY;

    /* Handle resizable textures */
    if (s->resizable) {
        int ret = offscreencanvas2d_resize(node);
        if (ret < 0)
            return;
    }

    /* Save previous 2D state */
    const struct ngli_mat4 prev_projection_2d = ctx->projection_2d_matrix;
    const struct ngli_mat4 prev_transform_2d = ctx->transform_2d_matrix;
    const float prev_opacity_2d = ctx->opacity_2d;
    const float prev_canvas_2d_width = ctx->canvas_2d_width;
    const float prev_canvas_2d_height = ctx->canvas_2d_height;
    const size_t prev_nb_clips_2d = ctx->nb_clips_2d;
    struct ngli_clip2d prev_clips_2d[NGLI_MAX_CLIPS_2D];
    memcpy(prev_clips_2d, ctx->clips_2d, prev_nb_clips_2d * sizeof(*prev_clips_2d));

    /* Start an independent 2D canvas state. */
    ctx->nb_clips_2d = 0;

    const float parent_w = prev_canvas_2d_width > 0.f ? prev_canvas_2d_width : (float)s->rtt_width;
    const float parent_h = prev_canvas_2d_height > 0.f ? prev_canvas_2d_height : (float)s->rtt_height;
    const float w = o->width > 0 ? (float)o->width : parent_w;
    const float h = o->height > 0 ? (float)o->height : parent_h;
    ctx->canvas_2d_width = w;
    ctx->canvas_2d_height = h;

    ngli_node2d_apply_default_transform(ctx);

    /*
     * Expose this target's resolution during child pre-draw, but keep the
     * enclosing render target selected until this canvas starts drawing.
     */
    uint32_t rtt_width, rtt_height;
    ngli_rtt_get_dimensions(s->rtt_ctx, &rtt_width, &rtt_height);
    const struct ngpu_viewport prev_viewport = ctx->viewport;
    const struct ngpu_scissor prev_scissor = ctx->scissor;
    ctx->viewport = (struct ngpu_viewport){0.f, 0.f, (float)rtt_width, (float)rtt_height};
    ctx->scissor = (struct ngpu_scissor){0, 0, rtt_width, rtt_height};

    for (size_t i = 0; i < o->children.count; i++)
        ngli_node_pre_draw(o->children.data[i]);

    /* Let ngli_rtt_begin() save the enclosing viewport and scissor. */
    ctx->viewport = prev_viewport;
    ctx->scissor = prev_scissor;

    ngli_rtt_begin(s->rtt_ctx);

    struct ngli_mat4 base_projection;
    ngpu_ctx_get_projection_matrix(gpu_ctx, base_projection.m);
    /* Pixel i covers [i, i + 1], as in Skia or ThorVG: a (0, 0, w, h) rect covers the canvas exactly */
    ngli_mat4_orthographic(ctx->projection_2d_matrix.m, 0.f, w, h, 0.f, -1.f, 1.f);
    ngli_mat4_mul(ctx->projection_2d_matrix.m, base_projection.m, ctx->projection_2d_matrix.m);

    /* Draw children */
    for (size_t i = 0; i < o->children.count; i++) {
        ngli_node_draw(o->children.data[i]);
    }

    ngli_rtt_end(s->rtt_ctx);

    /* Restore previous 2D state */
    ctx->transform_2d_matrix = prev_transform_2d;
    ctx->opacity_2d = prev_opacity_2d;
    ctx->projection_2d_matrix = prev_projection_2d;
    ctx->canvas_2d_width = prev_canvas_2d_width;
    ctx->canvas_2d_height = prev_canvas_2d_height;
    memcpy(ctx->clips_2d, prev_clips_2d, prev_nb_clips_2d * sizeof(*prev_clips_2d));
    ctx->nb_clips_2d = prev_nb_clips_2d;
}

static void offscreencanvas2d_draw(struct ngl_node *node)
{
}

static void offscreencanvas2d_release(struct ngl_node *node)
{
    struct offscreencanvas2d_priv *s = node->priv_data;
    ngli_rtt_freep(&s->rtt_ctx);
}

static void offscreencanvas2d_uninit(struct ngl_node *node)
{
}

const struct node_class ngli_offscreencanvas2d_class = {
    .id        = NGL_NODE_OFFSCREENCANVAS2D,
    .name      = "OffscreenCanvas2D",
    .priv_size = sizeof(struct offscreencanvas2d_priv),
    .init      = offscreencanvas2d_init,
    .get_rendertarget_layout = offscreencanvas2d_get_rendertarget_layout,
    .prefetch  = offscreencanvas2d_prefetch,
    .update    = ngli_node_update_children,
    .pre_draw  = offscreencanvas2d_pre_draw,
    .draw      = offscreencanvas2d_draw,
    .release   = offscreencanvas2d_release,
    .uninit    = offscreencanvas2d_uninit,
    .opts_size = sizeof(struct offscreencanvas2d_opts),
    .params    = offscreencanvas2d_params,
    .flags     = NGLI_NODE_FLAG_2D,
    .file      = __FILE__,
};
