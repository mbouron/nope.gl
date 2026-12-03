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

#include <float.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>

#include "nopegl/nopegl.h"
#include "path2d_boundary.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

/*
 * The crossings of two curves are found by subdividing them while their
 * bounds overlap, down to the tolerance: up to MAX_DEPTH times, and stopping
 * past MAX_LEAVES leaves for a pair of curves, which only long contacts
 * reach (coincident curves). The parts are computed in double precision,
 * for the curves touching without crossing.
 */
#define MAX_DEPTH 24
#define MAX_LEAVES 1024

/* Distance in parameter below which cuts merge, and under which they fall on the ends */
#define MIN_PART 1e-4

/*
 * Distance in tolerances of the points testing the sides of the parts of
 * curves: well below the tolerance, for the parts nearly coincident with
 * others, such as the offsets past their crossing at a slight turn
 */
#define SIDE_OFFSET 0.1

NGLI_DECLARE_DARRAY_WITH_NAME(f64_darray, double);

struct dpoint {
    double x, y;
};

struct dquad {
    struct dpoint p0, p1, p2;
};

struct candidate {
    const struct path2d_quad *curve;
    float bounds[4];
    struct f64_darray cuts; /* parameters of its crossings */
};

/* Part [t0, t1] of a candidate curve on the boundary, the shape on one side */
struct part {
    const struct path2d_quad *curve;
    double t0, t1;
    double bounds[4];
    int side;
    int kept;
};

NGLI_DECLARE_DARRAY_WITH_NAME(part_darray, struct part);

struct boundary {
    const struct path2d_boundary *s;
    enum path2d_boundary_op op;
    double tolerance;
    struct candidate *candidates;
    size_t nb_candidates;
    size_t nb_leaves;
    struct part_darray parts;
};

void ngli_path2d_boundary_clear(struct path2d_boundary *s)
{
    ngli_darray_clear(&s->curves);
    ngli_darray_clear(&s->candidates);
    ngli_darray_clear(&s->regions);
    s->region_start = 0;
}

void ngli_path2d_boundary_reset(struct path2d_boundary *s)
{
    ngli_darray_reset(&s->curves);
    ngli_darray_reset(&s->candidates);
    ngli_darray_reset(&s->regions);
    s->region_start = 0;
}

