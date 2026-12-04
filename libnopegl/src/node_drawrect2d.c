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

#include <math.h>
#include <stddef.h>

#include "aabb.h"
#include "blend_mode.h"
#include "draw2d.h"
#include "internal.h"
#include "log.h"
#include "math_utils.h"
#include "node2d.h"
#include "node_paint.h"
#include "node_stroke2d.h"
#include "node_uniform.h"
#include "libnopeutil/utils.h"

/* GLSL shaders as strings */
#include "drawrect_frag.h"
#include "drawrect_vert.h"

struct drawrect2d_vert_data {
    float margin_uv[2];
    float margin[2];
};

struct drawrect2d_frag_data {
    float corner_radius[2];
    float outline_width;
    int32_t outline_mode;
    float blur;
    float _pad[3];
};

static const struct ngpu_block_field vert_fields[] = {
    {.name = "ngli_margin_uv", .type = NGPU_TYPE_VEC2},
    {.name = "ngli_margin",    .type = NGPU_TYPE_VEC2},
};

static const struct ngpu_block_field frag_fields[] = {
    {.name = "ngli_corner_radius", .type = NGPU_TYPE_VEC2},
    {.name = "ngli_outline_width", .type = NGPU_TYPE_F32},
    {.name = "ngli_outline_mode",  .type = NGPU_TYPE_I32},
    {.name = "ngli_blur",          .type = NGPU_TYPE_F32},
};

struct drawrect2d_opts {
    struct ngl_node *rect_node;
    float rect[4];
    struct ngl_node *fill_node;
    struct ngl_node *stroke_node;
    struct ngl_node *corner_radius_node;
    float corner_radius[2];
    struct ngl_node *blur_node;
    float blur;
    struct ngli_node2d_opts node2d;
    struct ngl_node *clip_rect_node;
    float clip_rect[4];
    struct ngl_node *clip_corner_radius_node;
    float clip_corner_radius[2];
    struct ngl_node *content_zoom_node;
    float content_zoom;
    struct ngl_node *content_translate_node;
    float content_translate[2];
    float content_orientation;
};

struct drawrect2d_priv {
    struct ngli_node2d_info node2d_info;
    float rect[4];
    float corner_radius[2];
    float blur;
    const struct stroke2d_info *stroke;
    struct draw2d draw;
};

static void compute_geometry(struct drawrect2d_priv *s, const float *rect, const float *corner_radius, float blur)
{
    s->rect[0] = rect[0];
    s->rect[1] = rect[1];
    s->rect[2] = NGLI_MAX(rect[2], 0.f);
    s->rect[3] = NGLI_MAX(rect[3], 0.f);

    const float half_w = s->rect[2] / 2.0f;
    const float half_h = s->rect[3] / 2.0f;
    s->node2d_info.aabb = (struct aabb) {
        .center = {s->rect[0] + half_w, s->rect[1] + half_h, 0.0f, 1.0f},
        .extent = {half_w, half_h},
    };

    s->corner_radius[0] = NGLI_MIN(NGLI_MAX(corner_radius[0], 0.f), half_w);
    s->corner_radius[1] = NGLI_MIN(NGLI_MAX(corner_radius[1], 0.f), half_h);
    s->blur = NGLI_MAX(blur, 0.f);
}

static int is_valid_orientation(float angle)
{
    return angle == 0.f ||
           angle ==  90.f || angle ==  180.f || angle ==  270.f ||
           angle == -90.f || angle == -180.f || angle == -270.f;
}

static int update_content_orientation(struct ngl_node *node)
{
    const struct drawrect2d_opts *o = node->opts;
    if (!is_valid_orientation(o->content_orientation)) {
        LOG(ERROR, "content_orientation must be 0, +/-90, +/-180 or +/-270, got %g", o->content_orientation);
        return NGL_ERROR_INVALID_ARG;
    }
    return 0;
}

