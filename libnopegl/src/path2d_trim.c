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
#include <string.h>

#include "nopegl/nopegl.h"
#include "path2d_trim.h"
#include "libnopeutil/utils.h"

/* A line, quadratic or cubic curve of a contour, its points in double precision */
struct segment {
    enum path2d_verb verb;
    double p[4][2];
    double length;
};

struct contour {
    size_t first_segment;
    size_t nb_segments;
    double length;
    int closed;
};

NGLI_DECLARE_DARRAY_WITH_NAME(segment_darray, struct segment);
NGLI_DECLARE_DARRAY_WITH_NAME(contour_darray, struct contour);

struct trim_ctx {
    struct segment_darray segments;
    struct contour_darray contours;
    double length;
};

static size_t get_degree(enum path2d_verb verb)
{
    switch (verb) {
    case NGLI_PATH2D_VERB_QUAD:  return 2;
    case NGLI_PATH2D_VERB_CUBIC: return 3;
    default:                     return 1;
    }
}

static double get_norm(double x, double y)
{
    return sqrt(x * x + y * y);
}

/* Norm of the derivative of a segment at t */
static double get_speed(const struct segment *s, double t)
{
    const double (*p)[2] = s->p;
    double d[2];
    switch (s->verb) {
    case NGLI_PATH2D_VERB_QUAD:
        for (int i = 0; i < 2; i++)
            d[i] = 2.0 * ((1.0 - t) * (p[1][i] - p[0][i]) + t * (p[2][i] - p[1][i]));
        break;
    case NGLI_PATH2D_VERB_CUBIC: {
        const double u = 1.0 - t;
        for (int i = 0; i < 2; i++)
            d[i] = 3.0 * (u * u * (p[1][i] - p[0][i]) + 2.0 * u * t * (p[2][i] - p[1][i]) + t * t * (p[3][i] - p[2][i]));
        break;
    }
    default:
        for (int i = 0; i < 2; i++)
            d[i] = p[1][i] - p[0][i];
        break;
    }
    return get_norm(d[0], d[1]);
}

/* 8 point Gauss-Legendre quadrature of the arc length over [t0, t1] */
static double get_gauss_length(const struct segment *s, double t0, double t1)
{
    static const double nodes[][2] = { /* abscissa, weight */
        {0.1834346424956498, 0.3626837833783620},
        {0.5255324099163290, 0.3137066458778873},
        {0.7966664774136267, 0.2223810344533745},
        {0.9602898564975363, 0.1012285362903763},
    };
    const double half = (t1 - t0) / 2.0;
    const double mid = (t0 + t1) / 2.0;
    double sum = 0.0;
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(nodes); i++) {
        const double x = half * nodes[i][0];
        sum += nodes[i][1] * (get_speed(s, mid - x) + get_speed(s, mid + x));
    }
    return sum * half;
}

/* Arc length over [t0, t1], subdivided until the quadrature settles */
static double get_length_between(const struct segment *s, double t0, double t1, int depth)
{
    const double whole = get_gauss_length(s, t0, t1);
    const double mid = (t0 + t1) / 2.0;
    const double halves = get_gauss_length(s, t0, mid) + get_gauss_length(s, mid, t1);
    /* Non-finite curves have no length to refine */
    if (depth >= 12 || !isfinite(halves) || fabs(whole - halves) <= 1e-9 * NGLI_MAX(halves, 1.0))
        return halves;
    return get_length_between(s, t0, mid, depth + 1) + get_length_between(s, mid, t1, depth + 1);
}

static double get_segment_length(const struct segment *s, double t)
{
    if (s->verb == NGLI_PATH2D_VERB_LINE)
        return t * s->length;
    return get_length_between(s, 0.0, t, 0);
}

/* Parameter at an arc length from the start of a segment: Newton steps kept within a bisection bracket */
static double get_t(const struct segment *s, double length)
{
    if (length <= 0.0)
        return 0.0;
    if (length >= s->length)
        return 1.0;
    if (s->verb == NGLI_PATH2D_VERB_LINE)
        return length / s->length;

    double lo = 0.0, hi = 1.0;
    double t = length / s->length;
    for (int i = 0; i < 64; i++) {
        const double error = get_segment_length(s, t) - length;
        if (fabs(error) < 1e-7)
            break;
        if (error > 0.0)
            hi = t;
        else
            lo = t;
        const double speed = get_speed(s, t);
        double next = speed > 0.0 ? t - error / speed : (lo + hi) / 2.0;
        if (!(next > lo && next < hi))
            next = (lo + hi) / 2.0;
        t = next;
    }
    return t;
}