int ngli_path2d_boundary_add_curve(struct path2d_boundary *s, const struct path2d_quad *curve, int candidate)
{
    if (ngli_darray_try_push(&s->curves, *curve) < 0 ||
        ngli_darray_try_push(&s->candidates, (uint8_t)(candidate != 0)) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static void get_bounds(const struct path2d_quad *q, float *b)
{
    b[0] = NGLI_MIN(NGLI_MIN(q->p0.x, q->p1.x), q->p2.x);
    b[1] = NGLI_MIN(NGLI_MIN(q->p0.y, q->p1.y), q->p2.y);
    b[2] = NGLI_MAX(NGLI_MAX(q->p0.x, q->p1.x), q->p2.x);
    b[3] = NGLI_MAX(NGLI_MAX(q->p0.y, q->p1.y), q->p2.y);
}

static void add_bounds(float *dst, const float *b)
{
    dst[0] = NGLI_MIN(dst[0], b[0]);
    dst[1] = NGLI_MIN(dst[1], b[1]);
    dst[2] = NGLI_MAX(dst[2], b[2]);
    dst[3] = NGLI_MAX(dst[3], b[3]);
}

int ngli_path2d_boundary_close_region(struct path2d_boundary *s, int set)
{
    ngli_assert(set == 0 || set == 1);
    const size_t start = s->region_start;
    const size_t count = s->curves.count - start;
    if (!count)
        return 0;
    struct path2d_boundary_region region = {
        .start  = start,
        .count  = count,
        .set    = set,
        .bounds = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX},
    };
    for (size_t i = start; i < s->curves.count; i++) {
        float b[4];
        get_bounds(&s->curves.data[i], b);
        add_bounds(region.bounds, b);
    }
    if (ngli_darray_try_push(&s->regions, region) < 0)
        return NGL_ERROR_MEMORY;
    s->region_start = s->curves.count;
    return 0;
}

int ngli_path2d_boundary_add_region(struct path2d_boundary *s, const struct path2d_quad *curves, size_t nb_curves,
                                    int set)
{
    for (size_t i = 0; i < nb_curves; i++) {
        int ret = ngli_path2d_boundary_add_curve(s, &curves[i], 1);
        if (ret < 0)
            return ret;
    }
    return ngli_path2d_boundary_close_region(s, set);
}

/* Point of parameters (u, v) of the blossom of a curve: B(t) for u = v = t */
static struct dpoint get_blossom(const struct path2d_quad *q, double u, double v)
{
    const double w0 = (1.0 - u) * (1.0 - v);
    const double w1 = (1.0 - u) * v + u * (1.0 - v);
    const double w2 = u * v;
    return (struct dpoint){
        w0 * q->p0.x + w1 * q->p1.x + w2 * q->p2.x,
        w0 * q->p0.y + w1 * q->p1.y + w2 * q->p2.y,
    };
}

static struct dquad get_dpart(const struct path2d_quad *q, double t0, double t1)
{
    return (struct dquad){get_blossom(q, t0, t0), get_blossom(q, t0, t1), get_blossom(q, t1, t1)};
}

/* The part [t0, t1] of a curve, the curve itself whole */
static struct path2d_quad get_part(const struct path2d_quad *q, double t0, double t1)
{
    if (t0 == 0.0 && t1 == 1.0)
        return *q;
    const struct dquad d = get_dpart(q, t0, t1);
    return (struct path2d_quad){
        {(float)d.p0.x, (float)d.p0.y},
        {(float)d.p1.x, (float)d.p1.y},
        {(float)d.p2.x, (float)d.p2.y},
    };
}

static void get_dbounds(const struct dquad *q, double *b)
{
    b[0] = NGLI_MIN(NGLI_MIN(q->p0.x, q->p1.x), q->p2.x);
    b[1] = NGLI_MIN(NGLI_MIN(q->p0.y, q->p1.y), q->p2.y);
    b[2] = NGLI_MAX(NGLI_MAX(q->p0.x, q->p1.x), q->p2.x);
    b[3] = NGLI_MAX(NGLI_MAX(q->p0.y, q->p1.y), q->p2.y);
}

/*
 * Winding number of the curves around p: their crossings of the horizontal
 * ray from p toward +x, with the eligible roots of Slug's coverage
 * (CalcRootCode() and SolveCurveRoots() in slug.glsl)
 */
static int get_winding(const struct path2d_quad *curves, size_t nb_curves, struct dpoint p)
{
    int winding = 0;
    for (size_t i = 0; i < nb_curves; i++) {
        const struct path2d_quad *c = &curves[i];
        const double y0 = c->p0.y - p.y;
        const double y1 = c->p1.y - p.y;
        const double y2 = c->p2.y - p.y;
        const uint32_t shift = (uint32_t)(signbit(y0) != 0) | (uint32_t)(signbit(y1) != 0) << 1 |
                               (uint32_t)(signbit(y2) != 0) << 2;
        const uint32_t code = (0x2E74U >> shift) & 0x0101U;
        if (!code)
            continue;

        /*
         * Roots of a t^2 - 2 b t + y0, the one suffering from cancellation as
         * y0 / (b +- d), exactly: unlike the shader, which takes the curves
         * nearly straight along y for straight, as the tests of the sides of
         * the curves are much finer than a pixel. A curve reaching toward the
         * ray without crossing it has the double root of its extremum, its
         * crossings cancelling out.
         */
        const double a = y0 - 2.0 * y1 + y2;
        const double b = y0 - y1;
        const double disc = b * b - a * y0;
        double t1, t2;
        if (a == 0.0) {
            t1 = t2 = y0 * 0.5 / b;
        } else if (disc <= 0.0) {
            t1 = t2 = b / a;
        } else {
            const double d = sqrt(disc);
            const double q = b >= 0.0 ? b + d : b - d;
            const double r = y0 / q;
            t1 = b >= 0.0 ? r : q / a;
            t2 = b >= 0.0 ? q / a : r;
        }
        const double ax = (double)c->p0.x - 2.0 * c->p1.x + c->p2.x;
        const double bx = (double)c->p0.x - c->p1.x;
        const double x1 = (ax * t1 - 2.0 * bx) * t1 + c->p0.x;
        const double x2 = (ax * t2 - 2.0 * bx) * t2 + c->p0.x;
        if ((code & 1U) && x1 > p.x)
            winding++;
        if (code > 1U && x2 > p.x)
            winding--;
    }
    return winding;
}

/* Whether p is in the shape */
static int is_inside(const struct boundary *b, struct dpoint p)
{
    const struct path2d_boundary *s = b->s;
    int inside[2] = {0};
    for (size_t i = 0; i < s->regions.count; i++) {
        const struct path2d_boundary_region *r = &s->regions.data[i];
        /* Past these bounds, the ray from p crosses none of the curves */
        if (inside[r->set] || p.y < r->bounds[1] || p.y > r->bounds[3] || p.x > r->bounds[2])
            continue;
        if (get_winding(&s->curves.data[r->start], r->count, p))
            inside[r->set] = 1;
    }
    switch (b->op) {
    case NGLI_PATH2D_BOUNDARY_OP_INTERSECT: return inside[0] && inside[1];
    case NGLI_PATH2D_BOUNDARY_OP_SUBTRACT:  return inside[0] && !inside[1];
    default:                                return inside[0];
    }
}

static int is_near(struct dpoint p, struct point q, double tol)
{
    return fabs(p.x - q.x) <= tol && fabs(p.y - q.y) <= tol;
}

/* Whether p is within a few tolerances of an end of a curve */
static int is_near_end(const struct path2d_quad *c, struct dpoint p, double tol)
{
    return is_near(p, c->p0, 4.0 * tol) || is_near(p, c->p2, 4.0 * tol);
}

static double cross(struct dpoint a, struct dpoint b)
{
    return a.x * b.y - a.y * b.x;
}

static struct dpoint sub(struct dpoint a, struct dpoint b)
{
    return (struct dpoint){a.x - b.x, a.y - b.y};
}

/*
 * Where the chords of two parts of curves cross, in parameters along them:
 * curves touching without crossing are not cut
 */
static int get_crossing(const struct dquad *a, const struct dquad *b, double *u, double *v)
{
    const struct dpoint da = sub(a->p2, a->p0);
    const struct dpoint db = sub(b->p2, b->p0);
    const struct dpoint d = sub(b->p0, a->p0);
    const double den = cross(da, db);
    if (den == 0.0)
        return 0;
    *u = cross(d, db) / den;
    *v = cross(d, da) / den;
    return *u >= 0.0 && *u < 1.0 && *v >= 0.0 && *v < 1.0;
}

/* Cut the curves a and b where their parts [a0, a1] and [b0, b1] cross */
static void find_crossings(struct boundary *s, struct candidate *a, double a0, double a1,
                           struct candidate *b, double b0, double b1, int depth)
{
    if (s->nb_leaves >= MAX_LEAVES)
        return;
    const struct dquad pa = get_dpart(a->curve, a0, a1);
    const struct dquad pb = get_dpart(b->curve, b0, b1);
    double ba[4], bb[4];
    get_dbounds(&pa, ba);
    get_dbounds(&pb, bb);
    const double tol = s->tolerance;
    if (ba[0] > bb[2] + tol || bb[0] > ba[2] + tol || ba[1] > bb[3] + tol || bb[1] > ba[3] + tol)
        return;

    const int split_a = NGLI_MAX(ba[2] - ba[0], ba[3] - ba[1]) > tol;
    const int split_b = NGLI_MAX(bb[2] - bb[0], bb[3] - bb[1]) > tol;
    if ((!split_a && !split_b) || depth == MAX_DEPTH) {
        s->nb_leaves++;
        /* Where both curves end, nothing to cut */
        if (is_near_end(a->curve, pa.p0, tol) && is_near_end(b->curve, pb.p0, tol))
            return;
        double u, v;
        if (!get_crossing(&pa, &pb, &u, &v))
            return;
        ngli_darray_push(&a->cuts, a0 + (a1 - a0) * u);
        ngli_darray_push(&b->cuts, b0 + (b1 - b0) * v);
        return;
    }

    const double am = (a0 + a1) / 2.0;
    const double bm = (b0 + b1) / 2.0;
    const double ta[2][2] = {{a0, split_a ? am : a1}, {am, a1}};
    const double tb[2][2] = {{b0, split_b ? bm : b1}, {bm, b1}};
    for (int i = 0; i < (split_a ? 2 : 1); i++)
        for (int j = 0; j < (split_b ? 2 : 1); j++)
            find_crossings(s, a, ta[i][0], ta[i][1], b, tb[j][0], tb[j][1], depth + 1);
}

/* Parameter of the part [t0, t1] of a curve passing within the tolerance of p, negative if none */
static double find_point(const struct boundary *s, const struct path2d_quad *c, struct dpoint p, double t0, double t1,
                         int depth)
{
    const struct dquad part = get_dpart(c, t0, t1);
    double b[4];
    get_dbounds(&part, b);
    const double tol = s->tolerance;
    if (p.x < b[0] - tol || p.x > b[2] + tol || p.y < b[1] - tol || p.y > b[3] + tol)
        return -1.0;
    if (NGLI_MAX(b[2] - b[0], b[3] - b[1]) <= tol || depth == MAX_DEPTH)
        return (t0 + t1) / 2.0;
    const double tm = (t0 + t1) / 2.0;
    const double t = find_point(s, c, p, t0, tm, depth + 1);
    if (t >= 0.0)
        return t;
    return find_point(s, c, p, tm, t1, depth + 1);
}

/* Parameter of the point of a curve nearest to p, refined from t with Newton's method */
static double refine_point(const struct path2d_quad *c, struct dpoint p, double t)
{
    const struct dpoint a = {(double)c->p0.x - 2.0 * c->p1.x + c->p2.x, (double)c->p0.y - 2.0 * c->p1.y + c->p2.y};
    const struct dpoint b = {(double)c->p1.x - c->p0.x, (double)c->p1.y - c->p0.y};
    for (int i = 0; i < 4; i++) {
        const struct dpoint q = get_blossom(c, t, t);
        const struct dpoint d = {2.0 * (b.x + a.x * t), 2.0 * (b.y + a.y * t)};
        const struct dpoint e = {q.x - p.x, q.y - p.y};
        const double f = e.x * d.x + e.y * d.y;
        const double df = d.x * d.x + d.y * d.y + 2.0 * (e.x * a.x + e.y * a.y);
        if (df <= 0.0)
            break;
        t = NGLI_CLAMP(t - f / df, 0.0, 1.0);
    }
    return t;
}

/*
 * Cut the curve a where an end of the curve b lies on it: where a region
 * boundary leaves a curve for a seam, which is not a candidate, the curves
 * meeting there may only touch
 */
static void find_junctions(struct boundary *s, struct candidate *a, const struct candidate *b)
{
    const struct point ends[] = {b->curve->p0, b->curve->p2};
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(ends); i++) {
        const struct dpoint p = {ends[i].x, ends[i].y};
        if (is_near_end(a->curve, p, s->tolerance))
            continue;
        const double t = find_point(s, a->curve, p, 0.0, 1.0, 0);
        if (t >= 0.0)
            ngli_darray_push(&a->cuts, refine_point(a->curve, p, t));
    }
}

