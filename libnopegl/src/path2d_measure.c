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
#include "path2d_measure.h"
#include "libnopeutil/utils.h"

static size_t get_degree(enum path2d_verb verb)
{
    switch (verb) {
    case NGLI_PATH2D_VERB_QUAD:  return 2;
    case NGLI_PATH2D_VERB_CUBIC: return 3;
    default:                     return 1;
    }
}

/* Derivative of a segment at t */
static void get_derivative(const struct path2d_segment *s, double t, double *d)
{
    const double (*p)[2] = s->p;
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
}

static double get_norm(double x, double y)
{
    return sqrt(x * x + y * y);
}

/* Norm of the derivative of a segment at t */
static double get_speed(const struct path2d_segment *s, double t)
{
    double d[2];
    get_derivative(s, t, d);
    return get_norm(d[0], d[1]);
}

/* 8 point Gauss-Legendre quadrature of the arc length over [t0, t1] */
static double get_gauss_length(const struct path2d_segment *s, double t0, double t1)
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
static double get_length_between(const struct path2d_segment *s, double t0, double t1, int depth)
{
    const double whole = get_gauss_length(s, t0, t1);
    const double mid = (t0 + t1) / 2.0;
    const double halves = get_gauss_length(s, t0, mid) + get_gauss_length(s, mid, t1);
    /* Non-finite curves have no length to refine */
    if (depth >= 12 || !isfinite(halves) || fabs(whole - halves) <= 1e-9 * NGLI_MAX(halves, 1.0))
        return halves;
    return get_length_between(s, t0, mid, depth + 1) + get_length_between(s, mid, t1, depth + 1);
}

/*
 * Arc length over [t0, t1] as get_length_between(), pushing the end of each
 * interval the quadrature settles on with the length up to it, from position
 */
static int push_knots(struct path2d_knot_darray *knots, const struct path2d_segment *s, double t0, double t1,
                      int depth, double *position, double *length)
{
    const double whole = get_gauss_length(s, t0, t1);
    const double mid = (t0 + t1) / 2.0;
    const double halves = get_gauss_length(s, t0, mid) + get_gauss_length(s, mid, t1);
    if (depth >= 12 || !isfinite(halves) || fabs(whole - halves) <= 1e-9 * NGLI_MAX(halves, 1.0)) {
        *position += halves;
        *length = halves;
        const struct path2d_knot knot = {.t = t1, .length = *position};
        if (ngli_darray_try_push(knots, knot) < 0)
            return NGL_ERROR_MEMORY;
        return 0;
    }
    double left, right;
    int ret = push_knots(knots, s, t0, mid, depth + 1, position, &left);
    if (ret < 0)
        return ret;
    ret = push_knots(knots, s, mid, t1, depth + 1, position, &right);
    if (ret < 0)
        return ret;
    *length = left + right;
    return 0;
}

/*
 * Parameter at an arc length from the start of a segment: Newton steps kept
 * within a bisection bracket, from the knot interval holding the length, the
 * lengths integrated from its start. Within the interval, where the quadrature
 * settled, a single quadrature is as exact.
 */
