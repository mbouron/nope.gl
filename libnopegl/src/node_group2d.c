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

#include "internal.h"
#include "log.h"
#include "node2d.h"
#include "node_path2d.h"
#include "node_uniform.h"
#include "nopegl/nopegl.h"
#include "path2d_measure.h"

struct group2d_opts {
    struct ngli_node_darray children;
    struct ngli_node2d_opts node2d;
    struct ngl_node *clip_rect_node;
    float clip_rect[4];
    struct ngl_node *clip_corner_radius_node;
    float clip_corner_radius[2];
};

struct group2d_priv {
    struct ngli_node2d_info node2d_info;
    int clip_overflow_warned;
    /* PathFollow2D: the children placed along its path, within its transform */
    int has_follow;
    struct ngli_mat4 follow;
};

/* The group transform, and the placement along the path of a PathFollow2D */
static void apply_group_transform(struct ngl_node *node)
{
    const struct group2d_priv *s = node->priv_data;
    ngli_node2d_apply_transform(node);
    if (s->has_follow) {
        struct ngl_ctx *ctx = node->ctx;
        ngli_mat4_mul(ctx->transform_2d_matrix.m, ctx->transform_2d_matrix.m, s->follow.m);
    }
}

/* The parameters of the 2D groups, in the opts struct opts_type, its fields under prefix */
#define OFFSET_(opts_type, field) offsetof(opts_type, field)
#define GROUP2D_PARAMS(opts_type, prefix)                                              \
    {                                                                                  \
        .key       = "children",                                                       \
        .type      = NGLI_PARAM_TYPE_NODELIST,                                         \
        .offset    = OFFSET_(opts_type, prefix children),                              \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                \
        .node_types = NGLI_NODE2D_TYPES_LIST,                                          \
        .desc      = NGLI_DOCSTRING("2D scenes to draw"),                              \
    }, {                                                                               \
        .key       = "translate",                                                      \
        .type      = NGLI_PARAM_TYPE_VEC2,                                             \
        .offset    = OFFSET_(opts_type, prefix node2d.translate_node),                 \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,   \
        .desc      = NGLI_DOCSTRING("translation in pixels"),                          \
    }, {                                                                               \
        .key       = "rotation",                                                       \
        .type      = NGLI_PARAM_TYPE_F32,                                              \
        .offset    = OFFSET_(opts_type, prefix node2d.rotation_node),                  \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,   \
        .desc      = NGLI_DOCSTRING("rotation angle in degrees"),                      \
    }, {                                                                               \
        .key       = "scale",                                                          \
        .type      = NGLI_PARAM_TYPE_VEC2,                                             \
        .offset    = OFFSET_(opts_type, prefix node2d.scale_node),                     \
        .def_value = {.vec={1.f, 1.f}},                                                \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,   \
        .desc      = NGLI_DOCSTRING("scale factors"),                                  \
    }, {                                                                               \
        .key       = "anchor",                                                         \
        .type      = NGLI_PARAM_TYPE_VEC2,                                             \
        .offset    = OFFSET_(opts_type, prefix node2d.anchor_node),                    \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,   \
        .desc      = NGLI_DOCSTRING("anchor/pivot point in pixels"),                   \
    }, {                                                                               \
        .key       = "opacity",                                                        \
        .type      = NGLI_PARAM_TYPE_F32,                                              \
        .offset    = OFFSET_(opts_type, prefix node2d.opacity_node),                   \
        .def_value = {.f32=1.f},                                                       \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,   \
        .desc      = NGLI_DOCSTRING("opacity applied to all children"),                \
    }, {                                                                               \
        .key       = "visible",                                                        \
        .type      = NGLI_PARAM_TYPE_BOOL,                                             \
        .offset    = OFFSET_(opts_type, prefix node2d.visible),                        \
        .def_value = {.i32=1},                                                         \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                \
        .desc      = NGLI_DOCSTRING("whether the group and its children are visible"), \
    }

#define OFFSET(x) offsetof(struct group2d_opts, x)
static const struct node_param group2d_params[] = {
    GROUP2D_PARAMS(struct group2d_opts, ), {
        .key       = "clip_rect",
        .type      = NGLI_PARAM_TYPE_VEC4,
        .offset    = OFFSET(clip_rect_node),
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("clipping rectangle (x, y, width, height) in the group's local "
                                    "pixel coordinates that cascades to all children; it is "
                                    "transformed by the group (so it follows the group's rotation, "
                                    "scale and translation) and intersected with any clip inherited "
                                    "from ancestor groups. When width or height is 0 clipping is "
                                    "disabled. The clip edge is anti-aliased and stays correct under "
                                    "rotation"),
    }, {
        .key       = "clip_corner_radius",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(clip_corner_radius_node),
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("corner radii (x, y) of clip_rect in local pixels, for rounded "
                                    "clipping; (0, 0) gives sharp corners. Each radius is clamped to "
                                    "half the corresponding clip_rect side"),
    },
    {NULL}
};
#undef OFFSET

