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
#include <stdlib.h>
#include <string.h>

#include "math_utils.h"
#include "nopegl/nopegl.h"
#include "path2d_boundary.h"
#include "path2d_stroke.h"
#include "utils/cubic_to_quad.h"

/* Tangents closer than this (sine of the angle) are considered continuous */
#define SMOOTH_JOIN_EPSILON 1e-4f

struct stroker {
    const struct path2d_stroke_params *params;
    struct path2d_stroke_element_darray *dst;

    /* Current contour */
    struct path2d_quad_darray quads;
    struct path2d_point_darray tangents; /* start and end tangent of each curve */
    struct point start;  /* contour start */
    int has_drawing;     /* a drawing verb or a close followed the move */
};

static struct point sub(struct point a, struct point b) { return (struct point){a.x - b.x, a.y - b.y}; }
static struct point scale(struct point a, float s) { return (struct point){a.x * s, a.y * s}; }
static float cross(struct point a, struct point b) { return a.x * b.y - a.y * b.x; }
static float dot(struct point a, struct point b) { return a.x * b.x + a.y * b.y; }
static int equal(struct point a, struct point b) { return a.x == b.x && a.y == b.y; }

static struct point normalize(struct point a)
{
    const float len = sqrtf(dot(a, a));
    return len > 0.f ? scale(a, 1.f / len) : (struct point){0.f, 0.f};
}

static int is_degenerate(const struct path2d_quad *q)
{
    return equal(q->p0, q->p1) && equal(q->p1, q->p2);
}

/* Unit tangents at the ends of a non degenerate curve */
static struct point start_tangent(const struct path2d_quad *q)
{
    return normalize(equal(q->p0, q->p1) ? sub(q->p2, q->p0) : sub(q->p1, q->p0));
}

static struct point end_tangent(const struct path2d_quad *q)
{
    return normalize(equal(q->p1, q->p2) ? sub(q->p2, q->p0) : sub(q->p2, q->p1));
}