static int cmp_f64(const void *a, const void *b)
{
    const double x = *(const double *)a;
    const double y = *(const double *)b;
    return (x > y) - (x < y);
}

static int cmp_candidate_x(const void *a, const void *b)
{
    const struct candidate *x = a;
    const struct candidate *y = b;
    return (x->bounds[0] > y->bounds[0]) - (x->bounds[0] < y->bounds[0]);
}

/*
 * Side of the shape of the part [t0, t1] of a curve, tested a little off its
 * middle: 1 on its left, -1 on its right, 0 on both or none
 */
static int get_side(const struct boundary *b, const struct path2d_quad *c, double t0, double t1)
{
    const double t = (t0 + t1) / 2.0;
    const struct dpoint p = get_blossom(c, t, t);
    struct dpoint d = {
        ((double)c->p1.x - c->p0.x) * (1.0 - t) + ((double)c->p2.x - c->p1.x) * t,
        ((double)c->p1.y - c->p0.y) * (1.0 - t) + ((double)c->p2.y - c->p1.y) * t,
    };
    double len = hypot(d.x, d.y);
    if (len == 0.0) {
        d = (struct dpoint){(double)c->p2.x - c->p0.x, (double)c->p2.y - c->p0.y};
        len = hypot(d.x, d.y);
        if (len == 0.0)
            return 0;
    }
    const double e = SIDE_OFFSET * b->tolerance / len;
    const int left = is_inside(b, (struct dpoint){p.x - d.y * e, p.y + d.x * e});
    const int right = is_inside(b, (struct dpoint){p.x + d.y * e, p.y - d.x * e});
    return left - right;
}