static int group2d_init(struct ngl_node *node)
{
    return 0;
}

static void group2d_pre_draw(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct group2d_priv *s = node->priv_data;
    const struct group2d_opts *o = node->opts;

    if (!o->node2d.visible) {
        s->node2d_info.screen_aabb = NGLI_AABB_EMPTY;
        return;
    }

    /* Save 2D state and compose the group's transform + opacity */
    const struct ngli_mat4 prev_transform_2d = ctx->transform_2d_matrix;
    const float prev_opacity_2d = ctx->opacity_2d;
    apply_group_transform(node);

    /* Save local transform */
    struct ngli_mat4 local_transform_matrix = ctx->transform_2d_matrix;

    /* Pre-draw children */
    for (size_t i = 0; i < o->children.count; i++)
        ngli_node_pre_draw(o->children.data[i]);

    /* Compute bounding box from children */
    struct ngli_node2d_info *node2d_info = &s->node2d_info;
    node2d_info->screen_aabb = ngli_node_compute_children_bounding_box(o->children.data, o->children.count);
    node2d_info->effect_margin = ngli_node_compute_children_effect_margin(o->children.data, o->children.count);
    node2d_info->transform_matrix = local_transform_matrix;

    /* Restore the previous 2D state */
    ctx->transform_2d_matrix = prev_transform_2d;
    ctx->opacity_2d = prev_opacity_2d;
}

static void group2d_push_clip(struct ngl_node *node)
{
    struct group2d_priv *s = node->priv_data;
    const struct group2d_opts *o = node->opts;
    struct ngl_ctx *ctx = node->ctx;

    const float *rect = ngli_node_get_data_ptr(o->clip_rect_node, o->clip_rect);
    if (rect[2] <= 0.f || rect[3] <= 0.f)
        return;

    const float *corner_radius = ngli_node_get_data_ptr(o->clip_corner_radius_node, o->clip_corner_radius);

    if (ctx->nb_clips_2d >= NGLI_MAX_CLIPS_2D) {
        if (!s->clip_overflow_warned) {
            LOG(WARNING, "too many nested Group2D clip rectangles "
                "(at most %d supported); ignoring this clip", NGLI_MAX_CLIPS_2D);
            s->clip_overflow_warned = 1;
        }
        return;
    }

    const struct ngli_mat4 *trs = &ctx->transform_2d_matrix;

    const size_t k = ctx->nb_clips_2d;
    if (!ngli_node2d_compute_clip(trs, rect, corner_radius, &ctx->clips_2d[k]))
        return;

    ctx->nb_clips_2d++;
}

static void group2d_draw(struct ngl_node *node)
{
    struct group2d_priv *s = node->priv_data;
    const struct group2d_opts *o = node->opts;
    struct ngl_ctx *ctx = node->ctx;

    if (!o->node2d.visible) {
        s->node2d_info.screen_aabb = NGLI_AABB_EMPTY;
        return;
    }

    /* Save 2D state and compose the group's transform + opacity */
    const struct ngli_mat4 prev_transform_2d = ctx->transform_2d_matrix;
    const float prev_opacity_2d = ctx->opacity_2d;
    apply_group_transform(node);

    /* Save local transform */
    struct ngli_mat4 local_transform_matrix = ctx->transform_2d_matrix;

    /* Push clip rectangle */
    const size_t saved_nb_clip = ctx->nb_clips_2d;
    group2d_push_clip(node);

    /* Draw children */
    for (size_t i = 0; i < o->children.count; i++) {
        ngli_node_draw(o->children.data[i]);
    }

    /* Compute union bounding box from children */
    struct ngli_node2d_info *node2d_info = &s->node2d_info;
    node2d_info->screen_aabb = ngli_node_compute_children_bounding_box(o->children.data, o->children.count);
    node2d_info->effect_margin = ngli_node_compute_children_effect_margin(o->children.data, o->children.count);
    node2d_info->transform_matrix = local_transform_matrix;

    /* Pop clip rectangle */
    ctx->nb_clips_2d = saved_nb_clip;

    /* Restore the previous 2D state */
    ctx->transform_2d_matrix = prev_transform_2d;
    ctx->opacity_2d = prev_opacity_2d;
}

static void group2d_uninit(struct ngl_node *node)
{
}

