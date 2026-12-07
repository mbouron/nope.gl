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
#include <stdlib.h>
#include <string.h>

#include "draw2d.h"
#include "math_utils.h"
#include "node_text2deffect.h"
#include "nopegl/nopegl.h"
#include "text2d_band.h"
#include "libnopeutil/utils.h"

/*
 * Background boxes of a text along a path, bent into bands: the x of a box
 * becomes a distance along the path, its y an offset along the normal from
 * the baseline running on the path. The bands of a box are triangle strips
 * joined to the vertices before them by degenerate triangles; a band at least
 * as long as a wrapping path is cut to one turn, a ring whose ends meet.
 */

/* Chords of the path within a hundredth of a local unit, as DrawPath2D */
#define TOLERANCE 0.01

/* Turn of the tangent from a column of a band to the next, 2 degrees: its sides stay within 1.5e-4 of their radius */
#define MAX_ANGLE 0.0349

/*
 * Least stretch along the path of the sides of a band the margin follows:
 * past the centre of curvature, a side folds over itself and its stretch
 * changes sign
 */
#define MIN_STRETCH (1.0 / 16.0)

/* A box at rest moved by the effects, in distance along the path and offset from the baseline, then clipped */
struct polygon {
    double v[24][2];
    size_t n;
};

/* a * distance + b * offset + c >= 0 */
struct half_plane {
    double a, b, c;
};

/*
 * The map from a box at rest to its band, relative to the centre of the box:
 * at rest, moved by the effects, and its distance along the path
 */
struct band_map {
    double center[2];
    double part_center[2];
    double distance;
    double spacing;
    double baseline;
    double matrix[4];
    double inv[4];
    float range[2];
};

/*
 * A tangent jump of the path, at distance, where the band turns by turn,
 * toward the normal when positive: the side of the offsets of its sign is the
 * inner one. Before and after, the lengths of the band without jump.
 */
struct corner {
    double distance;
    double turn;
    double before;
    double after;
};

/* A triangle strip, the strips one after the other joined by degenerate triangles */
struct strip {
    struct text2d_band_vertex_darray *dst;
    int join;
};

int ngli_text2d_band_path_init(struct text2d_band_path *s, const struct path2d_measure *measure, int wrap)
{
    ngli_darray_clear(&s->samples);
    ngli_darray_clear(&s->contours);
    s->length = 0.0;
    s->wrap = 0;

    int ret = ngli_path2d_measure_get_samples(measure, TOLERANCE, MAX_ANGLE, &s->samples);
    if (ret < 0)
        return ret;
    for (size_t i = 0; i < s->samples.count; i++) {
        if (s->samples.data[i].contour_start) {
            const struct text2d_band_contour contour = {.first = i, .last = i};
            if (ngli_darray_try_push(&s->contours, contour) < 0)
                return NGL_ERROR_MEMORY;
        } else {
            ngli_darray_tail(&s->contours)->last = i;
        }
    }
    if (s->samples.count)
        s->length = ngli_darray_tail(&s->samples)->distance;
    s->wrap = wrap && s->contours.count == 1 && s->length > 0.0;
    return 0;
}

void ngli_text2d_band_path_reset(struct text2d_band_path *s)
{
    ngli_darray_reset(&s->samples);
    ngli_darray_reset(&s->contours);
    ngli_darray_reset(&s->frames);
    memset(s, 0, sizeof(*s));
}

static double get_dot(const double *a, const double *b)
{
    return a[0] * b[0] + a[1] * b[1];
}

static double get_cross(const double *a, const double *b)
{
    return a[0] * b[1] - a[1] * b[0];
}

/* Sample i, around a wrapping path the samples of each turn a length further */
static struct path2d_sample get_sample(const struct text2d_band_path *s, ptrdiff_t i)
{
    if (!s->wrap)
        return s->samples.data[i];
    const ptrdiff_t n = (ptrdiff_t)s->samples.count;
    ptrdiff_t turn = i / n;
    ptrdiff_t index = i % n;
    if (index < 0) {
        index += n;
        turn--;
    }
    struct path2d_sample sample = s->samples.data[index];
    sample.distance += (double)turn * s->length;
    return sample;
}