static int cmp_part(const void *a, const void *b)
{
    const struct part *x = a;
    const struct part *y = b;
    if (x->curve != y->curve)
        return x->curve < y->curve ? -1 : 1;
    return (x->t0 > y->t0) - (x->t0 < y->t0);
}

/*
 * Whether a part runs along a part kept before it, of another curve:
 * coincident parts bound the shape once. Parts within the tolerance of each
 * other without bounding it both, one having the other on its outer side,
 * are not duplicates.
 */
static int is_duplicate(const struct boundary *b, size_t index)
{
    const struct part *parts = b->parts.data;
    const struct part *c = &parts[index];
    const double params[] = {0.25, 0.5, 0.75};
    const double tol = b->tolerance;
    for (size_t i = 0; i < index; i++) {
        const struct part *o = &parts[i];
        if (!o->kept || o->curve == c->curve ||
            o->bounds[0] > c->bounds[2] + tol || c->bounds[0] > o->bounds[2] + tol ||
            o->bounds[1] > c->bounds[3] + tol || c->bounds[1] > o->bounds[3] + tol)
            continue;
        size_t n = 0;
        for (size_t j = 0; j < NGLI_ARRAY_SIZE(params); j++) {
            const double t = c->t0 + (c->t1 - c->t0) * params[j];
            n += find_point(b, o->curve, get_blossom(c->curve, t, t), o->t0, o->t1, 0) >= 0.0;
        }
        if (n == NGLI_ARRAY_SIZE(params))
            return 1;
    }
    return 0;
}