#define OFFSET(x) offsetof(struct drawrect2d_opts, x)
static const struct node_param drawrect2d_params[] = {
    {
        .key         = "rect",
        .type        = NGLI_PARAM_TYPE_VEC4,
        .offset      = OFFSET(rect_node),
        .flags       = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc        = NGLI_DOCSTRING("rect (x, y, width, height)"),
    },
    {
        .key        = "fill",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(fill_node),
        .node_types = ngli_paint_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("fill paint applied inside the rect"),
    },
    {
        .key        = "stroke",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(stroke_node),
        .node_types = (const uint32_t[]){
            NGL_NODE_STROKE2D,
            NGLI_NODE_NONE,
        },
        .desc       = NGLI_DOCSTRING("optional outline stroke"),
    },
    {
        .key    = "corner_radius",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(corner_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("corner radii in pixels (x, y); set x != y for elliptical corners; "
                                  "set to (width/2, height/2) for a full ellipse/oval"),
    },
    {
        .key    = "blur",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(blur_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("standard deviation in pixels of the Gaussian blurring the edges of the rect and of its "
                                  "stroke, as Skia's normal blur mask filter; 0 for sharp edges"),
    },
    {
        .key    = "translate",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(node2d.translate_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("translation in pixels"),
    },
    {
        .key    = "rotation",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(node2d.rotation_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("rotation angle in degrees"),
    },
    {
        .key       = "scale",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(node2d.scale_node),
        .def_value = {.vec={1.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("scale factors"),
    },
    {
        .key       = "anchor",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(node2d.anchor_node),
        .def_value = {.vec={NAN, NAN}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("anchor/pivot point in pixels (default: center of rect)"),
    },
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(node2d.opacity_node),
        .def_value = {.f32 = 1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("opacity of the rectangle (0 for fully transparent, 1 for fully opaque)"),
    },
    {
        .key       = "visible",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(node2d.visible),
        .def_value = {.i32=1},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("whether the rectangle is visible"),
    },
    {
        .key       = "blend_mode",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(node2d.blend_mode),
        .def_value = {.i32 = NGLI_BLEND_MODE_SRC_OVER},
        .choices   = &ngli_blend_mode_choices,
        .desc      = NGLI_DOCSTRING("define how this node is composited with the current framebuffer"),
    },
    {
        .key    = "clip_rect",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(clip_rect_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("clipping rectangle (x, y, width, height) in pixel coordinates "
                                  "(follows the node's transform); when width or height is 0 "
                                  "clipping is disabled. The clip edge is anti-aliased"),
    },
    {
        .key    = "clip_corner_radius",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(clip_corner_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("corner radii (x, y) of clip_rect in pixels, for rounded clipping; "
                                 "(0, 0) gives sharp corners. Each radius is clamped to half the "
                                 "corresponding clip_rect side"),
    },
    {
        .key       = "content_zoom",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(content_zoom_node),
        .def_value = {.f32 = 1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("zoom factor applied to the fill content (>1 zooms in; "
                                    "for fit scaling mode zoom is ignored)"),
    },
    {
        .key   = "content_translate",
        .type  = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(content_translate_node),
        .flags = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc  = NGLI_DOCSTRING("UV-space translation of the fill content; "
                                "for fit scaling mode the translation is clamped to keep "
                                "the content within the DrawRect2D bounds"),
    },
    {
        .key         = "content_orientation",
        .type        = NGLI_PARAM_TYPE_F32,
        .offset      = OFFSET(content_orientation),
        .flags       = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc        = NGLI_DOCSTRING("rotation angle in degrees applied to the fill content "
                                      "(must be 0, +/-90, +/-180 or +/-270)"),
        .update_func = update_content_orientation,
    },
    {NULL},
};
#undef OFFSET

static int drawrect2d_init(struct ngl_node *node)
{
    struct drawrect2d_priv *s = node->priv_data;
    const struct drawrect2d_opts *o = node->opts;

    ngli_draw2d_init(&s->draw);

    if (!is_valid_orientation(o->content_orientation)) {
        LOG(ERROR, "content_orientation must be 0, +/-90, +/-180 or +/-270, got %g", o->content_orientation);
        return NGL_ERROR_INVALID_ARG;
    }

    const float *rect = ngli_node_get_data_ptr(o->rect_node, o->rect);
    const float *corner_radius = ngli_node_get_data_ptr(o->corner_radius_node, o->corner_radius);
    const float blur = *(const float *)ngli_node_get_data_ptr(o->blur_node, &o->blur);
    compute_geometry(s, rect, corner_radius, blur);

    s->stroke = o->stroke_node ? ngli_stroke2d_get_info(o->stroke_node) : NULL;

    const struct draw2d_params params = {
        .label          = "nopegl/drawrect",
        .topology       = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .vert_base      = drawrect_vert,
        .frag_base      = drawrect_frag,
        .vert_fields    = vert_fields,
        .nb_vert_fields = NGLI_ARRAY_SIZE(vert_fields),
        .vert_data_size = sizeof(struct drawrect2d_vert_data),
        .frag_fields    = frag_fields,
        .nb_frag_fields = NGLI_ARRAY_SIZE(frag_fields),
        .frag_data_size = sizeof(struct drawrect2d_frag_data),
    };
    return ngli_draw2d_craft(&s->draw, node, o->fill_node, o->stroke_node, &params);
}

static int drawrect2d_prepare(struct ngl_node *node,
                              const struct ngpu_rendertarget_layout *rendertarget_layout)
{
    struct drawrect2d_priv *s = node->priv_data;
    const struct drawrect2d_opts *o = node->opts;
    return ngli_draw2d_prepare(&s->draw, rendertarget_layout, o->node2d.blend_mode);
}

static int drawrect2d_update(struct ngl_node *node, double t)
{
    struct drawrect2d_priv *s = node->priv_data;
    const struct drawrect2d_opts *o = node->opts;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    const float *rect = ngli_node_get_data_ptr(o->rect_node, o->rect);
    const float *corner_radius = ngli_node_get_data_ptr(o->corner_radius_node, o->corner_radius);
    const float blur = *(const float *)ngli_node_get_data_ptr(o->blur_node, &o->blur);
    compute_geometry(s, rect, corner_radius, blur);

    return 0;
}

/*
 * Margin added around the rect: the outside part of the stroke, the reach of
 * the blur and the AA fringe, a pixel across each axis
 */
static void get_margin(const struct drawrect2d_priv *s, const struct ngl_ctx *ctx,
                       const struct ngli_mat4 *modelview, float *dst)
{
    float units_per_pixel[2];
    ngli_draw2d_get_units_per_pixel(ctx, modelview, units_per_pixel);
    const float margin = ngli_stroke2d_get_outer_edge(s->stroke) + ceilf(3.f * s->blur);
    dst[0] = margin + units_per_pixel[0];
    dst[1] = margin + units_per_pixel[1];
}

static void drawrect2d_pre_draw(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct drawrect2d_priv *s = node->priv_data;
    const struct drawrect2d_opts *o = node->opts;

    if (!o->node2d.visible) {
        s->node2d_info.screen_aabb = NGLI_AABB_EMPTY;
        return;
    }

    ngli_node_pre_draw_children(node);

    struct ngli_mat4 trs_matrix;
    ngli_node2d_compute_trs(node, trs_matrix.m);

    struct ngli_mat4 modelview_matrix;
    ngli_mat4_mul(modelview_matrix.m, ctx->transform_2d_matrix.m, trs_matrix.m);

    struct ngli_node2d_info *node2d_info = &s->node2d_info;
    node2d_info->transform_matrix = modelview_matrix;

    /* The screen AABB covers the rendered geometry, margin included */
    float margin[2];
    get_margin(s, ctx, &modelview_matrix, margin);
    struct aabb expanded_aabb = node2d_info->aabb;
    expanded_aabb.extent[0] += margin[0];
    expanded_aabb.extent[1] += margin[1];
    node2d_info->screen_aabb = ngli_aabb_apply_transform(&expanded_aabb, modelview_matrix.m);
}

static void drawrect2d_draw(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct drawrect2d_priv *s = node->priv_data;
    const struct drawrect2d_opts *o = node->opts;

    if (!o->node2d.visible) {
        s->node2d_info.screen_aabb = NGLI_AABB_EMPTY;
        return;
    }

    ngli_node_draw_children(node);

    struct ngli_mat4 trs_matrix;
    ngli_node2d_compute_trs(node, trs_matrix.m);

    struct ngli_mat4 modelview_matrix;
    ngli_mat4_mul(modelview_matrix.m, ctx->transform_2d_matrix.m, trs_matrix.m);

    struct ngli_node2d_info *node2d_info = &s->node2d_info;
    node2d_info->transform_matrix = modelview_matrix;
    node2d_info->screen_aabb = ngli_aabb_apply_transform(&node2d_info->aabb, modelview_matrix.m);

    /* Dilate the quad by the margin, keeping the SDF and paint coordinates aligned */
    float margin[2];
    get_margin(s, ctx, &modelview_matrix, margin);
    const struct drawrect2d_vert_data vert_data = {
        .margin_uv = {
            s->rect[2] > 0.f ? margin[0] / s->rect[2] : 0.f,
            s->rect[3] > 0.f ? margin[1] / s->rect[3] : 0.f,
        },
        .margin = {margin[0], margin[1]},
    };

    const struct stroke2d_info *stroke = s->stroke;
    const struct drawrect2d_frag_data frag_data = {
        .corner_radius = {s->corner_radius[0], s->corner_radius[1]},
        .outline_width = ngli_stroke2d_get_width(stroke),
        .outline_mode  = stroke ? stroke->alignment : NGLI_STROKE2D_ALIGNMENT_CENTER,
        .blur          = s->blur,
    };

    const float *scale = ngli_node_get_data_ptr(o->node2d.scale_node, o->node2d.scale);
    const float *content_translate = ngli_node_get_data_ptr(o->content_translate_node, o->content_translate);
    const struct draw2d_state state = {
        .modelview_matrix = &modelview_matrix,
        .paint_rect       = {s->rect[0], s->rect[1], s->rect[2], s->rect[3]},
        .node_scale       = {scale[0], scale[1]},
        .content = {
            .zoom                = *(const float *)ngli_node_get_data_ptr(o->content_zoom_node, &o->content_zoom),
            .translate           = {content_translate[0], content_translate[1]},
            .orientation_quarter = ((int)o->content_orientation / 90) & 3,
        },
        .opacity            = *(const float *)ngli_node_get_data_ptr(o->node2d.opacity_node, &o->node2d.opacity),
        .clip_rect          = ngli_node_get_data_ptr(o->clip_rect_node, o->clip_rect),
        .clip_corner_radius = ngli_node_get_data_ptr(o->clip_corner_radius_node, o->clip_corner_radius),
    };

    int ret = ngli_draw2d_draw(&s->draw, &state, &vert_data, &frag_data, 4, 1);
    if (ret < 0)
        LOG(ERROR, "could not draw %s (%d)", node->label, ret);
}

static void drawrect2d_release(struct ngl_node *node)
{
    struct drawrect2d_priv *s = node->priv_data;
    ngli_draw2d_release(&s->draw);
}

static void drawrect2d_unprepare(struct ngl_node *node)
{
    struct drawrect2d_priv *s = node->priv_data;
    ngli_draw2d_unprepare(&s->draw);
}

static void drawrect2d_uninit(struct ngl_node *node)
{
    struct drawrect2d_priv *s = node->priv_data;
    ngli_draw2d_reset(&s->draw);
}

const struct node_class ngli_drawrect2d_class = {
    .id        = NGL_NODE_DRAWRECT2D,
    .category  = NGLI_NODE_CATEGORY_DRAW,
    .name      = "DrawRect2D",
    .init      = drawrect2d_init,
    .prepare   = drawrect2d_prepare,
    .unprepare = drawrect2d_unprepare,
    .update    = drawrect2d_update,
    .pre_draw  = drawrect2d_pre_draw,
    .draw      = drawrect2d_draw,
    .release   = drawrect2d_release,
    .uninit    = drawrect2d_uninit,
    .opts_size = sizeof(struct drawrect2d_opts),
    .priv_size = sizeof(struct drawrect2d_priv),
    .params    = drawrect2d_params,
    .node2d_offset = offsetof(struct drawrect2d_opts, node2d),
    .flags     = NGLI_NODE_FLAG_2D,
    .file      = __FILE__,
};
