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
#include <string.h>

#include "aabb.h"
#include "blend_mode.h"
#include "draw2d.h"
#include "internal.h"
#include "log.h"
#include "math_utils.h"
#include "node2d.h"
#include "node_paint.h"
#include "node_path2d.h"
#include "node_stroke2d.h"
#include "node_uniform.h"
#include "path2d.h"
#include "path2d_stroke.h"
#include "resource.h"
#include "slug.h"
#include "libnopeutil/utils.h"

/* GLSL shaders as strings */
#include "drawpath_frag.h"
#include "drawpath_vert.h"

/* Maximum distance between cubics and their quadratic approximations, in local units */
#define CURVE_TOLERANCE 0.01f

enum fill_rule {
    FILL_RULE_NONZERO,
    FILL_RULE_EVENODD,
};

static const struct param_choices fill_rule_choices = {
    .name = "drawpath2d_fill_rule",
    .consts = {
        {"nonzero", FILL_RULE_NONZERO, .desc = NGLI_DOCSTRING("inside where the winding number is not zero")},
        {"evenodd", FILL_RULE_EVENODD, .desc = NGLI_DOCSTRING("inside where the winding number is odd")},
        {NULL},
    },
};

struct drawpath2d_vert_data {
    float bounds[4]; /* x0, y0, x1, y1 */
};

struct drawpath2d_frag_data {
    float fill_band_transform[4];
    float stroke_band_transform[4];
    int32_t fill_glyph[4];
    int32_t stroke_glyph[4];
    int32_t has_fill;
    int32_t fill_visible;
    int32_t has_stroke;
    int32_t fill_rule;
    int32_t supersample;
    int32_t stroke_alignment;
    float stroke_half_width;
    float _pad;
};

static const struct ngpu_block_field vert_fields[] = {
    {.name = "ngli_bounds", .type = NGPU_TYPE_VEC4},
};

static const struct ngpu_block_field frag_fields[] = {
    {.name = "ngli_fill_band_transform",   .type = NGPU_TYPE_VEC4},
    {.name = "ngli_stroke_band_transform", .type = NGPU_TYPE_VEC4},
    {.name = "ngli_fill_glyph",            .type = NGPU_TYPE_IVEC4},
    {.name = "ngli_stroke_glyph",          .type = NGPU_TYPE_IVEC4},
    {.name = "ngli_has_fill",              .type = NGPU_TYPE_I32},
    {.name = "ngli_fill_visible",          .type = NGPU_TYPE_I32},
    {.name = "ngli_has_stroke",            .type = NGPU_TYPE_I32},
    {.name = "ngli_fill_rule",             .type = NGPU_TYPE_I32},
    {.name = "ngli_supersample",           .type = NGPU_TYPE_I32},
    {.name = "ngli_stroke_alignment",      .type = NGPU_TYPE_I32},
    {.name = "ngli_stroke_half_width",     .type = NGPU_TYPE_F32},
};

static const struct ngpu_pgcraft_texture textures[] = {
    {
        .name        = "curve_tex",
        .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
        .stage       = NGPU_PROGRAM_STAGE_FRAG,
        .no_metadata = true,
        .precision   = NGPU_PRECISION_HIGH,
    },
    {
        .name        = "band_tex",
        .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
        .stage       = NGPU_PROGRAM_STAGE_FRAG,
        .no_metadata = true,
        .precision   = NGPU_PRECISION_HIGH,
    },
};

static const struct ngpu_pgcraft_iovar varyings[] = {
    {.name = "ngli_v_local_pos", .type = NGPU_TYPE_VEC2},
};

struct drawpath2d_opts {
    struct ngl_node *path_node;
    struct ngl_node *fill_node;
    struct ngl_node *stroke_node;
    int32_t fill_rule;
    int32_t supersample;
    struct ngl_node *paint_rect_node;
    float paint_rect[4];
    struct ngli_node2d_opts node2d;
    struct ngl_node *clip_rect_node;
    float clip_rect[4];
    struct ngl_node *clip_corner_radius_node;
    float clip_corner_radius[2];
};