static int push_element(struct stroker *s, struct path2d_stroke_element element)
{
    if (ngli_darray_try_push(s->dst, element) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static int push_disk(struct stroker *s, struct point center)
{
    return push_element(s, (struct path2d_stroke_element){.shape = NGLI_PATH2D_STROKE_SHAPE_DISK, .p = {center}});
}

static int is_smooth(struct point ta, struct point tb)
{
    return fabsf(cross(ta, tb)) < SMOOTH_JOIN_EPSILON && dot(ta, tb) > 0.f;
}

/*
 * Join at the vertex v from the curve a to the curve b (indexes in the
 * destination), a ending with the tangent ta, b starting with tb.
 */
static int push_join(struct stroker *s, size_t a, size_t b, struct point v, struct point ta, struct point tb)
{
    if (is_smooth(ta, tb))
        return 0;

    if (s->params->join == NGLI_PATH2D_JOIN_ROUND)
        return push_disk(s, v);

    struct path2d_stroke_element *elements = s->dst->data;

    /* A U-turn has no outer side: the stroke ends at the normal */
    if (fabsf(cross(ta, tb)) < SMOOTH_JOIN_EPSILON) {
        elements[a].flags |= NGLI_PATH2D_STROKE_SOFT_END;
        elements[b].flags |= NGLI_PATH2D_STROKE_SOFT_START;
        return 0;
    }

    /* Miter length over width: 1 / cos(turn / 2) */
    const float miter_ratio = 1.f / sqrtf((1.f + dot(ta, tb)) / 2.f);
    if (s->params->join == NGLI_PATH2D_JOIN_MITER && miter_ratio <= s->params->miter_limit) {
        return push_element(s, (struct path2d_stroke_element){
            .shape = NGLI_PATH2D_STROKE_SHAPE_JOIN,
            .p     = {v},
            .t     = {ta, tb},
        });
    }

    elements[a].flags |= NGLI_PATH2D_STROKE_BEVEL_END;
    elements[a].t[3] = tb;
    elements[b].flags |= NGLI_PATH2D_STROKE_BEVEL_START;
    elements[b].t[2] = ta;
    return 0;
}

/* Cap at the end point e of an open contour, t pointing outward */
static int push_cap(struct stroker *s, struct point e, struct point t)
{
    switch (s->params->cap) {
    case NGLI_PATH2D_CAP_ROUND:
        return push_disk(s, e);
    case NGLI_PATH2D_CAP_SQUARE:
        return push_element(s, (struct path2d_stroke_element){
            .shape = NGLI_PATH2D_STROKE_SHAPE_CAP,
            .p     = {e},
            .t     = {t},
        });
    default:
        return 0;
    }
}

/* Zero-length contour: a dot, square ones axis aligned as SVG specifies */
static int push_dot(struct stroker *s, struct point p)
{
    switch (s->params->cap) {
    case NGLI_PATH2D_CAP_ROUND:
        return push_disk(s, p);
    case NGLI_PATH2D_CAP_SQUARE:
        return push_element(s, (struct path2d_stroke_element){.shape = NGLI_PATH2D_STROKE_SHAPE_SQUARE, .p = {p}});
    default:
        return 0;
    }
}

/* Length of a quadratic curve within a few percent: the mean of its chord and its control polygon */
static float get_quad_length(const struct point *p)
{
    const struct point chord = sub(p[2], p[0]), a = sub(p[1], p[0]), b = sub(p[2], p[1]);
    return (sqrtf(dot(chord, chord)) + sqrtf(dot(a, a)) + sqrtf(dot(b, b))) * .5f;
}

/* The soft edges held by the curves of a contour, passed on across its smooth vertices */
static void set_soft_edges(struct path2d_stroke_element *curves, size_t n)
{
    const struct path2d_stroke_edge none = {.distance = -1.f};
    for (size_t i = 0; i < n; i++) {
        struct path2d_stroke_element *c = &curves[i];
        const struct path2d_stroke_element *prev = i ? &curves[i - 1] : NULL;
        if (c->flags & NGLI_PATH2D_STROKE_SOFT_START) {
            c->edges[0] = (struct path2d_stroke_edge){c->p[0], scale(c->t[0], -1.f), 0.f};
        } else if (prev && is_smooth(prev->t[1], c->t[0]) && prev->edges[0].distance >= 0.f) {
            c->edges[0] = prev->edges[0];
            c->edges[0].distance += get_quad_length(prev->p);
        } else {
            c->edges[0] = none;
        }
    }
    for (size_t i = n; i-- > 0;) {
        struct path2d_stroke_element *c = &curves[i];
        const struct path2d_stroke_element *next = i + 1 < n ? &curves[i + 1] : NULL;
        if (c->flags & NGLI_PATH2D_STROKE_SOFT_END) {
            c->edges[1] = (struct path2d_stroke_edge){c->p[2], c->t[1], 0.f};
        } else if (next && is_smooth(c->t[1], next->t[0]) && next->edges[1].distance >= 0.f) {
            c->edges[1] = next->edges[1];
            c->edges[1].distance += get_quad_length(next->p);
        } else {
            c->edges[1] = none;
        }
    }
}

static int finish_contour(struct stroker *s, int closed)
{
    const struct path2d_quad *quads = s->quads.data;
    const size_t n = s->quads.count;
    int ret;

    if (!s->has_drawing)
        return 0;
    if (!n)
        return push_dot(s, s->start);

    /*
     * Curves meeting at a smooth vertex share the tangent there, so that the
     * normal ending one starts the other exactly.
     */
    struct point *tangents = s->tangents.data;
    for (size_t i = 1; i < n; i++) {
        if (is_smooth(tangents[2 * i - 1], tangents[2 * i]))
            tangents[2 * i] = tangents[2 * i - 1];
    }
    if (closed && n > 1 && is_smooth(tangents[2 * n - 1], tangents[0]))
        tangents[0] = tangents[2 * n - 1];

    const int butt = s->params->cap == NGLI_PATH2D_CAP_BUTT;
    const size_t base = s->dst->count;
    for (size_t i = 0; i < n; i++) {
        uint32_t flags = 0;
        if (!closed && butt && i == 0)
            flags |= NGLI_PATH2D_STROKE_SOFT_START;
        if (!closed && butt && i == n - 1)
            flags |= NGLI_PATH2D_STROKE_SOFT_END;
        ret = push_element(s, (struct path2d_stroke_element){
            .shape = NGLI_PATH2D_STROKE_SHAPE_CURVE,
            .flags = flags,
            .p     = {quads[i].p0, quads[i].p1, quads[i].p2},
            .t     = {tangents[2 * i], tangents[2 * i + 1]},
        });
        if (ret < 0)
            return ret;
    }

    for (size_t i = 1; i < n; i++) {
        ret = push_join(s, base + i - 1, base + i, quads[i].p0, tangents[2 * i - 1], tangents[2 * i]);
        if (ret < 0)
            return ret;
    }

    if (closed && (ret = push_join(s, base + n - 1, base, quads[0].p0, tangents[2 * n - 1], tangents[0])) < 0)
        return ret;

    /* Once the joins flagged their U-turns */
    set_soft_edges(&s->dst->data[base], n);

    if (closed)
        return 0;
    if ((ret = push_cap(s, quads[0].p0, scale(tangents[0], -1.f))) < 0 ||
        (ret = push_cap(s, quads[n - 1].p2, tangents[2 * n - 1])) < 0)
        return ret;
    return 0;
}

/* Curve with its unit end tangents, its own when ts or te is NULL */
static int push_quad(struct stroker *s, struct point p0, struct point p1, struct point p2,
                     const struct point *ts, const struct point *te)
{
    const struct path2d_quad q = {p0, p1, p2};
    if (is_degenerate(&q))
        return 0;
    const struct point tangents[] = {ts ? *ts : start_tangent(&q), te ? *te : end_tangent(&q)};
    if (ngli_darray_try_push(&s->quads, q) < 0 ||
        ngli_darray_try_push(&s->tangents, tangents[0]) < 0 ||
        ngli_darray_try_push(&s->tangents, tangents[1]) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static int push_line(struct stroker *s, struct point p0, struct point p1)
{
    const struct point mid = {(p0.x + p1.x) * .5f, (p0.y + p1.y) * .5f};
    return push_quad(s, p0, mid, p1, NULL, NULL);
}

/*
 * Unit tangent of a cubic at t, from its derivative; return 0 where it
 * vanishes (cusps and coincident control points at the ends).
 */
static int get_cubic_tangent(const struct point *c, double t, struct point *dst)
{
    const double mt = 1.0 - t;
    const double a = 3.0 * mt * mt, b = 6.0 * mt * t, d = 3.0 * t * t;
    const double x = a * ((double)c[1].x - c[0].x) + b * ((double)c[2].x - c[1].x) + d * ((double)c[3].x - c[2].x);
    const double y = a * ((double)c[1].y - c[0].y) + b * ((double)c[2].y - c[1].y) + d * ((double)c[3].y - c[2].y);
    const double len = sqrt(x * x + y * y);
    const double scale = fabs(c[0].x) + fabs(c[0].y) + fabs(c[3].x) + fabs(c[3].y) + 1.0;
    if (len <= 1e-9 * scale)
        return 0;
    *dst = (struct point){(float)(x / len), (float)(y / len)};
    return 1;
}

/*
 * The quadratic approximations of a cubic meet with slightly different
 * tangents: they take the tangents of the cubic, so that the stroke of a
 * smooth cubic stays smooth.
 */
static int push_cubic(struct stroker *s, const struct point *cubic, float tolerance)
{
    struct cubic_converter cvt;
    cubic_converter_to_quadratics(&cvt, cubic, tolerance);
    const struct point *q = cvt.quadratics;
    const int n = cvt.quadratic_count;
    for (int j = 0; j < n; j++) {
        struct point ts, te;
        const int has_ts = get_cubic_tangent(cubic, (double)j / n, &ts);
        const int has_te = get_cubic_tangent(cubic, (double)(j + 1) / n, &te);
        int ret = push_quad(s, q[2 * j], q[2 * j + 1], q[2 * j + 2], has_ts ? &ts : NULL, has_te ? &te : NULL);
        if (ret < 0)
            return ret;
    }
    return 0;
}

static int stroke(struct stroker *s, const struct path2d *path, float tolerance)
{
    const struct point *points = path->points.data;
    struct point cur = {0};
    size_t pi = 0;
    int ret;

    for (size_t i = 0; i < path->verbs.count; i++) {
        const enum path2d_verb verb = path->verbs.data[i];
        switch (verb) {
        case NGLI_PATH2D_VERB_MOVE:
            if ((ret = finish_contour(s, 0)) < 0)
                return ret;
            ngli_darray_clear(&s->quads);
            ngli_darray_clear(&s->tangents);
            s->start = cur = points[pi];
            s->has_drawing = 0;
            pi += 1;
            break;
        case NGLI_PATH2D_VERB_LINE:
            if ((ret = push_line(s, cur, points[pi])) < 0)
                return ret;
            s->has_drawing = 1;
            cur = points[pi];
            pi += 1;
            break;
        case NGLI_PATH2D_VERB_QUAD:
            if ((ret = push_quad(s, cur, points[pi], points[pi + 1], NULL, NULL)) < 0)
                return ret;
            s->has_drawing = 1;
            cur = points[pi + 1];
            pi += 2;
            break;
        case NGLI_PATH2D_VERB_CUBIC: {
            const struct point cubic[4] = {cur, points[pi], points[pi + 1], points[pi + 2]};
            if ((ret = push_cubic(s, cubic, tolerance)) < 0)
                return ret;
            s->has_drawing = 1;
            cur = points[pi + 2];
            pi += 3;
            break;
        }
        case NGLI_PATH2D_VERB_CLOSE:
            if (!equal(cur, s->start) && (ret = push_line(s, cur, s->start)) < 0)
                return ret;
            s->has_drawing = 1;
            if ((ret = finish_contour(s, 1)) < 0)
                return ret;
            ngli_darray_clear(&s->quads);
            ngli_darray_clear(&s->tangents);
            s->has_drawing = 0;
            cur = s->start;
            break;
        }
    }
    return finish_contour(s, 0);
}

int ngli_path2d_stroke(const struct path2d *path, const struct path2d_stroke_params *params,
                       float tolerance, struct path2d_stroke_element_darray *dst)
{
    if (!(params->width > 0.f))
        return 0;

    struct stroker s = {
        .params = params,
        .dst    = dst,
    };
    int ret = stroke(&s, path, tolerance);
    ngli_darray_reset(&s.quads);
    ngli_darray_reset(&s.tangents);
    return ret;
}

/*
 * Regions of the stroke elements, for their union (path2d_boundary.h): the
 * curve bands in pieces whose normals at both ends close them, each piece
 * small enough for its offsets to be quadratic curves within tolerance, and
 * cut where the radius of curvature crosses the half width, where the inner
 * offset turns back. A piece turning tighter than the half width crosses its
 * normals: its contour encloses the area its normals sweep in two lobes of
 * opposite windings, which the nonzero rule of the region both keeps.
 */

#define MAX_OFFSET_DEPTH 10

/* Cosine of the largest turn of a piece of band */
#define MIN_PIECE_TURN_COS 0.866f

struct disk_corner {
    float angle;
    struct point p;
};

NGLI_DECLARE_DARRAY_WITH_NAME(disk_corner_darray, struct disk_corner);

struct regions {
    struct path2d_boundary *dst;
    float hw;
    float tolerance;
    struct disk_corner_darray corners;
};

static struct point add(struct point a, struct point b) { return (struct point){a.x + b.x, a.y + b.y}; }
static struct point left_normal(struct point t) { return (struct point){-t.y, t.x}; }
static struct point mix(struct point a, struct point b, float t) { return add(a, scale(sub(b, a), t)); }

/* The middle of a line the same both ways: the regions it separates share it exactly */
static int add_line(struct regions *s, struct point a, struct point b, int candidate)
{
    const struct point m = {(a.x + b.x) * .5f, (a.y + b.y) * .5f};
    const struct path2d_quad q = {a, m, b};
    return ngli_path2d_boundary_add_curve(s->dst, &q, candidate);
}

/*
 * Arc of the circle of center c from the point a to the point b on it,
 * counterclockwise or not, the whole circle if they are the same
 */
static int add_arc(struct regions *s, struct point c, struct point a, struct point b, int ccw, int candidate)
{
    const float r = s->hw;
    const float a0 = atan2f(a.y - c.y, a.x - c.x);
    float a1 = atan2f(b.y - c.y, b.x - c.x);
    if (ccw) {
        while (a1 <= a0)
            a1 += TAU_F32;
    } else {
        while (a1 >= a0)
            a1 -= TAU_F32;
    }

    /* A quadratic curve departs from an arc of half angle h by about r h^4 / 8 */
    const float max_h = NGLI_MIN(powf(8.f * s->tolerance / r, .25f), PI_F32 / 8.f);
    const int n = NGLI_MAX((int)ceilf(fabsf(a1 - a0) / (2.f * max_h)), 1);
    const float h = (a1 - a0) / (2.f * (float)n);
    const float k = r / cosf(h);
    struct point p = a;
    for (int i = 0; i < n; i++) {
        const float am = a0 + (float)(2 * i + 1) * h;
        const float ae = a0 + (float)(2 * i + 2) * h;
        const struct point end = i == n - 1 ? b : (struct point){c.x + r * cosf(ae), c.y + r * sinf(ae)};
        const struct path2d_quad q = {p, {c.x + k * cosf(am), c.y + k * sinf(am)}, end};
        int ret = ngli_path2d_boundary_add_curve(s->dst, &q, candidate);
        if (ret < 0)
            return ret;
        p = end;
    }
    return 0;
}

static int push_corner(struct regions *s, struct point c, struct point p)
{
    const struct disk_corner corner = {atan2f(p.y - c.y, p.x - c.x), p};
    if (ngli_darray_try_push(&s->corners, corner) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static int cmp_corner(const void *a, const void *b)
{
    const float angle_a = ((const struct disk_corner *)a)->angle;
    const float angle_b = ((const struct disk_corner *)b)->angle;
    return (angle_a > angle_b) - (angle_a < angle_b);
}

/*
 * Disk of center c, its circle split at the corners of the bands ending or
 * starting there, tangent to it: sharing their end points, the cuts of the
 * boundary do not have to find these tangencies
 */
static int add_disk(struct regions *s, const struct path2d_stroke_element *elements, size_t nb_elements,
                    struct point c)
{
    ngli_darray_clear(&s->corners);
    for (size_t i = 0; i < nb_elements; i++) {
        const struct path2d_stroke_element *e = &elements[i];
        if (e->shape != NGLI_PATH2D_STROKE_SHAPE_CURVE)
            continue;
        for (int end = 0; end < 2; end++) {
            if (!equal(e->p[2 * end], c))
                continue;
            const struct point n = scale(left_normal(e->t[end]), s->hw);
            int ret = push_corner(s, c, add(c, n));
            if (ret < 0)
                return ret;
            ret = push_corner(s, c, sub(c, n));
            if (ret < 0)
                return ret;
        }
    }

    if (s->corners.count == 0) {
        int ret = push_corner(s, c, (struct point){c.x + s->hw, c.y});
        if (ret < 0)
            return ret;
    }

    /* Corners of the same angle, apart within rounding, are one */
    struct disk_corner *corners = s->corners.data;
    qsort(corners, s->corners.count, sizeof(*corners), cmp_corner);
    size_t n = 1;
    for (size_t i = 1; i < s->corners.count; i++)
        if (corners[i].angle != corners[n - 1].angle)
            corners[n++] = corners[i];

    for (size_t i = 0; i < n; i++) {
        int ret = add_arc(s, c, corners[i].p, corners[(i + 1) % n].p, 1, 1);
        if (ret < 0)
            return ret;
    }
    return ngli_path2d_boundary_close_region(s->dst, 0);
}

static int add_polygon(struct regions *s, const struct point *p, const int *candidates, int n)
{
    for (int i = 0; i < n; i++) {
        int ret = add_line(s, p[i], p[(i + 1) % n], candidates[i]);
        if (ret < 0)
            return ret;
    }
    return ngli_path2d_boundary_close_region(s->dst, 0);
}

/* Side of the outer normals of a join from the tangent ta to tb: 1 on the left */
static float get_outer_side(struct point ta, struct point tb)
{
    return cross(ta, tb) > 0.f ? -1.f : 1.f;
}

/*
 * Bevel past the end v of a curve of end tangent ta, the next one starting
 * with tb: the disk of the vertex past the normal, cut by the bevel line
 */
static int add_bevel(struct regions *s, struct point v, struct point ta, struct point tb, int bevel_candidate)
{
    const float side = get_outer_side(ta, tb);
    const struct point na = scale(left_normal(ta), side * s->hw);
    const struct point nb = scale(left_normal(tb), side * s->hw);
    const struct point outer_a = add(v, na);
    const struct point outer_b = add(v, nb);
    const struct point inner_a = sub(v, na);
    int ret = add_line(s, v, outer_a, 0);
    if (ret < 0)
        return ret;
    ret = add_line(s, outer_a, outer_b, bevel_candidate);
    if (ret < 0)
        return ret;
    ret = add_arc(s, v, outer_b, inner_a, side < 0.f, 1);
    if (ret < 0)
        return ret;
    ret = add_line(s, inner_a, v, 0);
    if (ret < 0)
        return ret;
    return ngli_path2d_boundary_close_region(s->dst, 0);
}

/* Miter join: the wedge between the outer normals, within the outer edges */
static int add_miter(struct regions *s, const struct path2d_stroke_element *e)
{
    const struct point v = e->p[0];
    const float side = get_outer_side(e->t[0], e->t[1]);
    const struct point na = scale(left_normal(e->t[0]), side);
    const struct point nb = scale(left_normal(e->t[1]), side);
    const struct point tip = add(v, scale(add(na, nb), s->hw / (1.f + dot(na, nb))));
    const struct point p[] = {v, add(v, scale(na, s->hw)), tip, add(v, scale(nb, s->hw))};
    const int candidates[] = {0, 1, 1, 0};
    return add_polygon(s, p, candidates, 4);
}

/* Square cap: the box half a width past the contour end */
static int add_square_cap(struct regions *s, const struct path2d_stroke_element *e)
{
    const struct point t = scale(e->t[0], s->hw);
    const struct point n = left_normal(t);
    const struct point a = add(e->p[0], n);
    const struct point b = sub(e->p[0], n);
    const struct point p[] = {a, add(a, t), add(b, t), b};
    const int candidates[] = {1, 1, 1, 0};
    return add_polygon(s, p, candidates, 4);
}

static int add_square(struct regions *s, struct point c)
{
    const float hw = s->hw;
    const struct point p[] = {{c.x - hw, c.y - hw}, {c.x + hw, c.y - hw}, {c.x + hw, c.y + hw}, {c.x - hw, c.y + hw}};
    const int candidates[] = {1, 1, 1, 1};
    return add_polygon(s, p, candidates, 4);
}

/* Unit tangent of the curve of an element at t, the element ones at the ends */
static struct point get_band_tangent(const struct path2d_stroke_element *e, float t)
{
    if (t == 0.f)
        return e->t[0];
    if (t == 1.f)
        return e->t[1];
    const struct point *p = e->p;
    const struct point d = add(scale(sub(p[1], p[0]), 1.f - t), scale(sub(p[2], p[1]), t));
    const float len = sqrtf(dot(d, d));
    return len > 0.f ? scale(d, 1.f / len) : normalize(sub(p[2], p[0]));
}

/* Point of the curve of an element at t, its end points exactly at the ends */
static struct point get_band_point(const struct path2d_stroke_element *e, float t)
{
    const struct point *p = e->p;
    if (t == 0.f)
        return p[0];
    if (t == 1.f)
        return p[2];
    return mix(mix(p[0], p[1], t), mix(p[1], p[2], t), t);
}

/*
 * Quadratic curve from a to b, the offsets of the band at the parameters ta
 * and tb, tangent to the band directions there
 */
static struct path2d_quad get_offset_quad(struct point a, struct point b, struct point ta, struct point tb)
{
    const float den = cross(ta, tb);
    if (fabsf(den) < 1e-6f)
        return (struct path2d_quad){a, mix(a, b, .5f), b};
    const float u = cross(sub(b, a), tb) / den;
    return (struct path2d_quad){a, add(a, scale(ta, u)), b};
}

/*
 * Distance between the middle of an offset curve and the offset at the middle
 * parameter, across the band of unit normal n there: along it, the curves
 * only differ in parameterization
 */
static float get_offset_error(const struct path2d_quad *q, struct point offset, struct point n)
{
    const struct point m = mix(mix(q->p0, q->p1, .5f), mix(q->p1, q->p2, .5f), .5f);
    return fabsf(dot(sub(m, offset), n));
}

/*
 * Piece [t0, t1] of the band of a curve, with the normals at its ends,
 * candidates on the stroke boundary or not
 */
static int add_band_piece(struct regions *s, const struct path2d_stroke_element *e, float t0, float t1,
                          int start_candidate, int end_candidate, int depth)
{
    const float hw = s->hw;
    const struct point ta = get_band_tangent(e, t0);
    const struct point tb = get_band_tangent(e, t1);
    const struct point pa = get_band_point(e, t0);
    const struct point pb = get_band_point(e, t1);
    const struct point na = scale(left_normal(ta), hw);
    const struct point nb = scale(left_normal(tb), hw);
    const struct path2d_quad left = get_offset_quad(add(pa, na), add(pb, nb), ta, tb);
    const struct path2d_quad right = get_offset_quad(sub(pa, na), sub(pb, nb), ta, tb);

    if (depth < MAX_OFFSET_DEPTH) {
        const float tm = (t0 + t1) / 2.f;
        const struct point pm = get_band_point(e, tm);
        const struct point um = left_normal(get_band_tangent(e, tm));
        const struct point nm = scale(um, hw);
        if (dot(ta, tb) < MIN_PIECE_TURN_COS ||
            get_offset_error(&left, add(pm, nm), um) > s->tolerance ||
            get_offset_error(&right, sub(pm, nm), um) > s->tolerance) {
            int ret = add_band_piece(s, e, t0, tm, start_candidate, 0, depth + 1);
            if (ret < 0)
                return ret;
            return add_band_piece(s, e, tm, t1, 0, end_candidate, depth + 1);
        }
    }

    const struct path2d_quad right_reversed = {right.p2, right.p1, right.p0};
    int ret = ngli_path2d_boundary_add_curve(s->dst, &left, 1);
    if (ret < 0)
        return ret;
    ret = add_line(s, left.p2, right.p2, t1 == 1.f && end_candidate);
    if (ret < 0)
        return ret;
    ret = ngli_path2d_boundary_add_curve(s->dst, &right_reversed, 1);
    if (ret < 0)
        return ret;
    ret = add_line(s, right.p0, left.p0, t0 == 0.f && start_candidate);
    if (ret < 0)
        return ret;
    return ngli_path2d_boundary_close_region(s->dst, 0);
}

/*
 * Parameters in (0, 1) where the radius of curvature of the curve of an
 * element is the half width: with B'(t) = 2 (b + a t), the radius is
 * 2 |b + a t|^3 / |b x a|
 */
static int get_cusps(const struct path2d_stroke_element *e, float hw, float *dst)
{
    const struct point *p = e->p;
    const double bx = (double)p[1].x - p[0].x, by = (double)p[1].y - p[0].y;
    const double ax = (double)p[0].x - 2.0 * p[1].x + p[2].x, ay = (double)p[0].y - 2.0 * p[1].y + p[2].y;
    const double c = fabs(bx * ay - by * ax);
    const double aa = ax * ax + ay * ay;
    if (c == 0.0 || aa == 0.0)
        return 0;
    /* |b + a t|^2 = (hw c / 2)^(2/3) */
    const double m2 = pow(hw * c / 2.0, 2.0 / 3.0);
    const double ab = ax * bx + ay * by;
    const double disc = ab * ab - aa * (bx * bx + by * by - m2);
    if (disc <= 0.0)
        return 0;
    const double d = sqrt(disc);
    const double roots[] = {(-ab - d) / aa, (-ab + d) / aa};
    int n = 0;
    for (int i = 0; i < 2; i++)
        if (roots[i] > 1e-4 && roots[i] < 1.0 - 1e-4)
            dst[n++] = (float)roots[i];
    return n;
}

/* Whether the start of a curve, soft, turns back from the soft end of another curve */
static int is_u_turn_start(const struct path2d_stroke_element *elements, size_t nb_elements,
                           const struct path2d_stroke_element *e)
{
    for (size_t i = 0; i < nb_elements; i++) {
        const struct path2d_stroke_element *o = &elements[i];
        if (o != e && o->shape == NGLI_PATH2D_STROKE_SHAPE_CURVE && (o->flags & NGLI_PATH2D_STROKE_SOFT_END) &&
            equal(o->p[2], e->p[0]) && dot(o->t[1], e->t[0]) < 0.f)
            return 1;
    }
    return 0;
}

static int add_band(struct regions *s, const struct path2d_stroke_element *elements, size_t nb_elements,
                    const struct path2d_stroke_element *e)
{
    /*
     * The normals at the ends bound the stroke at the soft ends only, the
     * joins and caps covering the others, and the soft end of a U-turn
     * bounding it for the soft start
     */
    const int start_candidate = (e->flags & NGLI_PATH2D_STROKE_SOFT_START) && !is_u_turn_start(elements, nb_elements, e);
    const int end_candidate = (e->flags & NGLI_PATH2D_STROKE_SOFT_END) != 0;

    float cuts[4] = {0.f};
    const int nb_cusps = get_cusps(e, s->hw, &cuts[1]);
    cuts[nb_cusps + 1] = 1.f;
    for (int i = 0; i <= nb_cusps; i++) {
        int ret = add_band_piece(s, e, cuts[i], cuts[i + 1], start_candidate, end_candidate, 0);
        if (ret < 0)
            return ret;
    }

    /* The bevel line of a join bounds the stroke once, past the end of the curve before it */
    if (e->flags & NGLI_PATH2D_STROKE_BEVEL_END) {
        int ret = add_bevel(s, e->p[2], e->t[1], e->t[3], 1);
        if (ret < 0)
            return ret;
    }
    if (e->flags & NGLI_PATH2D_STROKE_BEVEL_START) {
        int ret = add_bevel(s, e->p[0], scale(e->t[0], -1.f), scale(e->t[2], -1.f), 0);
        if (ret < 0)
            return ret;
    }
    return 0;
}

int ngli_path2d_stroke_add_regions(const struct path2d_stroke_element *elements, size_t nb_elements, float hw,
                                   float tolerance, struct path2d_boundary *dst)
{
    if (!(hw > 0.f))
        return 0;

    struct regions s = {.dst = dst, .hw = hw, .tolerance = tolerance};
    int ret = 0;
    for (size_t i = 0; i < nb_elements; i++) {
        const struct path2d_stroke_element *e = &elements[i];
        switch (e->shape) {
        case NGLI_PATH2D_STROKE_SHAPE_CURVE:  ret = add_band(&s, elements, nb_elements, e);       break;
        case NGLI_PATH2D_STROKE_SHAPE_DISK:   ret = add_disk(&s, elements, nb_elements, e->p[0]); break;
        case NGLI_PATH2D_STROKE_SHAPE_JOIN:   ret = add_miter(&s, e);                             break;
        case NGLI_PATH2D_STROKE_SHAPE_CAP:    ret = add_square_cap(&s, e);                        break;
        case NGLI_PATH2D_STROKE_SHAPE_SQUARE: ret = add_square(&s, e->p[0]);                      break;
        }
        if (ret < 0)
            break;
    }
    ngli_darray_reset(&s.corners);
    return ret;
}
