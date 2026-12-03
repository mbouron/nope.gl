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
#include "node_path2d.h"
#include "node_uniform.h"
#include "path2d.h"
#include "path2d_dash.h"
#include "path2d_measure.h"
#include "path2d_trim.h"

const uint32_t ngli_path2d_node_types[] = {
    NGL_NODE_DASHPATH2D,
    NGL_NODE_ELLIPSEPATH2D,
    NGL_NODE_PATH2D,
    NGL_NODE_PATHMORPH2D,
    NGL_NODE_POLYSTARPATH2D,
    NGL_NODE_RECTPATH2D,
    NGL_NODE_TEXTPATH2D,
    NGL_NODE_TRIMPATH2D,
    NGLI_NODE_NONE,
};

static const struct param_choices direction_choices = {
    .name = "path2d_direction",
    .consts = {
        {"cw",  NGLI_PATH2D_DIRECTION_CW,  .desc = NGLI_DOCSTRING("clockwise on screen")},
        {"ccw", NGLI_PATH2D_DIRECTION_CCW, .desc = NGLI_DOCSTRING("counter-clockwise on screen")},
        {NULL},
    },
};

static void path2d_info_reset(struct path2d_info *info)
{
    ngli_path2d_reset(&info->path);
}

/*
 * Path2D: static geometry from SVG path data
 */

struct path2d_opts {
    char *svg;
};

struct path2d_priv {
    struct path2d_info info;
};

/* Parse into a new path, so that invalid data leaves the current one untouched */
static int path2d_parse(struct ngl_node *node)
{
    struct path2d_priv *s = node->priv_data;
    const struct path2d_opts *o = node->opts;

    struct path2d path;
    ngli_path2d_init(&path);
    int ret = ngli_path2d_add_svg(&path, o->svg);
    if (ret < 0) {
        ngli_path2d_reset(&path);
        return ret;
    }
    ngli_path2d_reset(&s->info.path);
    s->info.path = path;
    s->info.version++;
    return 0;
}

static int path2d_init(struct ngl_node *node)
{
    struct path2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return path2d_parse(node);
}

static void path2d_uninit(struct ngl_node *node)
{
    struct path2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
}