/* De Casteljau subdivision at t */
static void split(const struct segment *s, double t, struct segment *left, struct segment *right)
{
    const size_t n = get_degree(s->verb);
    double tmp[4][2];
    memcpy(tmp, s->p, sizeof(tmp));
    *left = *right = (struct segment){.verb = s->verb};
    for (int i = 0; i < 2; i++) {
        left->p[0][i] = tmp[0][i];
        right->p[n][i] = tmp[n][i];
    }
    for (size_t level = 1; level <= n; level++) {
        for (size_t k = 0; k <= n - level; k++)
            for (int i = 0; i < 2; i++)
                tmp[k][i] = tmp[k][i] + (tmp[k + 1][i] - tmp[k][i]) * t;
        for (int i = 0; i < 2; i++) {
            left->p[level][i] = tmp[0][i];
            right->p[n - level][i] = tmp[n - level][i];
        }
    }
}

/* The part [t0, t1] of a segment */
static struct segment get_sub_segment(const struct segment *s, double t0, double t1)
{
    struct segment left, right;
    if (t1 >= 1.0) {
        left = *s;
    } else {
        split(s, t1, &left, &right);
    }
    if (t0 <= 0.0)
        return left;
    struct segment part;
    split(&left, t0 / t1, &right, &part);
    return part;
}

static int push_segment(struct trim_ctx *s, enum path2d_verb verb, const struct point *from, const struct point *points)
{
    struct segment segment = {.verb = verb, .p = {{from->x, from->y}}};
    const size_t n = get_degree(verb);
    for (size_t i = 0; i < n; i++) {
        segment.p[i + 1][0] = points[i].x;
        segment.p[i + 1][1] = points[i].y;
    }
    segment.length = verb == NGLI_PATH2D_VERB_LINE
                   ? get_norm(segment.p[1][0] - segment.p[0][0], segment.p[1][1] - segment.p[0][1])
                   : get_length_between(&segment, 0.0, 1.0, 0);
    if (ngli_darray_try_push(&s->segments, segment) < 0)
        return NGL_ERROR_MEMORY;
    struct contour *contour = ngli_darray_tail(&s->contours);
    contour->nb_segments++;
    contour->length += segment.length;
    return 0;
}

/* The segments of the contours of a path, a closing line where a contour closes away from its start */
static int init_ctx(struct trim_ctx *s, const struct path2d *path)
{
    const uint8_t *verbs = path->verbs.data;
    const struct point *points = path->points.data;
    struct point current = {0}, start = {0};
    size_t p = 0;
    for (size_t i = 0; i < path->verbs.count; i++) {
        const enum path2d_verb verb = verbs[i];
        if (verb == NGLI_PATH2D_VERB_MOVE) {
            const struct contour contour = {.first_segment = s->segments.count};
            if (ngli_darray_try_push(&s->contours, contour) < 0)
                return NGL_ERROR_MEMORY;
            current = start = points[p++];
        } else if (verb == NGLI_PATH2D_VERB_CLOSE) {
            if ((current.x != start.x || current.y != start.y) &&
                push_segment(s, NGLI_PATH2D_VERB_LINE, &current, &start) < 0)
                return NGL_ERROR_MEMORY;
            ngli_darray_tail(&s->contours)->closed = 1;
            current = start;
        } else {
            const size_t n = get_degree(verb);
            if (push_segment(s, verb, &current, &points[p]) < 0)
                return NGL_ERROR_MEMORY;
            current = points[p + n - 1];
            p += n;
        }
    }
    for (size_t i = 0; i < s->contours.count; i++)
        s->length += s->contours.data[i].length;
    return 0;
}

static void reset_ctx(struct trim_ctx *s)
{
    ngli_darray_reset(&s->segments);
    ngli_darray_reset(&s->contours);
}

double ngli_path2d_get_length(const struct path2d *s)
{
    struct trim_ctx ctx = {0};
    const double length = init_ctx(&ctx, s) < 0 ? 0.0 : ctx.length;
    reset_ctx(&ctx);
    return length;
}

static int append_segment(struct path2d *dst, const struct segment *s)
{
    const double (*p)[2] = s->p;
    switch (s->verb) {
    case NGLI_PATH2D_VERB_QUAD:
        return ngli_path2d_quad_to(dst, (float)p[1][0], (float)p[1][1], (float)p[2][0], (float)p[2][1]);
    case NGLI_PATH2D_VERB_CUBIC:
        return ngli_path2d_cubic_to(dst, (float)p[1][0], (float)p[1][1], (float)p[2][0], (float)p[2][1],
                                    (float)p[3][0], (float)p[3][1]);
    default:
        return ngli_path2d_line_to(dst, (float)p[1][0], (float)p[1][1]);
    }
}

/* Parts shorter than this, in path units, are dropped */
#define MIN_LENGTH 1e-6