/* Number of samples of [first, first + count) at distance x or before */
static size_t count_samples_before(const struct path2d_sample *samples, size_t count, double x)
{
    size_t lo = 0, hi = count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (samples[mid].distance <= x)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

/*
 * Sample interval [i, i + 1] of distance x: d(i) <= x < d(i + 1). Without
 * wrap, x lies within the contour [first, last]; with it, within a turn of
 * the start of the path, as the bands keep it.
 */
static ptrdiff_t locate(const struct text2d_band_path *s, size_t first, size_t last, double x)
{
    if (!s->wrap) {
        const size_t nb = count_samples_before(&s->samples.data[first], last - first, x);
        return (ptrdiff_t)(first + nb) - 1;
    }
    /* The turn of x, then off by one where it rounds */
    const double turn = floor(x / s->length);
    const double rem = x - turn * s->length;
    const size_t nb = count_samples_before(s->samples.data, s->samples.count, rem);
    ptrdiff_t i = (ptrdiff_t)turn * (ptrdiff_t)s->samples.count + (ptrdiff_t)nb - 1;
    while (get_sample(s, i).distance > x)
        i--;
    while (get_sample(s, i + 1).distance <= x)
        i++;
    return i;
}

/* Frame of the path at d between two samples, d(a) < d < d(b) */
static void interpolate(const struct path2d_sample *a, const struct path2d_sample *b, double d,
                        struct path2d_sample *dst)
{
    const double f = (d - a->distance) / (b->distance - a->distance);
    const double t[2] = {
        a->tangent[0] + (b->tangent[0] - a->tangent[0]) * f,
        a->tangent[1] + (b->tangent[1] - a->tangent[1]) * f,
    };
    const double norm = hypot(t[0], t[1]);
    *dst = (struct path2d_sample){
        .distance = d,
        .point    = {a->point[0] + (b->point[0] - a->point[0]) * f, a->point[1] + (b->point[1] - a->point[1]) * f},
        .tangent  = {norm > 0.0 ? t[0] / norm : a->tangent[0], norm > 0.0 ? t[1] / norm : a->tangent[1]},
    };
}

/* Frame of the path at d on the line of the tangent of a sample, past an end of its contour */
static void extrapolate(const struct path2d_sample *a, double d, struct path2d_sample *dst)
{
    const double u = d - a->distance;
    *dst = (struct path2d_sample){
        .distance = d,
        .point    = {a->point[0] + a->tangent[0] * u, a->point[1] + a->tangent[1] * u},
        .tangent  = {a->tangent[0], a->tangent[1]},
    };
}

static int push_frame(struct text2d_band_path *s, const struct path2d_sample *frame)
{
    return ngli_darray_try_push(&s->frames, *frame) < 0 ? NGL_ERROR_MEMORY : 0;
}

/*
 * Frames of the path along [a, b], a < b: at a, at the samples in between, at
 * b. Without wrap, they follow the end tangents of the contour [first, last]
 * past its ends. Where the tangent jumps, two frames have the same distance.
 */
static int build_frames(struct text2d_band_path *s, size_t first, size_t last, double a, double b)
{
    const struct path2d_sample *samples = s->samples.data;
    ngli_darray_clear(&s->frames);

    struct path2d_sample frame;
    ptrdiff_t next;
    if (!s->wrap && a < samples[first].distance) {
        extrapolate(&samples[first], a, &frame);
        next = (ptrdiff_t)first;
    } else if (!s->wrap && a >= samples[last].distance) {
        extrapolate(&samples[last], a, &frame);
        next = (ptrdiff_t)last + 1;
    } else {
        const ptrdiff_t i = locate(s, first, last, a);
        const struct path2d_sample s0 = get_sample(s, i);
        const struct path2d_sample s1 = get_sample(s, i + 1);
        interpolate(&s0, &s1, a, &frame);
        next = i + 1;
    }
    int ret = push_frame(s, &frame);
    if (ret < 0)
        return ret;

    for (; s->wrap || next <= (ptrdiff_t)last; next++) {
        const struct path2d_sample sample = get_sample(s, next);
        if (sample.distance >= b)
            break;
        /* The end of a wrapping path where it starts again without a turn */
        const struct path2d_sample *tail = ngli_darray_tail(&s->frames);
        if (sample.distance == tail->distance && get_dot(sample.tangent, tail->tangent) >= 1.0 - 1e-12)
            continue;
        ret = push_frame(s, &sample);
        if (ret < 0)
            return ret;
    }

    if (!s->wrap && next == (ptrdiff_t)first) {
        extrapolate(&samples[first], b, &frame);
    } else if (!s->wrap && next > (ptrdiff_t)last) {
        extrapolate(&samples[last], b, &frame);
    } else {
        const struct path2d_sample s0 = get_sample(s, next - 1);
        const struct path2d_sample s1 = get_sample(s, next);
        interpolate(&s0, &s1, b, &frame);
    }
    return push_frame(s, &frame);
}

/* Box corners at rest, grown by margin, moved by the effects then placed in distance and offset */
static void get_polygon(const struct band_map *map, const float *rect, const double *margin, struct polygon *dst)
{
    static const int corners[4][2] = {{0, 1}, {2, 1}, {2, 3}, {0, 3}};
    const double *m = map->matrix;
    dst->n = 4;
    for (size_t i = 0; i < 4; i++) {
        const int cx = corners[i][0], cy = corners[i][1];
        const double x = (cx ? rect[cx] + margin[0] : rect[cx] - margin[0]) - map->center[0];
        const double y = (cy == 3 ? rect[cy] + margin[1] : rect[cy] - margin[1]) - map->center[1];
        const double px = m[0] * x + m[2] * y;
        const double py = m[1] * x + m[3] * y;
        dst->v[i][0] = map->distance + map->spacing * px;
        dst->v[i][1] = map->part_center[1] + py - map->baseline;
    }
}

/* Extent of a polygon: distance min, offset min, distance max, offset max */
static void get_extent(const struct polygon *p, double *dst)
{
    dst[0] = dst[1] = DBL_MAX;
    dst[2] = dst[3] = -DBL_MAX;
    for (size_t i = 0; i < p->n; i++) {
        dst[0] = NGLI_MIN(dst[0], p->v[i][0]);
        dst[1] = NGLI_MIN(dst[1], p->v[i][1]);
        dst[2] = NGLI_MAX(dst[2], p->v[i][0]);
        dst[3] = NGLI_MAX(dst[3], p->v[i][1]);
    }
}

static void push_polygon_vertex(struct polygon *p, double d, double offset)
{
    ngli_assert(p->n < NGLI_ARRAY_SIZE(p->v));
    p->v[p->n][0] = d;
    p->v[p->n][1] = offset;
    p->n++;
}

/* Keep the part of a convex polygon where a * distance + b * offset + c >= 0 */
static void clip_polygon(struct polygon *p, double a, double b, double c)
{
    if (!p->n)
        return;
    struct polygon out = {.n = 0};
    for (size_t i = 0; i < p->n; i++) {
        const double *v0 = p->v[i];
        const double *v1 = p->v[(i + 1) % p->n];
        const double f0 = a * v0[0] + b * v0[1] + c;
        const double f1 = a * v1[0] + b * v1[1] + c;
        if (f0 >= 0.0)
            push_polygon_vertex(&out, v0[0], v0[1]);
        if ((f0 >= 0.0) == (f1 >= 0.0))
            continue;
        const double u = f0 / (f0 - f1);
        /* Exactly on the columns of the frames, and on the path */
        const double d = b == 0.0 ? -c / a : v0[0] + (v1[0] - v0[0]) * u;
        const double offset = a == 0.0 ? -c / b : v0[1] + (v1[1] - v0[1]) * u;
        push_polygon_vertex(&out, d, offset);
    }
    *p = out;
}

/* Offsets [lo, hi] of a convex polygon at distance d, false if it misses it */
static int get_column(const struct polygon *p, double d, double *lo, double *hi)
{
    double s0 = DBL_MAX, s1 = -DBL_MAX;
    for (size_t i = 0; i < p->n; i++) {
        const double *v0 = p->v[i];
        const double *v1 = p->v[(i + 1) % p->n];
        if (d < NGLI_MIN(v0[0], v1[0]) || d > NGLI_MAX(v0[0], v1[0]))
            continue;
        if (v0[0] == v1[0]) {
            s0 = NGLI_MIN(s0, NGLI_MIN(v0[1], v1[1]));
            s1 = NGLI_MAX(s1, NGLI_MAX(v0[1], v1[1]));
            continue;
        }
        const double s = v0[1] + (v1[1] - v0[1]) * (d - v0[0]) / (v1[0] - v0[0]);
        s0 = NGLI_MIN(s0, s);
        s1 = NGLI_MAX(s1, s);
    }
    *lo = s0;
    *hi = s1;
    return s0 <= s1;
}

/*
 * Grow dst, in units at rest, to a pixel across each axis of the box at rest
 * at each frame, through the effects matrix, the spacing and the path: along
 * the path, the band stretches as its side of the offsets [s0, s1] the
 * curvature squeezes the most
 */
static void grow_margin(const struct text2d_band_path *s, const struct ngl_ctx *ctx,
                        const struct ngli_mat4 *modelview, const struct band_map *map,
                        double s0, double s1, float *dst)
{
    const struct path2d_sample *frames = s->frames.data;
    const double *m = map->matrix;
    double before = 1.0; /* stretch over the interval before the frame */
    for (size_t i = 0; i < s->frames.count; i++) {
        double after = 1.0;
        if (i + 1 < s->frames.count) {
            const double delta = frames[i + 1].distance - frames[i].distance;
            if (delta > 0.0) {
                const double turn = atan2(get_cross(frames[i].tangent, frames[i + 1].tangent),
                                          get_dot(frames[i].tangent, frames[i + 1].tangent));
                const double curvature = turn / delta;
                after = NGLI_MAX(NGLI_MIN(1.0 - curvature * s0, 1.0 - curvature * s1), MIN_STRETCH);
            }
        }
        const double stretch = NGLI_MIN(NGLI_MIN(before, after), 1.0);
        before = after;

        /* Local axes of the box at rest: the x of the text laid out straight goes along the tangent */
        const double *t = frames[i].tangent;
        const double ax = map->spacing * stretch * t[0], ay = map->spacing * stretch * t[1];
        const double bx = -t[1], by = t[0];
        const struct ngli_mat4 placement = {{
            (float)(ax * m[0] + bx * m[1]), (float)(ay * m[0] + by * m[1]), 0.f, 0.f,
            (float)(ax * m[2] + bx * m[3]), (float)(ay * m[2] + by * m[3]), 0.f, 0.f,
            0.f, 0.f, 1.f, 0.f,
            0.f, 0.f, 0.f, 1.f,
        }};
        struct ngli_mat4 rest_modelview;
        ngli_mat4_mul(rest_modelview.m, modelview->m, placement.m);
        float units_per_pixel[2];
        ngli_draw2d_get_units_per_pixel(ctx, &rest_modelview, units_per_pixel);
        dst[0] = NGLI_MAX(dst[0], units_per_pixel[0]);
        dst[1] = NGLI_MAX(dst[1], units_per_pixel[1]);
    }
}

static void get_vertex(const struct band_map *map, const double *point, const double *normal, double d, double offset,
                       struct text2d_band_vertex *dst)
{
    const double rel[2] = {(d - map->distance) / map->spacing, offset + map->baseline - map->part_center[1]};
    const double *inv = map->inv;
    *dst = (struct text2d_band_vertex){
        .pos      = {(float)(point[0] + normal[0] * offset), (float)(point[1] + normal[1] * offset)},
        .rest     = {(float)(map->center[0] + inv[0] * rel[0] + inv[2] * rel[1]),
                     (float)(map->center[1] + inv[1] * rel[0] + inv[3] * rel[1])},
        .part     = {(float)(map->part_center[0] + rel[0]), (float)(map->part_center[1] + rel[1])},
        .distance = (float)d,
        .range    = {map->range[0], map->range[1]},
    };
}

static void start_strip(struct strip *w)
{
    w->join = w->dst->count > 0;
}

static int push_vertex(struct strip *w, const struct text2d_band_vertex *vertex)
{
    if (w->join) {
        const struct text2d_band_vertex tail = *ngli_darray_tail(w->dst);
        if (ngli_darray_try_push(w->dst, tail) < 0 || ngli_darray_try_push(w->dst, *vertex) < 0)
            return NGL_ERROR_MEMORY;
        w->join = 0;
    }
    return ngli_darray_try_push(w->dst, *vertex) < 0 ? NGL_ERROR_MEMORY : 0;
}

/* The column of a polygon at distance d of the frame */
static int push_column(struct strip *w, const struct band_map *map, const struct polygon *p,
                       const struct path2d_sample *frame)
{
    double lo, hi;
    if (!get_column(p, frame->distance, &lo, &hi))
        return 0;
    const double normal[2] = {-frame->tangent[1], frame->tangent[0]};
    struct text2d_band_vertex v0, v1;
    get_vertex(map, frame->point, normal, frame->distance, lo, &v0);
    get_vertex(map, frame->point, normal, frame->distance, hi, &v1);
    int ret = push_vertex(w, &v0);
    if (ret < 0)
        return ret;
    return push_vertex(w, &v1);
}

static int compare_doubles(const void *a, const void *b)
{
    const double x = *(const double *)a;
    const double y = *(const double *)b;
    return (x > y) - (x < y);
}

/*
 * Strip of a convex polygon along the frames [r0, r1] without tangent jump:
 * columns at the frames and at the vertices of the polygon in between, its
 * edges straight from one to the next
 */
static int push_columns(struct strip *w, const struct band_map *map, const struct polygon *p,
                        const struct path2d_sample *frames, size_t r0, size_t r1)
{
    if (p->n < 3)
        return 0;
    double vertices[NGLI_ARRAY_SIZE(p->v)];
    for (size_t i = 0; i < p->n; i++)
        vertices[i] = p->v[i][0];
    qsort(vertices, p->n, sizeof(*vertices), compare_doubles);
    const double end = vertices[p->n - 1];
    if (!(end > vertices[0]))
        return 0;

    start_strip(w);
    size_t k = r0;       /* frame interval [k, k + 1] of the column */
    size_t vertex = 0;   /* next polygon vertex */
    size_t sample = r0;  /* next frame */
    double d = vertices[0];
    for (;;) {
        while (k + 1 < r1 && frames[k + 1].distance <= d)
            k++;
        struct path2d_sample frame;
        if (d == frames[k].distance)
            frame = frames[k];
        else if (d == frames[k + 1].distance)
            frame = frames[k + 1];
        else
            interpolate(&frames[k], &frames[k + 1], d, &frame);
        int ret = push_column(w, map, p, &frame);
        if (ret < 0)
            return ret;

        while (vertex < p->n && vertices[vertex] <= d)
            vertex++;
        while (sample <= r1 && frames[sample].distance <= d)
            sample++;
        double next = end;
        if (vertex < p->n)
            next = NGLI_MIN(next, vertices[vertex]);
        if (sample <= r1)
            next = NGLI_MIN(next, frames[sample].distance);
        if (!(next > d))
            break;
        d = next;
    }
    return 0;
}

/*
 * The region of a run next to a corner the band on the other side of the
 * corner takes, as half-planes of the run coordinates: on the inner side, past
 * their bisector, along the band on the other side, its frame turned by the
 * corner. Where the path runs straight, the inner sides meet on the bisector.
 */
static void get_overlap(const struct corner *corner, int after, struct half_plane *dst)
{
    const double c = corner->distance;
    const double sign = corner->turn < 0.0 ? -1.0 : 1.0;
    const double ch = cos(corner->turn / 2.0), sh = sin(fabs(corner->turn) / 2.0);
    const double ct = cos(corner->turn), st = sin(corner->turn);
    if (after) {
        /* Along the band before: -(d - c) cos(turn) + s sin(turn) */
        dst[0] = (struct half_plane){-ch, sign * sh, c * ch};
        dst[1] = (struct half_plane){-ct, st, c * ct};
        dst[2] = (struct half_plane){ct, -st, -c * ct + corner->before};
    } else {
        /* Along the band after: (d - c) cos(turn) + s sin(turn) */
        dst[0] = (struct half_plane){ch, sign * sh, -c * ch};
        dst[1] = (struct half_plane){ct, st, -c * ct};
        dst[2] = (struct half_plane){-ct, -st, c * ct + corner->after};
    }
}

#define NB_OVERLAP_PLANES 3
#define MAX_RUN_PIECES (NB_OVERLAP_PLANES * NB_OVERLAP_PLANES)

/*
 * Replace the convex pieces with their parts outside of the intersection of
 * the half-planes, as disjoint convex pieces: outside of the first, inside it
 * and outside of the second, and so on
 */
static void subtract_overlap(struct polygon *pieces, size_t *nb_pieces, const struct half_plane *planes)
{
    struct polygon out[MAX_RUN_PIECES];
    size_t nb_out = 0;
    for (size_t i = 0; i < *nb_pieces; i++) {
        struct polygon inside = pieces[i];
        for (size_t j = 0; j < NB_OVERLAP_PLANES && inside.n; j++) {
            const struct half_plane *h = &planes[j];
            struct polygon outside = inside;
            clip_polygon(&outside, -h->a, -h->b, -h->c);
            clip_polygon(&inside, h->a, h->b, h->c);
            if (outside.n < 3)
                continue;
            ngli_assert(nb_out < NGLI_ARRAY_SIZE(out));
            out[nb_out++] = outside;
        }
    }
    memcpy(pieces, out, nb_out * sizeof(*out));
    *nb_pieces = nb_out;
}

/*
 * The part of the band along the frames [r0, r1] without tangent jump,
 * without what the band covers on the other side of the corners at its ends
 * past their bisectors
 */
static int push_run(struct strip *w, const struct band_map *map, const struct polygon *piece,
                    const struct path2d_sample *frames, size_t r0, size_t r1,
                    const struct corner *before, const struct corner *after)
{
    const double c0 = frames[r0].distance;
    const double c1 = frames[r1].distance;
    if (!(c1 > c0))
        return 0;
    struct polygon pieces[MAX_RUN_PIECES];
    size_t nb_pieces = 1;
    pieces[0] = *piece;
    clip_polygon(&pieces[0], 1.0, 0.0, -c0);
    clip_polygon(&pieces[0], -1.0, 0.0, c1);

    struct half_plane planes[NB_OVERLAP_PLANES];
    if (before) {
        get_overlap(before, 1, planes);
        subtract_overlap(pieces, &nb_pieces, planes);
    }
    if (after) {
        get_overlap(after, 0, planes);
        subtract_overlap(pieces, &nb_pieces, planes);
    }
    for (size_t i = 0; i < nb_pieces; i++) {
        int ret = push_columns(w, map, &pieces[i], frames, r0, r1);
        if (ret < 0)
            return ret;
    }
    return 0;
}

/* The outer side of a band around a jump of the tangent: a round join, the column turning about the corner */
static int push_fan(struct strip *w, const struct band_map *map, const struct polygon *piece,
                    const struct path2d_sample *in, const struct corner *corner)
{
    double lo, hi;
    if (!get_column(piece, in->distance, &lo, &hi))
        return 0;
    if (corner->turn > 0.0)
        hi = NGLI_MIN(hi, 0.0);
    else
        lo = NGLI_MAX(lo, 0.0);
    if (!(hi > lo))
        return 0;

    /* Chords of the outer arc turning as the columns along the path do, at most 90 of them */
    const size_t nb_steps = (size_t)NGLI_MAX(ceil(fabs(corner->turn) / MAX_ANGLE), 1.0);
    const double normal_in[2] = {-in->tangent[1], in->tangent[0]};
    start_strip(w);
    for (size_t i = 0; i <= nb_steps; i++) {
        const double angle = corner->turn * (double)i / (double)nb_steps;
        const double c = cos(angle), sn = sin(angle);
        const double normal[2] = {
            c * normal_in[0] - sn * normal_in[1],
            sn * normal_in[0] + c * normal_in[1],
        };
        struct text2d_band_vertex v0, v1;
        get_vertex(map, in->point, normal, in->distance, lo, &v0);
        get_vertex(map, in->point, normal, in->distance, hi, &v1);
        int ret = push_vertex(w, &v0);
        if (ret < 0)
            return ret;
        ret = push_vertex(w, &v1);
        if (ret < 0)
            return ret;
    }
    return 0;
}

/* First frame of a jump of the tangent from frame i, or the last frame */
static size_t find_corner(const struct path2d_sample *frames, size_t nb_frames, size_t i)
{
    for (; i + 1 < nb_frames; i++)
        if (frames[i + 1].distance == frames[i].distance)
            return i;
    return nb_frames - 1;
}

/* The band of a polygon along the frames of the path, from the first to the last */
static int push_piece(struct text2d_band_path *s, struct strip *w, const struct band_map *map,
                      const struct polygon *piece)
{
    const struct path2d_sample *frames = s->frames.data;
    const size_t nb_frames = s->frames.count;
    double extent[4];
    get_extent(piece, extent);

    struct corner before;
    int has_before = 0;
    size_t r0 = 0;
    for (;;) {
        const size_t r1 = find_corner(frames, nb_frames, r0);
        const int has_after = r1 + 1 < nb_frames;
        struct corner after = {0};
        if (has_after) {
            const size_t r2 = find_corner(frames, nb_frames, r1 + 1);
            const double *t0 = frames[r1].tangent, *t1 = frames[r1 + 1].tangent;
            after = (struct corner){
                .distance = frames[r1].distance,
                .turn     = atan2(get_cross(t0, t1), get_dot(t0, t1)),
                .before   = frames[r1].distance - frames[r0].distance,
                .after    = frames[r2].distance - frames[r1].distance,
            };
        }
        int ret = push_run(w, map, piece, frames, r0, r1, has_before ? &before : NULL, has_after ? &after : NULL);
        if (ret < 0)
            return ret;
        if (!has_after)
            return 0;
        /* Only between the parts of the band on either side */
        if (frames[r1].distance > extent[0] && frames[r1].distance < extent[2]) {
            ret = push_fan(w, map, piece, &frames[r1], &after);
            if (ret < 0)
                return ret;
        }
        before = after;
        has_before = 1;
        r0 = r1 + 1;
    }
}

int ngli_text2d_band_append(struct text2d_band_path *s, const struct ngl_ctx *ctx,
                            const struct ngli_mat4 *modelview, const struct text2d_band_params *params,
                            struct text2d_band_vertex_darray *dst, int *ring)
{
    *ring = 0;
    const float *m = params->matrix;
    const double det = (double)m[0] * m[3] - (double)m[2] * m[1];
    if (!s->contours.count || det == 0.0 || !isfinite(det) || params->spacing == 0.f || !isfinite(params->spacing))
        return 0;

    const float *rect = params->rect;
    const double center[2] = {((double)rect[0] + rect[2]) / 2.0, ((double)rect[1] + rect[3]) / 2.0};
    const double part_center[2] = {
        m[0] * center[0] + m[2] * center[1] + params->offset[0],
        m[1] * center[0] + m[3] * center[1] + params->offset[1],
    };
    struct band_map map = {
        .center      = {center[0], center[1]},
        .part_center = {part_center[0], part_center[1]},
        .distance    = params->distance + params->spacing * (part_center[0] - params->x),
        .spacing     = params->spacing,
        .baseline    = params->baseline,
        .matrix      = {m[0], m[1], m[2], m[3]},
        .inv         = {m[3] / det, -m[1] / det, -m[2] / det, m[0] / det},
        .range       = {-NGLI_TEXT2D_UNBOUNDED, NGLI_TEXT2D_UNBOUNDED},
    };

    /*
     * Around a wrapping path, the distance of the centre of the box within
     * the first turn, exact whatever the distance as fmod is: the samples
     * looked up stay within a turn of the start of the path, and the box shows
     * where its distance lands, as the characters do
     */
    const double length = s->length;
    if (s->wrap) {
        map.distance = fmod(map.distance, length);
        if (map.distance < 0.0)
            map.distance += length;
    }

    struct polygon box;
    double extent[4];
    get_polygon(&map, rect, (const double[]){0.0, 0.0}, &box);
    get_extent(&box, extent);
    for (size_t i = 0; i < 4; i++)
        if (!isfinite(extent[i]))
            return 0;
    if (!(extent[2] > extent[0]))
        return 0;

    struct strip w = {.dst = dst};
    float margin[2] = {0.f, 0.f};
    const size_t last = s->samples.count - 1;
    int ret;
    if (s->wrap) {
        /* Within one turn about the middle of the box, the distance of its centre */
        const double a = map.distance - length / 2.0;
        const double b = map.distance + length / 2.0;
        *ring = extent[2] - extent[0] >= length;

        const double fa = NGLI_MAX(extent[0], a);
        const double fb = NGLI_MIN(extent[2], b);
        if (!(fa < fb))
            return 0;
        ret = build_frames(s, 0, last, fa, fb);
        if (ret < 0)
            return ret;
        grow_margin(s, ctx, modelview, &map, extent[1], extent[3], margin);
        const double grow[2] = {margin[0] + 3.0 * params->blur, margin[1] + 3.0 * params->blur};
        get_polygon(&map, rect, grow, &box);
        get_extent(&box, extent);
        const double pa = NGLI_MAX(extent[0], a);
        const double pb = NGLI_MIN(extent[2], b);
        if (!(pa < pb))
            return 0;
        ret = build_frames(s, 0, last, pa, pb);
        if (ret < 0)
            return ret;
        clip_polygon(&box, 1.0, 0.0, -pa);
        clip_polygon(&box, -1.0, 0.0, pb);
        return push_piece(s, &w, &map, &box);
    }

    /* The margin along the contours under the box */
    int on_path = 0;
    for (size_t i = 0; i < s->contours.count; i++) {
        const struct text2d_band_contour *contour = &s->contours.data[i];
        const double a = NGLI_MAX(extent[0], s->samples.data[contour->first].distance);
        const double b = NGLI_MIN(extent[2], s->samples.data[contour->last].distance);
        if (!(a < b))
            continue;
        ret = build_frames(s, contour->first, contour->last, a, b);
        if (ret < 0)
            return ret;
        grow_margin(s, ctx, modelview, &map, extent[1], extent[3], margin);
        on_path = 1;
    }
    if (!on_path)
        return 0;
    const double grow[2] = {margin[0] + 3.0 * params->blur, margin[1] + 3.0 * params->blur};
    get_polygon(&map, rect, grow, &box);
    get_extent(&box, extent);

    /* Its parts along each contour, cut across at its ends, a pixel past them for the anti-aliasing of the cut */
    float units_per_pixel[2];
    ngli_draw2d_get_units_per_pixel(ctx, modelview, units_per_pixel);
    const double pixel = hypot(units_per_pixel[0], units_per_pixel[1]);
    for (size_t i = 0; i < s->contours.count; i++) {
        const struct text2d_band_contour *contour = &s->contours.data[i];
        const double start = s->samples.data[contour->first].distance;
        const double end = s->samples.data[contour->last].distance;
        const double a = NGLI_MAX(extent[0], start - pixel);
        const double b = NGLI_MIN(extent[2], end + pixel);
        if (!(a < b))
            continue;
        ret = build_frames(s, contour->first, contour->last, a, b);
        if (ret < 0)
            return ret;
        struct polygon piece = box;
        clip_polygon(&piece, 1.0, 0.0, -a);
        clip_polygon(&piece, -1.0, 0.0, b);
        map.range[0] = (float)start;
        map.range[1] = (float)end;
        ret = push_piece(s, &w, &map, &piece);
        if (ret < 0)
            return ret;
    }
    return 0;
}