const struct node_class ngli_group2d_class = {
    .id        = NGL_NODE_GROUP2D,
    .name      = "Group2D",
    .priv_size = sizeof(struct group2d_priv),
    .init      = group2d_init,
    .update    = ngli_node_update_children,
    .pre_draw  = group2d_pre_draw,
    .draw      = group2d_draw,
    .uninit    = group2d_uninit,
    .opts_size = sizeof(struct group2d_opts),
    .params    = group2d_params,
    .flags     = NGLI_NODE_FLAG_2D,
    .node2d_offset = offsetof(struct group2d_opts, node2d),
    .file      = __FILE__,
};

/*
 * Clip2D clips its children to a transformed, rounded rectangle, which cascades
 * to nested clips: the rectangle clipping of a Group2D, as a container of its
 * own.
 */
const struct node_class ngli_clip2d_class = {
    .id        = NGL_NODE_CLIP2D,
    .name      = "Clip2D",
    .priv_size = sizeof(struct group2d_priv),
    .init      = group2d_init,
    .update    = ngli_node_update_children,
    .pre_draw  = group2d_pre_draw,
    .draw      = group2d_draw,
    .uninit    = group2d_uninit,
    .opts_size = sizeof(struct group2d_opts),
    .params    = group2d_params,
    .flags     = NGLI_NODE_FLAG_2D,
    .node2d_offset = offsetof(struct group2d_opts, node2d),
    .file      = __FILE__,
};

/*
 * PathFollow2D: a group whose children are placed at a point along a path,
 * oriented along it or not
 */

struct pathfollow2d_opts {
    struct group2d_opts group;
    struct ngl_node *path;
    struct ngl_node *position_node;
    float position;
    int32_t orient;
};

struct pathfollow2d_priv {
    struct group2d_priv group;
    struct path2d_measure measure;
    uint64_t measured_version;
    int measured;
};

NGLI_STATIC_ASSERT(offsetof(struct pathfollow2d_priv, group) == 0, "group2d_priv must be first in pathfollow2d_priv");

#define OFFSET(x) offsetof(struct pathfollow2d_opts, x)
static const struct node_param pathfollow2d_params[] = {
    GROUP2D_PARAMS(struct pathfollow2d_opts, group.), {
        .key        = "path",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path),
        .node_types = ngli_path2d_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("path to follow, in the local space of the group"),
    }, {
        .key    = "position",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(position_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("position of the origin of the children along the path, a fraction of its length "
                                 "within [0, 1]; the contours one after the other"),
    }, {
        .key    = "orient",
        .type   = NGLI_PARAM_TYPE_BOOL,
        .offset = OFFSET(orient),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("turn the x axis of the children along the direction of the path"),
    },
    {NULL}
};
#undef OFFSET

static int pathfollow2d_update(struct ngl_node *node, double t)
{
    struct pathfollow2d_priv *s = node->priv_data;
    const struct pathfollow2d_opts *o = node->opts;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    /* The path is measured once per version */
    const struct path2d_info *path = o->path->priv_data;
    if (!s->measured || s->measured_version != path->version) {
        ngli_path2d_measure_reset(&s->measure);
        if ((ret = ngli_path2d_measure_init(&s->measure, &path->path)) < 0)
            return ret;
        s->measured_version = path->version;
        s->measured = 1;
    }

    /* Without length, the children stay in place */
    const float position = *(const float *)ngli_node_get_data_ptr(o->position_node, &o->position);
    const double distance = NGLI_CLAMP(position, 0.f, 1.f) * s->measure.length;
    double point[2], tangent[2];
    s->group.has_follow = ngli_path2d_measure_get_point(&s->measure, distance, point, tangent);
    if (!s->group.has_follow)
        return 0;

    ngli_mat4_translate(s->group.follow.m, (float)point[0], (float)point[1], 0.f);
    if (o->orient) {
        struct ngli_mat4 rotation;
        float z_axis[3] = {0.f, 0.f, 1.f};
        ngli_mat4_rotate(rotation.m, (float)atan2(tangent[1], tangent[0]), z_axis, NULL);
        ngli_mat4_mul(s->group.follow.m, s->group.follow.m, rotation.m);
    }
    return 0;
}

static void pathfollow2d_uninit(struct ngl_node *node)
{
    struct pathfollow2d_priv *s = node->priv_data;
    ngli_path2d_measure_reset(&s->measure);
}

const struct node_class ngli_pathfollow2d_class = {
    .id        = NGL_NODE_PATHFOLLOW2D,
    .name      = "PathFollow2D",
    .priv_size = sizeof(struct pathfollow2d_priv),
    .init      = group2d_init,
    .update    = pathfollow2d_update,
    .pre_draw  = group2d_pre_draw,
    .draw      = group2d_draw,
    .uninit    = pathfollow2d_uninit,
    .opts_size = sizeof(struct pathfollow2d_opts),
    .params    = pathfollow2d_params,
    .flags     = NGLI_NODE_FLAG_2D,
    .node2d_offset = offsetof(struct pathfollow2d_opts, group.node2d),
    .file      = __FILE__,
};