#define OFFSET(x) offsetof(struct path2d_opts, x)
static const struct node_param path2d_params[] = {
    {
        .key         = "svg",
        .type        = NGLI_PARAM_TYPE_STR,
        .offset      = OFFSET(svg),
        .def_value   = {.str = ""},
        .flags       = NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .update_func = path2d_parse,
        .desc        = NGLI_DOCSTRING("SVG path data (every command of the SVG 2 path grammar)"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_path2d_class = {
    .id        = NGL_NODE_PATH2D,
    .name      = "Path2D",
    .init      = path2d_init,
    .uninit    = path2d_uninit,
    .opts_size = sizeof(struct path2d_opts),
    .priv_size = sizeof(struct path2d_priv),
    .params    = path2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * Parametric shapes: the geometry is rebuilt when the parameter values, read
 * at update time, differ from the ones it was built from. The value structs
 * have no padding so they compare with memcmp.
 */

static int shape_needs_build(struct path2d_info *info, void *values, const void *new_values, size_t size)
{
    if (info->version && !memcmp(values, new_values, size))
        return 0;
    memcpy(values, new_values, size);
    return 1;
}

static int shape_built(struct path2d_info *info, int ret)
{
    if (ret < 0)
        return ret;
    info->version++;
    return 0;
}

/* Measure of the source path of a node, kept while the source holds the same version */
struct source_measure {
    const struct path2d_info *source;
    uint64_t version;
    struct path2d_measure measure;
};

static int update_source_measure(struct source_measure *s, const struct path2d_info *source)
{
    if (s->source == source && s->version == source->version)
        return 0;
    s->source = NULL;
    ngli_path2d_measure_reset(&s->measure);
    int ret = ngli_path2d_measure_init(&s->measure, &source->path);
    if (ret < 0)
        return ret;
    s->source = source;
    s->version = source->version;
    return 0;
}

/*
 * Source of the parameter values of the path nodes: the nodes as updated in
 * their context, or their animations evaluated at a time, without context
 * (ngl_path2d_get_length())
 */
struct values_src {
    int at_time;
    double t;
};

static const struct values_src updated_values = {0};

static int get_value(const struct values_src *src, struct ngl_node *anim, const void *value, size_t size, void *dst)
{
    if (!src->at_time || !anim) {
        memcpy(dst, ngli_node_get_data_ptr(anim, value), size);
        return 0;
    }
    int ret = ngl_anim_evaluate(anim, dst, src->t);
    if (ret < 0)
        LOG(ERROR, "the parameters of the paths must be values or animations to measure them without a context");
    return ret;
}

/*
 * RectPath2D
 */

struct rectpath2d_opts {
    struct ngl_node *rect_node;
    float rect[4];
    struct ngl_node *corner_radius_node;
    float corner_radius[4];
    int32_t direction;
};

struct rect_values {
    float rect[4];
    float corner_radius[4];
    int32_t direction;
};

struct rectpath2d_priv {
    struct path2d_info info;
    struct rect_values values;
};

static int rectpath2d_init(struct ngl_node *node)
{
    struct rectpath2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return 0;
}

static int get_rect_values(struct ngl_node *node, const struct values_src *src, struct rect_values *dst)
{
    const struct rectpath2d_opts *o = node->opts;
    *dst = (struct rect_values){.direction = o->direction};
    int ret = get_value(src, o->rect_node, o->rect, sizeof(dst->rect), dst->rect);
    if (ret < 0)
        return ret;
    return get_value(src, o->corner_radius_node, o->corner_radius, sizeof(dst->corner_radius), dst->corner_radius);
}

static int build_rect(const struct rect_values *v, struct path2d *dst)
{
    /* Circular corners: (r, r) for each corner */
    const float *r = v->corner_radius;
    const float radii[] = {r[0], r[0], r[1], r[1], r[2], r[2], r[3], r[3]};
    ngli_path2d_clear(dst);
    return ngli_path2d_add_rect(dst, v->rect, radii, (enum path2d_direction)v->direction);
}

static int rectpath2d_update(struct ngl_node *node, double t)
{
    struct rectpath2d_priv *s = node->priv_data;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    struct rect_values values;
    if ((ret = get_rect_values(node, &updated_values, &values)) < 0)
        return ret;
    if (!shape_needs_build(&s->info, &s->values, &values, sizeof(values)))
        return 0;
    return shape_built(&s->info, build_rect(&values, &s->info.path));
}

static void rectpath2d_uninit(struct ngl_node *node)
{
    struct rectpath2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
}

#define OFFSET(x) offsetof(struct rectpath2d_opts, x)
static const struct node_param rectpath2d_params[] = {
    {
        .key    = "rect",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(rect_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("rectangle (x, y, width, height); empty when width or height is not positive"),
    },
    {
        .key    = "corner_radius",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(corner_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("radius of the top-left, top-right, bottom-right and bottom-left corners; "
                                 "radii too large for a side are scaled down together, as in CSS"),
    },
    {
        .key       = "direction",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(direction),
        .def_value = {.i32 = NGLI_PATH2D_DIRECTION_CW},
        .choices   = &direction_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("contour direction, starting at the top-left corner"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_rectpath2d_class = {
    .id        = NGL_NODE_RECTPATH2D,
    .name      = "RectPath2D",
    .init      = rectpath2d_init,
    .update    = rectpath2d_update,
    .uninit    = rectpath2d_uninit,
    .opts_size = sizeof(struct rectpath2d_opts),
    .priv_size = sizeof(struct rectpath2d_priv),
    .params    = rectpath2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * EllipsePath2D
 */

static const struct param_choices arc_mode_choices = {
    .name = "path2d_arc_mode",
    .consts = {
        {"open",  NGLI_PATH2D_ARC_MODE_OPEN,  .desc = NGLI_DOCSTRING("the arc alone")},
        {"chord", NGLI_PATH2D_ARC_MODE_CHORD, .desc = NGLI_DOCSTRING("the arc closed by its chord")},
        {"pie",   NGLI_PATH2D_ARC_MODE_PIE,   .desc = NGLI_DOCSTRING("the arc closed through the center")},
        {NULL},
    },
};

struct ellipsepath2d_opts {
    struct ngl_node *center_node;
    float center[2];
    struct ngl_node *radius_node;
    float radius[2];
    struct ngl_node *start_angle_node;
    float start_angle;
    struct ngl_node *sweep_angle_node;
    float sweep_angle;
    int32_t arc_mode;
};

struct ellipse_values {
    float center[2];
    float radius[2];
    float start_angle;
    float sweep_angle;
    int32_t arc_mode;
};

struct ellipsepath2d_priv {
    struct path2d_info info;
    struct ellipse_values values;
};

static int ellipsepath2d_init(struct ngl_node *node)
{
    struct ellipsepath2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return 0;
}

static int get_ellipse_values(struct ngl_node *node, const struct values_src *src, struct ellipse_values *dst)
{
    const struct ellipsepath2d_opts *o = node->opts;
    *dst = (struct ellipse_values){.arc_mode = o->arc_mode};
    int ret;
    if ((ret = get_value(src, o->center_node, o->center, sizeof(dst->center), dst->center)) < 0 ||
        (ret = get_value(src, o->radius_node, o->radius, sizeof(dst->radius), dst->radius)) < 0 ||
        (ret = get_value(src, o->start_angle_node, &o->start_angle, sizeof(float), &dst->start_angle)) < 0 ||
        (ret = get_value(src, o->sweep_angle_node, &o->sweep_angle, sizeof(float), &dst->sweep_angle)) < 0)
        return ret;
    return 0;
}

static int build_ellipse(const struct ellipse_values *v, struct path2d *dst)
{
    ngli_path2d_clear(dst);
    return ngli_path2d_add_ellipse(dst, v->center, v->radius, v->start_angle, v->sweep_angle,
                                   (enum path2d_arc_mode)v->arc_mode);
}

static int ellipsepath2d_update(struct ngl_node *node, double t)
{
    struct ellipsepath2d_priv *s = node->priv_data;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    struct ellipse_values values;
    if ((ret = get_ellipse_values(node, &updated_values, &values)) < 0)
        return ret;
    if (!shape_needs_build(&s->info, &s->values, &values, sizeof(values)))
        return 0;
    return shape_built(&s->info, build_ellipse(&values, &s->info.path));
}

static void ellipsepath2d_uninit(struct ngl_node *node)
{
    struct ellipsepath2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
}

#define OFFSET(x) offsetof(struct ellipsepath2d_opts, x)
static const struct node_param ellipsepath2d_params[] = {
    {
        .key    = "center",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(center_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("center of the ellipse"),
    },
    {
        .key    = "radius",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("horizontal and vertical radii; empty when one is not positive"),
    },
    {
        .key    = "start_angle",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(start_angle_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("angle of the arc start in degrees, from the positive x-axis, "
                                 "clockwise on screen"),
    },
    {
        .key       = "sweep_angle",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(sweep_angle_node),
        .def_value = {.f32 = 360.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("arc extent in degrees, positive clockwise on screen; "
                                    "360 or more gives the whole ellipse"),
    },
    {
        .key       = "arc_mode",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(arc_mode),
        .def_value = {.i32 = NGLI_PATH2D_ARC_MODE_OPEN},
        .choices   = &arc_mode_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("how a partial arc is closed"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_ellipsepath2d_class = {
    .id        = NGL_NODE_ELLIPSEPATH2D,
    .name      = "EllipsePath2D",
    .init      = ellipsepath2d_init,
    .update    = ellipsepath2d_update,
    .uninit    = ellipsepath2d_uninit,
    .opts_size = sizeof(struct ellipsepath2d_opts),
    .priv_size = sizeof(struct ellipsepath2d_priv),
    .params    = ellipsepath2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * PolystarPath2D
 */

#define MAX_POLYSTAR_POINTS 100000

enum polystar_type {
    POLYSTAR_TYPE_POLYGON,
    POLYSTAR_TYPE_STAR,
};

static const struct param_choices polystar_type_choices = {
    .name = "path2d_polystar_type",
    .consts = {
        {"polygon", POLYSTAR_TYPE_POLYGON, .desc = NGLI_DOCSTRING("regular polygon")},
        {"star",    POLYSTAR_TYPE_STAR,    .desc = NGLI_DOCSTRING("star, alternating outer and inner vertices")},
        {NULL},
    },
};

struct polystarpath2d_opts {
    int32_t type;
    struct ngl_node *center_node;
    float center[2];
    struct ngl_node *points_node;
    float points;
    struct ngl_node *outer_radius_node;
    float outer_radius;
    struct ngl_node *inner_radius_node;
    float inner_radius;
    struct ngl_node *outer_roundness_node;
    float outer_roundness;
    struct ngl_node *inner_roundness_node;
    float inner_roundness;
    struct ngl_node *rotation_node;
    float rotation;
    int32_t direction;
};

struct polystar_values {
    int32_t type;
    float center[2];
    float points;
    float outer_radius;
    float inner_radius;
    float outer_roundness;
    float inner_roundness;
    float rotation;
    int32_t direction;
};

struct polystarpath2d_priv {
    struct path2d_info info;
    struct polystar_values values;
};

static int polystarpath2d_init(struct ngl_node *node)
{
    struct polystarpath2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return 0;
}

static int get_polystar_values(struct ngl_node *node, const struct values_src *src, struct polystar_values *dst)
{
    const struct polystarpath2d_opts *o = node->opts;
    *dst = (struct polystar_values){.type = o->type, .direction = o->direction};
    int ret;
    if ((ret = get_value(src, o->center_node, o->center, sizeof(dst->center), dst->center)) < 0 ||
        (ret = get_value(src, o->points_node, &o->points, sizeof(float), &dst->points)) < 0 ||
        (ret = get_value(src, o->outer_radius_node, &o->outer_radius, sizeof(float), &dst->outer_radius)) < 0 ||
        (ret = get_value(src, o->inner_radius_node, &o->inner_radius, sizeof(float), &dst->inner_radius)) < 0 ||
        (ret = get_value(src, o->outer_roundness_node, &o->outer_roundness, sizeof(float),
                         &dst->outer_roundness)) < 0 ||
        (ret = get_value(src, o->inner_roundness_node, &o->inner_roundness, sizeof(float),
                         &dst->inner_roundness)) < 0 ||
        (ret = get_value(src, o->rotation_node, &o->rotation, sizeof(float), &dst->rotation)) < 0)
        return ret;
    return 0;
}

static int build_polystar(const struct polystar_values *v, struct path2d *dst)
{
    /* Fractional point counts are floored, as in After Effects */
    const float nb_points = floorf(v->points);
    const struct path2d_polystar polystar = {
        .center          = {v->center[0], v->center[1]},
        .star            = v->type == POLYSTAR_TYPE_STAR,
        .direction       = (enum path2d_direction)v->direction,
        .nb_points       = nb_points >= 1.f ? (int32_t)NGLI_MIN(nb_points, MAX_POLYSTAR_POINTS) : 0,
        .outer_radius    = v->outer_radius,
        .inner_radius    = v->inner_radius,
        .outer_roundness = v->outer_roundness,
        .inner_roundness = v->inner_roundness,
        .rotation        = v->rotation,
    };
    ngli_path2d_clear(dst);
    return ngli_path2d_add_polystar(dst, &polystar);
}

static int polystarpath2d_update(struct ngl_node *node, double t)
{
    struct polystarpath2d_priv *s = node->priv_data;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    struct polystar_values values;
    if ((ret = get_polystar_values(node, &updated_values, &values)) < 0)
        return ret;
    if (!shape_needs_build(&s->info, &s->values, &values, sizeof(values)))
        return 0;
    return shape_built(&s->info, build_polystar(&values, &s->info.path));
}

static void polystarpath2d_uninit(struct ngl_node *node)
{
    struct polystarpath2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
}

#define OFFSET(x) offsetof(struct polystarpath2d_opts, x)
static const struct node_param polystarpath2d_params[] = {
    {
        .key       = "type",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(type),
        .def_value = {.i32 = POLYSTAR_TYPE_STAR},
        .choices   = &polystar_type_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("polygon or star"),
    },
    {
        .key    = "center",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(center_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("center of the shape"),
    },
    {
        .key       = "points",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(points_node),
        .def_value = {.f32 = 5.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("number of points (polygon vertices or star tips), floored; "
                                    "empty below 1, at most 100000"),
    },
    {
        .key    = "outer_radius",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(outer_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("distance from the center to the outer vertices"),
    },
    {
        .key    = "inner_radius",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(inner_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("distance from the center to the inner vertices of a star"),
    },
    {
        .key    = "outer_roundness",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(outer_roundness_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("roundness of the outer vertices, 0 for sharp, 1 for "
                                 "the After Effects 100%"),
    },
    {
        .key    = "inner_roundness",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(inner_roundness_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("roundness of the inner vertices of a star"),
    },
    {
        .key    = "rotation",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(rotation_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("rotation in degrees of the first outer vertex from the top, "
                                 "clockwise on screen"),
    },
    {
        .key       = "direction",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(direction),
        .def_value = {.i32 = NGLI_PATH2D_DIRECTION_CW},
        .choices   = &direction_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("contour direction, from the first outer vertex"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_polystarpath2d_class = {
    .id        = NGL_NODE_POLYSTARPATH2D,
    .name      = "PolystarPath2D",
    .init      = polystarpath2d_init,
    .update    = polystarpath2d_update,
    .uninit    = polystarpath2d_uninit,
    .opts_size = sizeof(struct polystarpath2d_opts),
    .priv_size = sizeof(struct polystarpath2d_priv),
    .params    = polystarpath2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * TrimPath2D: a part of the length of a path
 */

struct trimpath2d_opts {
    struct ngl_node *path;
    struct ngl_node *start_node;
    float start;
    struct ngl_node *end_node;
    float end;
    struct ngl_node *offset_node;
    float offset;
    int32_t mode;
};

struct trim_values {
    uint64_t path_version;
    float start;
    float end;
    float offset;
    int32_t mode;
};

struct trimpath2d_priv {
    struct path2d_info info;
    struct trim_values values;
    struct source_measure measure;
};

static const struct param_choices trim_mode_choices = {
    .name = "path2d_trim_mode",
    .consts = {
        {"path",    NGLI_PATH2D_TRIM_MODE_PATH,
                    .desc = NGLI_DOCSTRING("fractions of the length of the whole path, its contours one after the other")},
        {"contour", NGLI_PATH2D_TRIM_MODE_CONTOUR,
                    .desc = NGLI_DOCSTRING("fractions of the length of each contour")},
        {NULL},
    },
};

static int trimpath2d_init(struct ngl_node *node)
{
    struct trimpath2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return 0;
}

static int get_trim_values(struct ngl_node *node, const struct values_src *src, struct trim_values *dst)
{
    const struct trimpath2d_opts *o = node->opts;
    *dst = (struct trim_values){.mode = o->mode};
    int ret;
    if ((ret = get_value(src, o->start_node, &o->start, sizeof(float), &dst->start)) < 0 ||
        (ret = get_value(src, o->end_node, &o->end, sizeof(float), &dst->end)) < 0 ||
        (ret = get_value(src, o->offset_node, &o->offset, sizeof(float), &dst->offset)) < 0)
        return ret;
    return 0;
}

static int trimpath2d_update(struct ngl_node *node, double t)
{
    struct trimpath2d_priv *s = node->priv_data;
    const struct trimpath2d_opts *o = node->opts;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    const struct path2d_info *source = o->path->priv_data;
    struct trim_values values;
    if ((ret = get_trim_values(node, &updated_values, &values)) < 0)
        return ret;
    values.path_version = source->version;
    if (!shape_needs_build(&s->info, &s->values, &values, sizeof(values)))
        return 0;
    if ((ret = update_source_measure(&s->measure, source)) < 0)
        return ret;
    ret = ngli_path2d_trim_measured(&s->info.path, &source->path, &s->measure.measure, values.start, values.end,
                                    values.offset, (enum path2d_trim_mode)values.mode);
    return shape_built(&s->info, ret);
}

static void trimpath2d_uninit(struct ngl_node *node)
{
    struct trimpath2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
    ngli_path2d_measure_reset(&s->measure.measure);
}

#define OFFSET(x) offsetof(struct trimpath2d_opts, x)
static const struct node_param trimpath2d_params[] = {
    {
        .key        = "path",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path),
        .node_types = ngli_path2d_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("path to trim"),
    },
    {
        .key    = "start",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(start_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("start of the part kept, a fraction of the length within [0, 1]"),
    },
    {
        .key       = "end",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(end_node),
        .def_value = {.f32 = 1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("end of the part kept, a fraction of the length within [0, 1]; "
                                    "nothing is kept when it is not after the start"),
    },
    {
        .key    = "offset",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(offset_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("fraction of the length moving the part, which wraps around the end of the "
                                 "length: across the start of a closed contour it stays in one piece"),
    },
    {
        .key       = "mode",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(mode),
        .def_value = {.i32 = NGLI_PATH2D_TRIM_MODE_PATH},
        .choices   = &trim_mode_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("length the fractions refer to"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_trimpath2d_class = {
    .id        = NGL_NODE_TRIMPATH2D,
    .name      = "TrimPath2D",
    .init      = trimpath2d_init,
    .update    = trimpath2d_update,
    .uninit    = trimpath2d_uninit,
    .opts_size = sizeof(struct trimpath2d_opts),
    .priv_size = sizeof(struct trimpath2d_priv),
    .params    = trimpath2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * DashPath2D: a path cut into dashes
 */

struct dashpath2d_opts {
    struct ngl_node *path;
    struct ngli_f64_darray intervals;
    struct ngl_node *offset_node;
    float offset;
};

struct dash_values {
    uint64_t path_version;
    double offset; /* not a float: no padding */
};

struct dashpath2d_priv {
    struct path2d_info info;
    struct dash_values values;
    struct ngli_f64_darray intervals; /* as of the last build */
    struct source_measure measure;
};

static int dashpath2d_init(struct ngl_node *node)
{
    struct dashpath2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return 0;
}

static int dashpath2d_update(struct ngl_node *node, double t)
{
    struct dashpath2d_priv *s = node->priv_data;
    const struct dashpath2d_opts *o = node->opts;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    const struct path2d_info *source = o->path->priv_data;
    float offset;
    if ((ret = get_value(&updated_values, o->offset_node, &o->offset, sizeof(float), &offset)) < 0)
        return ret;
    const struct dash_values values = {.path_version = source->version, .offset = offset};
    const size_t count = o->intervals.count;
    const int same_intervals = count == s->intervals.count &&
                               (!count || !memcmp(o->intervals.data, s->intervals.data, count * sizeof(double)));
    if (!shape_needs_build(&s->info, &s->values, &values, sizeof(values)) && same_intervals)
        return 0;

    ngli_darray_clear(&s->intervals);
    if (ngli_darray_try_reserve(&s->intervals, count) < 0)
        return NGL_ERROR_MEMORY;
    for (size_t i = 0; i < count; i++)
        ngli_darray_push(&s->intervals, o->intervals.data[i]);

    if ((ret = update_source_measure(&s->measure, source)) < 0)
        return ret;
    ret = ngli_path2d_dash_measured(&s->info.path, &source->path, &s->measure.measure, o->intervals.data, count,
                                    offset);
    return shape_built(&s->info, ret);
}

static void dashpath2d_uninit(struct ngl_node *node)
{
    struct dashpath2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
    ngli_darray_reset(&s->intervals);
    ngli_path2d_measure_reset(&s->measure.measure);
}

#define OFFSET(x) offsetof(struct dashpath2d_opts, x)
static const struct node_param dashpath2d_params[] = {
    {
        .key        = "path",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path),
        .node_types = ngli_path2d_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("path to dash"),
    },
    {
        .key    = "intervals",
        .type   = NGLI_PARAM_TYPE_F64LIST,
        .offset = OFFSET(intervals),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("lengths of the dashes and the gaps between them, alternately, in path units; "
                                 "an odd count is repeated to make it even, a dash of no length is a dot and "
                                 "intervals of no total length leave the path undashed"),
    },
    {
        .key    = "offset",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(offset_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("distance into the intervals at the start of each contour, in path units"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_dashpath2d_class = {
    .id        = NGL_NODE_DASHPATH2D,
    .name      = "DashPath2D",
    .init      = dashpath2d_init,
    .update    = dashpath2d_update,
    .uninit    = dashpath2d_uninit,
    .opts_size = sizeof(struct dashpath2d_opts),
    .priv_size = sizeof(struct dashpath2d_priv),
    .params    = dashpath2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * PathMorph2D: the interpolation of two paths
 */

struct pathmorph2d_opts {
    struct ngl_node *path0;
    struct ngl_node *path1;
    struct ngl_node *ratio_node;
    float ratio;
};

struct morph_values {
    uint64_t path0_version;
    uint64_t path1_version;
    double ratio; /* not a float: no padding */
};

struct pathmorph2d_priv {
    struct path2d_info info;
    struct morph_values values;
    int mismatch_logged;
};

/*
 * Paths of different structures do not interpolate: the first one shows until
 * the middle, the second one after
 */
static int build_morph(const struct path2d *path0, const struct path2d *path1, float ratio, struct path2d *dst,
                       int *mismatch_logged)
{
    int ret = ngli_path2d_interpolate(dst, path0, path1, ratio);
    if (ret != NGL_ERROR_INVALID_DATA)
        return ret;
    if (!*mismatch_logged) {
        LOG(WARNING, "PathMorph2D paths of different structures: the first one shows, then the second one");
        *mismatch_logged = 1;
    }
    return ngli_path2d_copy(dst, ratio < .5f ? path0 : path1);
}

static int pathmorph2d_init(struct ngl_node *node)
{
    struct pathmorph2d_priv *s = node->priv_data;
    ngli_path2d_init(&s->info.path);
    return 0;
}

static int pathmorph2d_update(struct ngl_node *node, double t)
{
    struct pathmorph2d_priv *s = node->priv_data;
    const struct pathmorph2d_opts *o = node->opts;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    const struct path2d_info *path0 = o->path0->priv_data;
    const struct path2d_info *path1 = o->path1->priv_data;
    float ratio;
    if ((ret = get_value(&updated_values, o->ratio_node, &o->ratio, sizeof(float), &ratio)) < 0)
        return ret;
    const struct morph_values values = {.path0_version = path0->version, .path1_version = path1->version, .ratio = ratio};
    if (!shape_needs_build(&s->info, &s->values, &values, sizeof(values)))
        return 0;
    return shape_built(&s->info, build_morph(&path0->path, &path1->path, ratio, &s->info.path, &s->mismatch_logged));
}

static void pathmorph2d_uninit(struct ngl_node *node)
{
    struct pathmorph2d_priv *s = node->priv_data;
    path2d_info_reset(&s->info);
}

#define OFFSET(x) offsetof(struct pathmorph2d_opts, x)
static const struct node_param pathmorph2d_params[] = {
    {
        .key        = "path0",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path0),
        .node_types = ngli_path2d_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("path at the ratio 0"),
    },
    {
        .key        = "path1",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path1),
        .node_types = ngli_path2d_node_types,
        .flags      = NGLI_PARAM_FLAG_NON_NULL,
        .desc       = NGLI_DOCSTRING("path at the ratio 1, of the same structure: the same contours, of the same "
                                     "numbers of segments, closed alike; segments of different kinds interpolate "
                                     "as cubics. Paths of different structures do not interpolate: the first one "
                                     "shows until the ratio 0.5, the second one after"),
    },
    {
        .key    = "ratio",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(ratio_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("interpolation ratio, extrapolating beyond [0, 1]"),
    },
    {NULL},
};
#undef OFFSET

const struct node_class ngli_pathmorph2d_class = {
    .id        = NGL_NODE_PATHMORPH2D,
    .name      = "PathMorph2D",
    .init      = pathmorph2d_init,
    .update    = pathmorph2d_update,
    .uninit    = pathmorph2d_uninit,
    .opts_size = sizeof(struct pathmorph2d_opts),
    .priv_size = sizeof(struct pathmorph2d_priv),
    .params    = pathmorph2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * The path of a path node at a time, without context: its parameters, and
 * the ones of the paths it modifies, evaluated at that time
 */
static int build_at(struct ngl_node *node, double t, struct path2d *dst)
{
    const struct values_src src = {.at_time = 1, .t = t};
    int ret;
    switch (node->cls->id) {
    case NGL_NODE_PATH2D: {
        const struct path2d_opts *o = node->opts;
        ngli_path2d_clear(dst);
        return ngli_path2d_add_svg(dst, o->svg);
    }
    case NGL_NODE_RECTPATH2D: {
        struct rect_values values;
        if ((ret = get_rect_values(node, &src, &values)) < 0)
            return ret;
        return build_rect(&values, dst);
    }
    case NGL_NODE_ELLIPSEPATH2D: {
        struct ellipse_values values;
        if ((ret = get_ellipse_values(node, &src, &values)) < 0)
            return ret;
        return build_ellipse(&values, dst);
    }
    case NGL_NODE_POLYSTARPATH2D: {
        struct polystar_values values;
        if ((ret = get_polystar_values(node, &src, &values)) < 0)
            return ret;
        return build_polystar(&values, dst);
    }
    case NGL_NODE_TEXTPATH2D:
        return ngli_textpath2d_build_at(node, t, dst);
    case NGL_NODE_TRIMPATH2D: {
        const struct trimpath2d_opts *o = node->opts;
        struct trim_values values;
        struct path2d source;
        ngli_path2d_init(&source);
        if ((ret = get_trim_values(node, &src, &values)) >= 0 && (ret = build_at(o->path, t, &source)) >= 0)
            ret = ngli_path2d_trim(dst, &source, values.start, values.end, values.offset,
                                   (enum path2d_trim_mode)values.mode);
        ngli_path2d_reset(&source);
        return ret;
    }
    case NGL_NODE_DASHPATH2D: {
        const struct dashpath2d_opts *o = node->opts;
        float offset;
        struct path2d source;
        ngli_path2d_init(&source);
        if ((ret = get_value(&src, o->offset_node, &o->offset, sizeof(float), &offset)) >= 0 &&
            (ret = build_at(o->path, t, &source)) >= 0)
            ret = ngli_path2d_dash(dst, &source, o->intervals.data, o->intervals.count, offset);
        ngli_path2d_reset(&source);
        return ret;
    }
    case NGL_NODE_PATHMORPH2D: {
        const struct pathmorph2d_opts *o = node->opts;
        float ratio;
        struct path2d path0, path1;
        ngli_path2d_init(&path0);
        ngli_path2d_init(&path1);
        int mismatch_logged = 0;
        if ((ret = get_value(&src, o->ratio_node, &o->ratio, sizeof(float), &ratio)) >= 0 &&
            (ret = build_at(o->path0, t, &path0)) >= 0 && (ret = build_at(o->path1, t, &path1)) >= 0)
            ret = build_morph(&path0, &path1, ratio, dst, &mismatch_logged);
        ngli_path2d_reset(&path0);
        ngli_path2d_reset(&path1);
        return ret;
    }
    default:
        return NGL_ERROR_INVALID_ARG;
    }
}

static int is_path_node(const struct ngl_node *node)
{
    for (size_t i = 0; ngli_path2d_node_types[i] != NGLI_NODE_NONE; i++)
        if (node->cls->id == ngli_path2d_node_types[i])
            return 1;
    return 0;
}

/* The measure of the path of a path node at a time, to reset */
static int measure_at(struct ngl_node *node, double t, struct path2d_measure *measure)
{
    *measure = (struct path2d_measure){0};
    if (!node || !is_path_node(node))
        return NGL_ERROR_INVALID_ARG;
    struct path2d path;
    ngli_path2d_init(&path);
    int ret = build_at(node, t, &path);
    if (ret >= 0)
        ret = ngli_path2d_measure_init(measure, &path);
    ngli_path2d_reset(&path);
    return ret;
}

NGL_API int ngl_path2d_get_length(struct ngl_node *node, double t, double *length)
{
    *length = 0.0;
    struct path2d_measure measure;
    int ret = measure_at(node, t, &measure);
    if (ret >= 0)
        *length = measure.length;
    ngli_path2d_measure_reset(&measure);
    return ret;
}

NGL_API int ngl_path2d_get_point(struct ngl_node *node, double t, double distance, float *point, float *tangent)
{
    struct path2d_measure measure;
    int ret = measure_at(node, t, &measure);
    if (ret >= 0) {
        double p[2], d[2];
        if (!ngli_path2d_measure_get_point(&measure, distance, p, d)) {
            ret = NGL_ERROR_INVALID_DATA;
        } else {
            point[0] = (float)p[0];
            point[1] = (float)p[1];
            tangent[0] = (float)d[0];
            tangent[1] = (float)d[1];
        }
    }
    ngli_path2d_measure_reset(&measure);
    return ret;
}