/*
 * Append the part [a, b] of the length of a contour. A part following the
 * previous one on the same contour continues its output contour.
 */
static int append_part(struct path2d *dst, const struct trim_ctx *s, const struct contour *contour,
                       double a, double b, int connect)
{
    /* Contours of no length are dropped, as Skia's measure does */
    if (b - a < MIN_LENGTH || !contour->nb_segments)
        return 0;

    const struct segment *segments = &s->segments.data[contour->first_segment];
    if (contour->closed && a <= 0.0 && b >= contour->length) {
        int ret = ngli_path2d_move_to(dst, (float)segments[0].p[0][0], (float)segments[0].p[0][1]);
        for (size_t i = 0; i < contour->nb_segments && ret >= 0; i++)
            ret = append_segment(dst, &segments[i]);
        return ret < 0 ? ret : ngli_path2d_close(dst);
    }

    double position = 0.0;
    int started = connect;
    for (size_t i = 0; i < contour->nb_segments; i++) {
        const struct segment *segment = &segments[i];
        const double segment_start = position;
        position += segment->length;
        if (segment->length <= 0.0 || position <= a)
            continue;
        if (segment_start >= b)
            break;
        const double t0 = get_t(segment, a - segment_start);
        const double t1 = get_t(segment, b - segment_start);
        if (t1 <= t0)
            continue;
        const struct segment part = get_sub_segment(segment, t0, t1);
        int ret = 0;
        if (!started)
            ret = ngli_path2d_move_to(dst, (float)part.p[0][0], (float)part.p[0][1]);
        if (ret < 0 || (ret = append_segment(dst, &part)) < 0)
            return ret;
        started = 1;
    }
    return 0;
}

/* Append the part [a, b] of a path length spanning its contours one after the other */
static int append_path_part(struct path2d *dst, const struct trim_ctx *s, double a, double b)
{
    double position = 0.0;
    for (size_t i = 0; i < s->contours.count; i++) {
        const struct contour *contour = &s->contours.data[i];
        const double contour_start = position;
        position += contour->length;
        if (position <= a || contour_start >= b)
            continue;
        int ret = append_part(dst, s, contour, a - contour_start, b - contour_start, 0);
        if (ret < 0)
            return ret;
    }
    return 0;
}

int ngli_path2d_trim(struct path2d *dst, const struct path2d *src, float start, float end, float offset,
                     enum path2d_trim_mode mode)
{
    ngli_path2d_clear(dst);

    start = NGLI_CLAMP(start, 0.f, 1.f);
    end = NGLI_CLAMP(end, 0.f, 1.f);
    if (end <= start)
        return 0;
    if (start == 0.f && end == 1.f)
        return ngli_path2d_copy(dst, src);

    /* The fractions moved by the offset, the start within [0, 1) */
    double s0 = (double)start + offset;
    const double k = floor(s0);
    s0 -= k;
    const double s1 = (double)end + offset - k;

    struct trim_ctx ctx = {0};
    int ret = init_ctx(&ctx, src);
    if (ret < 0)
        goto end;

    if (mode == NGLI_PATH2D_TRIM_MODE_PATH) {
        const double l = ctx.length;
        const int single_closed = ctx.contours.count == 1 && ctx.contours.data[0].closed;
        if (single_closed && s1 > 1.0) {
            /* Across the start of a closed contour: one part */
            const struct contour *contour = &ctx.contours.data[0];
            if ((ret = append_part(dst, &ctx, contour, s0 * l, l, 0)) < 0 ||
                (ret = append_part(dst, &ctx, contour, 0.0, (s1 - 1.0) * l, !ngli_path2d_is_empty(dst))) < 0)
                goto end;
        } else {
            if ((ret = append_path_part(dst, &ctx, s0 * l, NGLI_MIN(s1, 1.0) * l)) < 0)
                goto end;
            if (s1 > 1.0 && (ret = append_path_part(dst, &ctx, 0.0, (s1 - 1.0) * l)) < 0)
                goto end;
        }
    } else {
        for (size_t i = 0; i < ctx.contours.count; i++) {
            const struct contour *contour = &ctx.contours.data[i];
            const double l = contour->length;
            const size_t count = dst->verbs.count;
            if ((ret = append_part(dst, &ctx, contour, s0 * l, NGLI_MIN(s1, 1.0) * l, 0)) < 0)
                goto end;
            if (s1 > 1.0) {
                /* A closed contour continues across its start */
                const int connect = contour->closed && dst->verbs.count > count;
                if ((ret = append_part(dst, &ctx, contour, 0.0, (s1 - 1.0) * l, connect)) < 0)
                    goto end;
            }
        }
    }

end:
    reset_ctx(&ctx);
    return ret;
}