static int get_boundary(struct boundary *b, struct path2d_quad_darray *dst, struct path2d_boundary_flag_darray *reversed)
{
    /* Sweep along x: the candidates whose bounds overlap */
    struct candidate *candidates = b->candidates;
    const size_t n = b->nb_candidates;
    qsort(candidates, n, sizeof(*candidates), cmp_candidate_x);
    const double tol = b->tolerance;
    for (size_t i = 0; i < n; i++) {
        struct candidate *ci = &candidates[i];
        for (size_t j = i + 1; j < n && candidates[j].bounds[0] <= ci->bounds[2] + tol; j++) {
            struct candidate *cj = &candidates[j];
            if (ci->bounds[1] > cj->bounds[3] + tol || cj->bounds[1] > ci->bounds[3] + tol)
                continue;
            b->nb_leaves = 0;
            find_crossings(b, ci, 0.0, 1.0, cj, 0.0, 1.0, 0);
            find_junctions(b, ci, cj);
            find_junctions(b, cj, ci);
        }
    }

    /* The parts with the shape on one side */
    for (size_t i = 0; i < n; i++) {
        struct candidate *c = &candidates[i];
        struct f64_darray *cuts = &c->cuts;
        qsort(cuts->data, cuts->count, sizeof(*cuts->data), cmp_f64);
        double t0 = 0.0;
        for (size_t j = 0; j <= cuts->count; j++) {
            const int last = j == cuts->count;
            const double t1 = last ? 1.0 : cuts->data[j];
            /* Cuts merge with the previous one and with the end within MIN_PART */
            if (!last && (t1 - t0 < MIN_PART || 1.0 - t1 < MIN_PART))
                continue;
            const int side = get_side(b, c->curve, t0, t1);
            if (side) {
                struct part part = {.curve = c->curve, .t0 = t0, .t1 = t1, .side = side};
                const struct dquad q = get_dpart(c->curve, t0, t1);
                get_dbounds(&q, part.bounds);
                if (ngli_darray_try_push(&b->parts, part) < 0)
                    return NGL_ERROR_MEMORY;
            }
            t0 = t1;
        }
    }

    /* In the order of the curves, each part kept unless it duplicates a part kept before */
    struct part *parts = b->parts.data;
    qsort(parts, b->parts.count, sizeof(*parts), cmp_part);
    size_t nb_reversed = 0;
    for (size_t i = 0; i < b->parts.count; i++) {
        struct part *part = &parts[i];
        if (is_duplicate(b, i))
            continue;
        part->kept = 1;
        if (ngli_darray_try_push(dst, get_part(part->curve, part->t0, part->t1)) < 0 ||
            ngli_darray_try_push(reversed, (uint8_t)(part->side < 0)) < 0)
            return NGL_ERROR_MEMORY;
        nb_reversed += part->side < 0;
    }

    /* The shape on the left of the parts, unless they all have it on their right */
    if (nb_reversed == reversed->count)
        return 0;
    const size_t start = dst->count - reversed->count;
    for (size_t i = 0; i < reversed->count; i++) {
        if (!reversed->data[i])
            continue;
        struct path2d_quad *q = &dst->data[start + i];
        const struct point p0 = q->p0;
        q->p0 = q->p2;
        q->p2 = p0;
    }
    return 0;
}