/* What the geometry is built from, compared at each update */
/* What the fill curves and the stroke elements are built from: each is rebuilt on its own */
struct fill_key {
    uint64_t path_version;
    int needed;
};

struct stroke_key {
    uint64_t path_version;
    float half_width; /* 0 without stroke */
    enum path2d_cap cap;
    enum path2d_join join;
    float miter_limit;
};

struct drawpath2d_priv {
    struct ngli_node2d_info node2d_info;
    const struct path2d_info *path;
    const struct stroke2d_info *stroke;
    int need_fill_geometry;

    struct fill_key fill_key;
    struct stroke_key stroke_key;
    int built;
    struct path2d_quad_darray quads;
    struct path2d_stroke_element_darray stroke_elements;
    float path_bounds[4]; /* tight bounds of the path, without the stroke */
    int has_geometry;
    struct slug_glyph_data fill_glyph;
    struct slug_glyph_data stroke_glyph;
    int has_fill_glyph;
    int has_stroke_glyph;

    struct slug *slug;
    struct texture_resource *curve_texture;
    struct texture_resource *band_texture;
    struct draw2d draw;
};

#define OFFSET(x) offsetof(struct drawpath2d_opts, x)
static const struct node_param drawpath2d_params[] = {
    {
        .key        = "path",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path_node),
        .node_types = ngli_path2d_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("geometry to draw"),
    },
    {
        .key        = "fill",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(fill_node),
        .node_types = ngli_paint_node_types,
        .desc       = NGLI_DOCSTRING("paint filling the path, its open contours implicitly closed"),
    },
    {
        .key        = "stroke",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(stroke_node),
        .node_types = (const uint32_t[]){
            NGL_NODE_STROKE2D,
            NGLI_NODE_NONE,
        },
        .desc       = NGLI_DOCSTRING("stroke drawn over the fill; inside and outside alignments "
                                     "use the fill area, open contours implicitly closed"),
    },
    {
        .key       = "fill_rule",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(fill_rule),
        .def_value = {.i32 = FILL_RULE_NONZERO},
        .choices   = &fill_rule_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("rule deciding which areas the contours enclose"),
    },
    {
        .key    = "supersample",
        .type   = NGLI_PARAM_TYPE_BOOL,
        .offset = OFFSET(supersample),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("anti-alias the fill with four samples in the pixels near two of its edges, "
                                 "for thin features and small shapes, at a higher rendering cost"),
    },
    {
        .key    = "paint_rect",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(paint_rect_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("rectangle (x, y, width, height) the paints are mapped onto; the path "
                                 "bounds, stroke excluded, when width or height is 0"),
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
        .desc      = NGLI_DOCSTRING("anchor/pivot point in pixels (default: center of the bounds)"),
    },
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(node2d.opacity_node),
        .def_value = {.f32 = 1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("opacity of the path (0 for fully transparent, 1 for fully opaque)"),
    },
    {
        .key       = "visible",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(node2d.visible),
        .def_value = {.i32=1},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("whether the path is visible"),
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
    {NULL},
};
#undef OFFSET

static int drawpath2d_init(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct drawpath2d_priv *s = node->priv_data;
    const struct drawpath2d_opts *o = node->opts;

    ngli_draw2d_init(&s->draw);

    s->path = o->path_node->priv_data;
    s->stroke = o->stroke_node ? ngli_stroke2d_get_info(o->stroke_node) : NULL;
    s->need_fill_geometry = o->fill_node != NULL;

    s->slug = ngli_slug_create(ctx);
    s->curve_texture = ngli_texture_resource_create();
    s->band_texture = ngli_texture_resource_create();
    if (!s->slug || !s->curve_texture || !s->band_texture)
        return NGL_ERROR_MEMORY;
    int ret = ngli_slug_init(s->slug);
    if (ret < 0)
        return ret;

    const struct draw2d_params params = {
        .label          = "nopegl/drawpath",
        .topology       = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .vert_base      = drawpath_vert,
        .frag_base      = drawpath_frag,
        .vert_fields    = vert_fields,
        .nb_vert_fields = NGLI_ARRAY_SIZE(vert_fields),
        .vert_data_size = sizeof(struct drawpath2d_vert_data),
        .frag_fields    = frag_fields,
        .nb_frag_fields = NGLI_ARRAY_SIZE(frag_fields),
        .frag_data_size = sizeof(struct drawpath2d_frag_data),
        .textures       = textures,
        .nb_textures    = NGLI_ARRAY_SIZE(textures),
        .varyings       = varyings,
        .nb_varyings    = NGLI_ARRAY_SIZE(varyings),
    };
    return ngli_draw2d_craft(&s->draw, node, o->fill_node, o->stroke_node, &params);
}

static int drawpath2d_prepare(struct ngl_node *node, const struct ngpu_rendertarget_layout *layout)
{
    struct drawpath2d_priv *s = node->priv_data;
    const struct drawpath2d_opts *o = node->opts;

    int ret = ngli_draw2d_prepare(&s->draw, layout, o->node2d.blend_mode);
    if (ret < 0)
        return ret;

    if ((ret = ngli_draw2d_set_texture_resource(&s->draw, "curve_tex", s->curve_texture)) < 0 ||
        (ret = ngli_draw2d_set_texture_resource(&s->draw, "band_tex", s->band_texture)) < 0)
        return ret;
    return 0;
}

/* Stroke half width, doubled for the inside and outside alignments which keep half of it */
static float get_stroke_half_width(const struct stroke2d_info *stroke)
{
    if (!stroke)
        return 0.f;
    const float width = ngli_stroke2d_get_width(stroke);
    return stroke->alignment == NGLI_STROKE2D_ALIGNMENT_CENTER ? width * .5f : width;
}

static int build_fill(struct drawpath2d_priv *s)
{
    ngli_darray_clear(&s->quads);
    if (!s->fill_key.needed)
        return 0;
    return ngli_path2d_get_fill_quads(&s->path->path, CURVE_TOLERANCE, &s->quads);
}

static int build_stroke(struct drawpath2d_priv *s)
{
    ngli_darray_clear(&s->stroke_elements);
    const struct stroke_key *key = &s->stroke_key;
    if (!(key->half_width > 0.f) || !isfinite(key->half_width))
        return 0;
    const struct path2d_stroke_params params = {
        .width       = 2.f * key->half_width,
        .cap         = key->cap,
        .join        = key->join,
        .miter_limit = key->miter_limit,
    };
    return ngli_path2d_stroke(&s->path->path, &params, CURVE_TOLERANCE, &s->stroke_elements);
}

/* The fill curves and the stroke elements in the slug textures */
static int build_slug(struct drawpath2d_priv *s)
{
    ngli_slug_clear(s->slug);
    s->has_fill_glyph = 0;
    s->has_stroke_glyph = 0;
    /* Non-finite paths are not drawn, as in Skia */
    const float *b = s->path_bounds;
    s->has_geometry = ngli_path2d_get_bounds(&s->path->path, s->path_bounds) &&
                      isfinite(b[0]) && isfinite(b[1]) && isfinite(b[2]) && isfinite(b[3]);
    if (!s->has_geometry)
        return 0;

    int32_t fill_index = -1, stroke_index = -1;
    if (s->quads.count && (fill_index = ngli_slug_add_curves(s->slug, s->quads.data, s->quads.count)) < 0)
        return fill_index;
    if (s->stroke_elements.count &&
        (stroke_index = ngli_slug_add_stroke(s->slug, s->stroke_elements.data, s->stroke_elements.count,
                                             s->stroke_key.half_width)) < 0)
        return stroke_index;
    if (fill_index < 0 && stroke_index < 0)
        return 0;

    int ret = ngli_slug_finalize(s->slug);
    if (ret < 0)
        return ret;
    ngli_texture_resource_set(s->curve_texture, ngli_slug_get_curve_texture(s->slug));
    ngli_texture_resource_set(s->band_texture, ngli_slug_get_band_texture(s->slug));

    if (fill_index >= 0) {
        ngli_slug_get_glyph_data(s->slug, fill_index, &s->fill_glyph);
        s->has_fill_glyph = 1;
    }
    if (stroke_index >= 0) {
        ngli_slug_get_glyph_data(s->slug, stroke_index, &s->stroke_glyph);
        s->has_stroke_glyph = 1;
    }
    return 0;
}

/* Bounds of the drawn geometry: the path, and the stroke elements reach */
static void get_geometry_bounds(const struct drawpath2d_priv *s, float *bounds)
{
    memcpy(bounds, s->path_bounds, sizeof(s->path_bounds));
    if (s->has_stroke_glyph) {
        const float *b = s->stroke_glyph.em_bounds;
        bounds[0] = NGLI_MIN(bounds[0], b[0]);
        bounds[1] = NGLI_MIN(bounds[1], b[1]);
        bounds[2] = NGLI_MAX(bounds[2], b[2]);
        bounds[3] = NGLI_MAX(bounds[3], b[3]);
    }
}

static int drawpath2d_update(struct ngl_node *node, double t)
{
    struct drawpath2d_priv *s = node->priv_data;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    const struct stroke2d_info *stroke = s->stroke;
    const float hw = get_stroke_half_width(stroke);
    const struct fill_key fill_key = {
        .path_version = s->path->version,
        /* The inside and outside strokes keep the half of the stroke within or out of the fill */
        .needed = s->need_fill_geometry || (hw > 0.f && stroke->alignment != NGLI_STROKE2D_ALIGNMENT_CENTER),
    };
    const struct stroke_key stroke_key = {
        .path_version = s->path->version,
        .half_width   = hw,
        .cap          = stroke ? stroke->cap : NGLI_PATH2D_CAP_BUTT,
        .join         = stroke ? stroke->join : NGLI_PATH2D_JOIN_MITER,
        .miter_limit  = stroke ? ngli_stroke2d_get_miter_limit(stroke) : 0.f,
    };
    const int fill_changed = !s->built || memcmp(&fill_key, &s->fill_key, sizeof(fill_key));
    const int stroke_changed = !s->built || memcmp(&stroke_key, &s->stroke_key, sizeof(stroke_key));
    if (fill_changed) {
        s->fill_key = fill_key;
        if ((ret = build_fill(s)) < 0)
            return ret;
    }
    if (stroke_changed) {
        s->stroke_key = stroke_key;
        if ((ret = build_stroke(s)) < 0)
            return ret;
    }
    if (fill_changed || stroke_changed) {
        if ((ret = build_slug(s)) < 0)
            return ret;
        s->built = 1;
    }

    float bounds[4] = {0};
    if (s->has_geometry)
        get_geometry_bounds(s, bounds);
    const float half_w = (bounds[2] - bounds[0]) / 2.f;
    const float half_h = (bounds[3] - bounds[1]) / 2.f;
    s->node2d_info.aabb = (struct aabb) {
        .center = {bounds[0] + half_w, bounds[1] + half_h, 0.f, 1.f},
        .extent = {half_w, half_h},
    };
    return 0;
}

/*
 * Local units per framebuffer pixel, along the direction the transform
 * shrinks the most: the inverse of the smallest singular value of the linear
 * part of the local to framebuffer transform. Return 0 if it is degenerate.
 */
static float get_units_per_pixel(const struct ngl_ctx *ctx, const struct ngli_mat4 *modelview)
{
    const float *p = ctx->projection_2d_matrix.m;
    const float *m = modelview->m;
    const float sx = (float)ctx->viewport.width * .5f;
    const float sy = (float)ctx->viewport.height * .5f;

    /* Columns of the 2x2 linear part of viewport * projection * modelview */
    const float j00 = sx * (p[0] * m[0] + p[4] * m[1]);
    const float j10 = sy * (p[1] * m[0] + p[5] * m[1]);
    const float j01 = sx * (p[0] * m[4] + p[4] * m[5]);
    const float j11 = sy * (p[1] * m[4] + p[5] * m[5]);

    const float sum = j00 * j00 + j10 * j10 + j01 * j01 + j11 * j11;
    const float det = j00 * j11 - j01 * j10;
    const float disc = sqrtf(NGLI_MAX(sum * sum - 4.f * det * det, 0.f));
    const float sigma_min = sqrtf(NGLI_MAX((sum - disc) * .5f, 0.f));
    return sigma_min > 0.f ? 1.f / sigma_min : 0.f;
}

static void compute_modelview(struct ngl_node *node, struct ngli_mat4 *modelview)
{
    struct ngli_mat4 trs_matrix;
    ngli_node2d_compute_trs(node, trs_matrix.m);
    ngli_mat4_mul(modelview->m, node->ctx->transform_2d_matrix.m, trs_matrix.m);
}

/* Geometry bounds and the anti-aliasing fringe, a pixel wide */
static int get_draw_bounds(const struct drawpath2d_priv *s, const struct ngl_ctx *ctx,
                           const struct ngli_mat4 *modelview, float *bounds)
{
    if (!s->has_fill_glyph && !s->has_stroke_glyph)
        return 0;
    const float margin = get_units_per_pixel(ctx, modelview);
    if (!(margin > 0.f))
        return 0;
    get_geometry_bounds(s, bounds);
    bounds[0] -= margin;
    bounds[1] -= margin;
    bounds[2] += margin;
    bounds[3] += margin;
    return 1;
}

static void drawpath2d_pre_draw(struct ngl_node *node)
{
    struct drawpath2d_priv *s = node->priv_data;
    const struct drawpath2d_opts *o = node->opts;
    struct ngli_node2d_info *node2d_info = &s->node2d_info;

    if (!o->node2d.visible) {
        node2d_info->screen_aabb = NGLI_AABB_EMPTY;
        return;
    }

    ngli_node_pre_draw_children(node);

    struct ngli_mat4 modelview;
    compute_modelview(node, &modelview);
    node2d_info->transform_matrix = modelview;

    float b[4];
    if (!get_draw_bounds(s, node->ctx, &modelview, b)) {
        node2d_info->screen_aabb = NGLI_AABB_EMPTY;
        return;
    }
    const struct aabb aabb = {
        .center = {(b[0] + b[2]) / 2.f, (b[1] + b[3]) / 2.f, 0.f, 1.f},
        .extent = {(b[2] - b[0]) / 2.f, (b[3] - b[1]) / 2.f},
    };
    node2d_info->screen_aabb = ngli_aabb_apply_transform(&aabb, modelview.m);
}

static void drawpath2d_draw(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct drawpath2d_priv *s = node->priv_data;
    const struct drawpath2d_opts *o = node->opts;

    if (!o->node2d.visible)
        return;

    ngli_node_draw_children(node);

    struct ngli_mat4 modelview;
    compute_modelview(node, &modelview);

    struct drawpath2d_vert_data vert_data;
    if (!get_draw_bounds(s, ctx, &modelview, vert_data.bounds))
        return;

    const struct stroke2d_info *stroke = s->stroke;
    struct drawpath2d_frag_data frag_data = {
        .has_fill          = s->has_fill_glyph,
        .fill_visible      = o->fill_node != NULL,
        .has_stroke        = s->has_stroke_glyph,
        .fill_rule         = o->fill_rule,
        .supersample       = o->supersample,
        .stroke_alignment  = stroke ? stroke->alignment : NGLI_STROKE2D_ALIGNMENT_CENTER,
        .stroke_half_width = s->stroke_key.half_width,
    };
    if (s->has_fill_glyph) {
        memcpy(frag_data.fill_band_transform, s->fill_glyph.band_transform, sizeof(frag_data.fill_band_transform));
        memcpy(frag_data.fill_glyph, s->fill_glyph.glyph_loc, sizeof(s->fill_glyph.glyph_loc));
        memcpy(frag_data.fill_glyph + 2, s->fill_glyph.band_max, sizeof(s->fill_glyph.band_max));
    }
    if (s->has_stroke_glyph) {
        memcpy(frag_data.stroke_band_transform, s->stroke_glyph.band_transform, sizeof(frag_data.stroke_band_transform));
        memcpy(frag_data.stroke_glyph, s->stroke_glyph.glyph_loc, sizeof(s->stroke_glyph.glyph_loc));
        memcpy(frag_data.stroke_glyph + 2, s->stroke_glyph.band_max, sizeof(s->stroke_glyph.band_max));
    }

    /* Paints map onto paint_rect, or the path bounds; a zero extent maps as 1 unit */
    const float *paint_rect = ngli_node_get_data_ptr(o->paint_rect_node, o->paint_rect);
    float rect[4];
    if (paint_rect[2] != 0.f && paint_rect[3] != 0.f) {
        memcpy(rect, paint_rect, sizeof(rect));
    } else {
        const float *b = s->path_bounds;
        rect[0] = b[0];
        rect[1] = b[1];
        rect[2] = b[2] - b[0];
        rect[3] = b[3] - b[1];
    }
    if (rect[2] == 0.f)
        rect[2] = 1.f;
    if (rect[3] == 0.f)
        rect[3] = 1.f;

    const float *scale = ngli_node_get_data_ptr(o->node2d.scale_node, o->node2d.scale);
    const struct draw2d_state state = {
        .modelview_matrix   = &modelview,
        .paint_rect         = {rect[0], rect[1], rect[2], rect[3]},
        .node_scale         = {scale[0], scale[1]},
        .content            = {.zoom = 1.f},
        .opacity            = *(const float *)ngli_node_get_data_ptr(o->node2d.opacity_node, &o->node2d.opacity),
        .clip_rect          = ngli_node_get_data_ptr(o->clip_rect_node, o->clip_rect),
        .clip_corner_radius = ngli_node_get_data_ptr(o->clip_corner_radius_node, o->clip_corner_radius),
    };

    int ret = ngli_draw2d_draw(&s->draw, &state, &vert_data, &frag_data, 4, 1);
    if (ret < 0)
        LOG(ERROR, "could not draw %s (%d)", node->label, ret);
}

/* The GPU resources go away: the geometry is rebuilt on the next update */
static void drawpath2d_release(struct ngl_node *node)
{
    struct drawpath2d_priv *s = node->priv_data;
    ngli_draw2d_release(&s->draw);
    ngli_texture_resource_set(s->curve_texture, NULL);
    ngli_texture_resource_set(s->band_texture, NULL);
    ngli_slug_release(s->slug);
    s->built = 0;
}

static void drawpath2d_unprepare(struct ngl_node *node)
{
    struct drawpath2d_priv *s = node->priv_data;
    ngli_draw2d_unprepare(&s->draw);
}

static void drawpath2d_uninit(struct ngl_node *node)
{
    struct drawpath2d_priv *s = node->priv_data;
    ngli_draw2d_reset(&s->draw);
    ngli_texture_resource_releasep(&s->curve_texture);
    ngli_texture_resource_releasep(&s->band_texture);
    ngli_slug_freep(&s->slug);
    ngli_darray_reset(&s->quads);
    ngli_darray_reset(&s->stroke_elements);
}

const struct node_class ngli_drawpath2d_class = {
    .id            = NGL_NODE_DRAWPATH2D,
    .category      = NGLI_NODE_CATEGORY_DRAW,
    .name          = "DrawPath2D",
    .init          = drawpath2d_init,
    .prepare       = drawpath2d_prepare,
    .unprepare     = drawpath2d_unprepare,
    .update        = drawpath2d_update,
    .pre_draw      = drawpath2d_pre_draw,
    .draw          = drawpath2d_draw,
    .release       = drawpath2d_release,
    .uninit        = drawpath2d_uninit,
    .opts_size     = sizeof(struct drawpath2d_opts),
    .priv_size     = sizeof(struct drawpath2d_priv),
    .params        = drawpath2d_params,
    .node2d_offset = offsetof(struct drawpath2d_opts, node2d),
    .flags         = NGLI_NODE_FLAG_2D,
    .file          = __FILE__,
};