static double get_t(const struct path2d_segment *s, const struct path2d_knot *knots, double length)
{
    if (length <= 0.0)
        return 0.0;
    if (length >= s->length)
        return 1.0;
    if (s->verb == NGLI_PATH2D_VERB_LINE)
        return length / s->length;

    /* The first knot past the length, or the last one */
    ngli_assert(s->nb_knots > 0);
    const struct path2d_knot *k = &knots[s->first_knot];
    size_t i0 = 0, i1 = s->nb_knots - 1;
    while (i0 < i1) {
        const size_t mid = i0 + (i1 - i0) / 2;
        if (k[mid].length <= length)
            i0 = mid + 1;
        else
            i1 = mid;
    }
    const double t0 = i0 > 0 ? k[i0 - 1].t : 0.0;
    const double t1 = k[i0].t;
    const double l0 = i0 > 0 ? k[i0 - 1].length : 0.0;
    const double span = k[i0].length - l0;

    double lo = 0.0, hi = 1.0;
    double t = span > 0.0 ? t0 + (t1 - t0) * (length - l0) / span : t0;
    for (int i = 0; i < 64; i++) {
        const double l = t >= t0 && t <= t1 ? get_gauss_length(s, t0, t) : get_length_between(s, t0, t, 0);
        const double error = l0 + l - length;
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
static void split(const struct path2d_segment *s, double t, struct path2d_segment *left, struct path2d_segment *right)
{
    const size_t n = get_degree(s->verb);
    double tmp[4][2];
    memcpy(tmp, s->p, sizeof(tmp));
    *left = *right = (struct path2d_segment){.verb = s->verb};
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
static struct path2d_segment get_sub_segment(const struct path2d_segment *s, double t0, double t1)
{
    struct path2d_segment left, right;
    if (t1 >= 1.0) {
        left = *s;
    } else {
        split(s, t1, &left, &right);
    }
    if (t0 <= 0.0)
        return left;
    struct path2d_segment part;
    split(&left, t0 / t1, &right, &part);
    return part;
}

static int push_segment(struct path2d_measure *s, enum path2d_verb verb, const struct point *from,
                        const struct point *points)
{
    struct path2d_segment segment = {.verb = verb, .p = {{from->x, from->y}}};
    const size_t n = get_degree(verb);
    for (size_t i = 0; i < n; i++) {
        segment.p[i + 1][0] = points[i].x;
        segment.p[i + 1][1] = points[i].y;
    }
    if (verb == NGLI_PATH2D_VERB_LINE) {
        segment.length = get_norm(segment.p[1][0] - segment.p[0][0], segment.p[1][1] - segment.p[0][1]);
    } else {
        segment.first_knot = s->knots.count;
        double position = 0.0;
        int ret = push_knots(&s->knots, &segment, 0.0, 1.0, 0, &position, &segment.length);
        if (ret < 0)
            return ret;
        segment.nb_knots = s->knots.count - segment.first_knot;
    }
    struct path2d_contour *contour = ngli_darray_tail(&s->contours);
    segment.start = contour->length;
    if (ngli_darray_try_push(&s->segments, segment) < 0)
        return NGL_ERROR_MEMORY;
    contour->nb_segments++;
    contour->length += segment.length;
    return 0;
}

int ngli_path2d_measure_init(struct path2d_measure *s, const struct path2d *path)
{
    *s = (struct path2d_measure){0};

    const uint8_t *verbs = path->verbs.data;
    const struct point *points = path->points.data;
    struct point current = {0}, start = {0};
    size_t p = 0;
    for (size_t i = 0; i < path->verbs.count; i++) {
        const enum path2d_verb verb = verbs[i];
        if (verb == NGLI_PATH2D_VERB_MOVE) {
            const struct path2d_contour contour = {.first_segment = s->segments.count};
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

void ngli_path2d_measure_reset(struct path2d_measure *s)
{
    ngli_darray_reset(&s->segments);
    ngli_darray_reset(&s->contours);
    ngli_darray_reset(&s->knots);
    s->length = 0.0;
}

double ngli_path2d_get_length(const struct path2d *s)
{
    struct path2d_measure measure;
    const double length = ngli_path2d_measure_init(&measure, s) < 0 ? 0.0 : measure.length;
    ngli_path2d_measure_reset(&measure);
    return length;
}

static int append_segment(struct path2d *dst, const struct path2d_segment *s)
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

int ngli_path2d_measure_append_part(const struct path2d_measure *s, const struct path2d_contour *contour,
                                    double a, double b, int connect, struct path2d *dst)
{
    /* Contours of no length are dropped, as Skia's measure does */
    if (b - a < MIN_LENGTH || !contour->nb_segments)
        return 0;

    const struct path2d_segment *segments = &s->segments.data[contour->first_segment];
    if (contour->closed && a <= 0.0 && b >= contour->length) {
        int ret = ngli_path2d_move_to(dst, (float)segments[0].p[0][0], (float)segments[0].p[0][1]);
        for (size_t i = 0; i < contour->nb_segments && ret >= 0; i++)
            ret = append_segment(dst, &segments[i]);
        return ret < 0 ? ret : ngli_path2d_close(dst);
    }

    /* The segments ending at a at most are skipped, each segment ending where the next one starts */
    size_t first = 0, last = contour->nb_segments;
    while (first < last) {
        const size_t mid = first + (last - first) / 2;
        if (segments[mid].start + segments[mid].length <= a)
            first = mid + 1;
        else
            last = mid;
    }

    int started = connect;
    for (size_t i = first; i < contour->nb_segments; i++) {
        const struct path2d_segment *segment = &segments[i];
        const double segment_start = segment->start;
        if (segment->length <= 0.0 || segment_start + segment->length <= a)
            continue;
        if (segment_start >= b)
            break;
        const double t0 = get_t(segment, s->knots.data, a - segment_start);
        const double t1 = get_t(segment, s->knots.data, b - segment_start);
        if (t1 <= t0)
            continue;
        const struct path2d_segment part = get_sub_segment(segment, t0, t1);
        int ret = 0;
        if (!started)
            ret = ngli_path2d_move_to(dst, (float)part.p[0][0], (float)part.p[0][1]);
        if (ret < 0 || (ret = append_segment(dst, &part)) < 0)
            return ret;
        started = 1;
    }
    return 0;
}

static void get_position(const struct path2d_segment *s, double t, double *point)
{
    struct path2d_segment left, right;
    split(s, t, &left, &right);
    point[0] = right.p[0][0];
    point[1] = right.p[0][1];
}

/* Store b - a; return 0 if the points coincide */
static int get_vector(const double *a, const double *b, double *dst)
{
    dst[0] = b[0] - a[0];
    dst[1] = b[1] - a[1];
    return get_norm(dst[0], dst[1]) > 1e-12;
}

/*
 * Direction of a segment at t. Where the derivative vanishes, it is its
 * limit: towards the next distinct control point at an end (coincident
 * control points), the derivative just after the point elsewhere (a cusp).
 */
static void get_direction(const struct path2d_segment *s, double t, double *direction)
{
    get_derivative(s, t, direction);
    if (get_norm(direction[0], direction[1]) > 1e-12)
        return;
    const size_t n = get_degree(s->verb);
    const double (*p)[2] = s->p;
    if (t <= 0.0) {
        for (size_t k = 1; k <= n && !get_vector(p[0], p[k], direction); k++)
            ;
    } else if (t >= 1.0) {
        for (size_t k = 1; k <= n && !get_vector(p[n - k], p[n], direction); k++)
            ;
    } else {
        get_derivative(s, NGLI_MIN(t + 1e-6, 1.0), direction);
    }
}

/*
 * Point and tangent at a distance along the segments of a contour of the
 * given length: in the last segment of length starting before the distance,
 * or the first one.
 */
static int get_point(const struct path2d_segment *segments, size_t nb_segments, const struct path2d_knot *knots,
                     double length, double distance, double *point, double *tangent)
{
    if (!(length > 0.0)) /* NaN included */
        return 0;
    distance = NGLI_CLAMP(distance, 0.0, length);

    /* Number of segments starting before the distance */
    size_t lo = 0, hi = nb_segments;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (segments[mid].start < distance)
            lo = mid + 1;
        else
            hi = mid;
    }
    const struct path2d_segment *segment = NULL;
    for (size_t i = lo; i > 0 && !segment; i--)
        if (segments[i - 1].length > 0.0)
            segment = &segments[i - 1];
    for (size_t i = lo; i < nb_segments && !segment; i++)
        if (segments[i].length > 0.0)
            segment = &segments[i];

    const double t = get_t(segment, knots, distance - segment->start);
    get_position(segment, t, point);
    double direction[2];
    get_direction(segment, t, direction);
    const double norm = get_norm(direction[0], direction[1]);
    tangent[0] = norm > 0.0 ? direction[0] / norm : 1.0;
    tangent[1] = norm > 0.0 ? direction[1] / norm : 0.0;
    return 1;
}

int ngli_path2d_measure_get_point(const struct path2d_measure *s, double distance, double *point, double *tangent)
{
    if (!(s->length > 0.0)) /* NaN included */
        return 0;
    distance = NGLI_CLAMP(distance, 0.0, s->length);

    /* The last contour of length starting before the distance, or the first one */
    const struct path2d_contour *contour = NULL;
    double contour_start = 0.0, position = 0.0;
    for (size_t i = 0; i < s->contours.count; i++) {
        const struct path2d_contour *cur = &s->contours.data[i];
        if (cur->length <= 0.0)
            continue;
        if (contour && position >= distance)
            break;
        contour = cur;
        contour_start = position;
        position += cur->length;
    }
    return ngli_path2d_measure_get_contour_point(s, contour, distance - contour_start, point, tangent);
}

int ngli_path2d_measure_get_contour_point(const struct path2d_measure *s, const struct path2d_contour *contour,
                                          double distance, double *point, double *tangent)
{
    const struct path2d_segment *segments = &s->segments.data[contour->first_segment];
    return get_point(segments, contour->nb_segments, s->knots.data, contour->length, distance, point, tangent);
}

/* Arc length of a segment from its start to t: in its settled quadrature interval holding t, a single quadrature */
static double get_length_at(const struct path2d_segment *s, const struct path2d_knot *knots, double t)
{
    if (t <= 0.0)
        return 0.0;
    if (t >= 1.0)
        return s->length;
    if (s->verb == NGLI_PATH2D_VERB_LINE)
        return t * s->length;

    /* The first knot at t or past it */
    ngli_assert(s->nb_knots > 0);
    const struct path2d_knot *k = &knots[s->first_knot];
    size_t i0 = 0, i1 = s->nb_knots - 1;
    while (i0 < i1) {
        const size_t mid = i0 + (i1 - i0) / 2;
        if (k[mid].t < t)
            i0 = mid + 1;
        else
            i1 = mid;
    }
    const double t0 = i0 > 0 ? k[i0 - 1].t : 0.0;
    const double l0 = i0 > 0 ? k[i0 - 1].length : 0.0;
    return l0 + get_gauss_length(s, t0, t);
}

/* Deepest subdivision of a curve: past it, a tangent still turning too much jumps (a cusp) */
#define MAX_SAMPLE_DEPTH 16

/* 1 - cos of the turns at the joins of the segments too small to count, 1.4e-6 radians */
#define JOIN_EPSILON 1e-12

struct sampler {
    const struct path2d_measure *measure;
    const struct path2d_segment *segment;
    double start; /* distance of the segment start */
    double tolerance;
    double min_cos; /* of the largest turn */
    struct path2d_sample_darray *dst;
};

static void get_sample(const struct sampler *s, double t, struct path2d_sample *dst)
{
    *dst = (struct path2d_sample){.distance = s->start + get_length_at(s->segment, s->measure->knots.data, t)};
    get_position(s->segment, t, dst->point);
    double direction[2];
    get_direction(s->segment, t, direction);
    const double norm = get_norm(direction[0], direction[1]);
    dst->tangent[0] = norm > 0.0 ? direction[0] / norm : 1.0;
    dst->tangent[1] = norm > 0.0 ? direction[1] / norm : 0.0;
}

static double get_cos(const struct path2d_sample *a, const struct path2d_sample *b)
{
    return a->tangent[0] * b->tangent[0] + a->tangent[1] * b->tangent[1];
}

/* Distance from p to the chord [a, b] */
static double get_chord_distance(const double *p, const double *a, const double *b)
{
    const double dx = b[0] - a[0], dy = b[1] - a[1];
    const double len2 = dx * dx + dy * dy;
    double u = len2 > 0.0 ? ((p[0] - a[0]) * dx + (p[1] - a[1]) * dy) / len2 : 0.0;
    u = NGLI_CLAMP(u, 0.0, 1.0);
    return get_norm(p[0] - a[0] - u * dx, p[1] - a[1] - u * dy);
}

static int push_sample(struct path2d_sample_darray *dst, const struct path2d_sample *sample)
{
    return ngli_darray_try_push(dst, *sample) < 0 ? NGL_ERROR_MEMORY : 0;
}

/* The samples of a curve after a, its sample at t0, up to b, its sample at t1 */
static int sample_curve(const struct sampler *s, const struct path2d_sample *a, double t0,
                        const struct path2d_sample *b, double t1, int depth)
{
    const double tm = (t0 + t1) / 2.0;
    struct path2d_sample mid;
    get_sample(s, tm, &mid);
    const int smooth = get_cos(a, b) >= s->min_cos && get_cos(a, &mid) >= s->min_cos &&
                       get_cos(&mid, b) >= s->min_cos;
    const int flat = get_chord_distance(mid.point, a->point, b->point) <= s->tolerance;
    if (!(smooth && flat) && depth < MAX_SAMPLE_DEPTH) {
        int ret = sample_curve(s, a, t0, &mid, tm, depth + 1);
        if (ret < 0)
            return ret;
        return sample_curve(s, &mid, tm, b, t1, depth + 1);
    }
    if (get_cos(a, b) < s->min_cos) {
        /* A cusp: the tangent jumps at b */
        struct path2d_sample jump = *b;
        memcpy(jump.tangent, a->tangent, sizeof(jump.tangent));
        int ret = push_sample(s->dst, &jump);
        if (ret < 0)
            return ret;
    }
    return push_sample(s->dst, b);
}

int ngli_path2d_measure_get_samples(const struct path2d_measure *s, double tolerance, double max_angle,
                                    struct path2d_sample_darray *dst)
{
    ngli_darray_clear(dst);
    struct sampler sampler = {
        .measure   = s,
        .tolerance = tolerance,
        .min_cos   = cos(max_angle),
        .dst       = dst,
    };
    double position = 0.0;
    for (size_t i = 0; i < s->contours.count; i++) {
        const struct path2d_contour *contour = &s->contours.data[i];
        /* The distances past a contour of no finite length have no meaning */
        if (!isfinite(contour->length))
            break;
        if (!(contour->length > 0.0))
            continue;
        int started = 0;
        for (size_t j = 0; j < contour->nb_segments; j++) {
            const struct path2d_segment *segment = &s->segments.data[contour->first_segment + j];
            if (!(segment->length > 0.0))
                continue;
            sampler.segment = segment;
            sampler.start = position + segment->start;
            struct path2d_sample a, b;
            get_sample(&sampler, 0.0, &a);
            get_sample(&sampler, 1.0, &b);
            /* The start of the contour, or of a segment the tangent jumps to, where the previous one ends */
            const struct path2d_sample *last = started ? ngli_darray_tail(dst) : NULL;
            a.contour_start = !started;
            if (!last || 1.0 - get_cos(last, &a) > JOIN_EPSILON) {
                if (last)
                    a.distance = last->distance;
                int ret = push_sample(dst, &a);
                if (ret < 0)
                    return ret;
            }
            started = 1;
            int ret;
            if (segment->verb == NGLI_PATH2D_VERB_LINE)
                ret = push_sample(dst, &b);
            else
                ret = sample_curve(&sampler, &a, 0.0, &b, 1.0, 0);
            if (ret < 0)
                return ret;
        }
        position += contour->length;
    }
    return 0;
}