int ngli_path2d_boundary_get(const struct path2d_boundary *s, enum path2d_boundary_op op,
                             struct path2d_quad_darray *dst)
{
    size_t nb_candidates = 0;
    float bounds[4] = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (size_t i = 0; i < s->regions.count; i++) {
        const struct path2d_boundary_region *r = &s->regions.data[i];
        add_bounds(bounds, r->bounds);
        for (size_t j = r->start; j < r->start + r->count; j++)
            nb_candidates += s->candidates.data[j];
    }
    if (!nb_candidates)
        return 0;

    const float extent = NGLI_MAX(bounds[2] - bounds[0], bounds[3] - bounds[1]);
    struct boundary b = {
        .s             = s,
        .op            = op,
        .tolerance     = 1e-5 * NGLI_MAX(extent, 1e-6f),
        .candidates    = ngli_calloc(nb_candidates, sizeof(*b.candidates)),
        .nb_candidates = nb_candidates,
    };
    if (!b.candidates)
        return NGL_ERROR_MEMORY;
    size_t k = 0;
    for (size_t i = 0; i < s->regions.count; i++) {
        const struct path2d_boundary_region *r = &s->regions.data[i];
        for (size_t j = r->start; j < r->start + r->count; j++) {
            if (!s->candidates.data[j])
                continue;
            struct candidate *c = &b.candidates[k++];
            c->curve = &s->curves.data[j];
            get_bounds(c->curve, c->bounds);
        }
    }

    struct path2d_boundary_flag_darray reversed = {0};
    int ret = get_boundary(&b, dst, &reversed);

    ngli_darray_reset(&reversed);
    ngli_darray_reset(&b.parts);
    for (size_t i = 0; i < nb_candidates; i++)
        ngli_darray_reset(&b.candidates[i].cuts);
    ngli_free(b.candidates);
    return ret;
}
