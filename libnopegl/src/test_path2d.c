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
#include <stdio.h>
#include <string.h>

#include "nopegl/nopegl.h"
#include "path2d.h"
#include "path2d_boundary.h"
#include "path2d_stroke.h"
#include "path2d_dash.h"
#include "path2d_measure.h"
#include "path2d_trim.h"
#include "libnopeutil/utils.h"

#define PI 3.14159265358979323846

static int nb_failures;

#define CHECK(cond) do {                                                        \
    if (!(cond)) {                                                              \
        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
        nb_failures++;                                                          \
    }                                                                           \
} while (0)

#define CHECK_NEAR(a, b, eps) do {                                              \
    const double a_ = (a), b_ = (b);                                            \
    if (!(fabs(a_ - b_) <= (eps))) {                                            \
        fprintf(stderr, "%s:%d: %s = %.9g, expected %.9g (eps %g)\n",           \
                __FILE__, __LINE__, #a, a_, b_, (double)(eps));                 \
        nb_failures++;                                                          \
    }                                                                           \
} while (0)

/* Verbs as a string: M L Q C Z */
static void get_verbs(const struct path2d *p, char *dst, size_t size)
{
    static const char names[] = "MLQCZ";
    size_t i;
    for (i = 0; i < p->verbs.count && i < size - 1; i++)
        dst[i] = names[p->verbs.data[i]];
    dst[i] = 0;
}

#define CHECK_VERBS(p, expected) do {                                           \
    char verbs_[256];                                                           \
    get_verbs((p), verbs_, sizeof(verbs_));                                     \
    if (strcmp(verbs_, (expected))) {                                           \
        fprintf(stderr, "%s:%d: verbs \"%s\", expected \"%s\"\n",               \
                __FILE__, __LINE__, verbs_, (expected));                        \
        nb_failures++;                                                          \
    }                                                                           \
} while (0)

static void check_points(const struct path2d *p, const float *expected, size_t count, int line)
{
    if (p->points.count != count) {
        fprintf(stderr, "%s:%d: %zu points, expected %zu\n", __FILE__, line, p->points.count, count);
        nb_failures++;
        return;
    }
    for (size_t i = 0; i < count; i++) {
        const struct point *pt = &p->points.data[i];
        if (fabsf(pt->x - expected[2 * i]) > 1e-5f || fabsf(pt->y - expected[2 * i + 1]) > 1e-5f) {
            fprintf(stderr, "%s:%d: point %zu is (%g, %g), expected (%g, %g)\n", __FILE__, line, i,
                    pt->x, pt->y, expected[2 * i], expected[2 * i + 1]);
            nb_failures++;
        }
    }
}

#define CHECK_POINTS(p, ...) do {                                               \
    const float expected_[] = {__VA_ARGS__};                                    \
    check_points((p), expected_, NGLI_ARRAY_SIZE(expected_) / 2, __LINE__);       \
} while (0)

/* Signed area enclosed by closed quadratic curves (Green's theorem) */
static double quads_area(const struct path2d_quad_darray *quads)
{
    double area = 0.0;
    for (size_t i = 0; i < quads->count; i++) {
        const struct path2d_quad *q = &quads->data[i];
        const double c01 = (double)q->p0.x * q->p1.y - (double)q->p1.x * q->p0.y;
        const double c12 = (double)q->p1.x * q->p2.y - (double)q->p2.x * q->p1.y;
        const double c02 = (double)q->p0.x * q->p2.y - (double)q->p2.x * q->p0.y;
        area += (2.0 * c01 + 2.0 * c12 + c02) / 6.0;
    }
    return area;
}

static double fill_area(const struct path2d *p, float tolerance)
{
    struct path2d_quad_darray quads = {0};
    CHECK(ngli_path2d_get_fill_quads(p, tolerance, &quads) == 0);
    const double area = quads_area(&quads);
    ngli_darray_reset(&quads);
    return area;
}

/* Every curve starts where the previous one ends, and contours close */
static int is_watertight(const struct path2d_quad_darray *quads)
{
    struct point start = {0};
    for (size_t i = 0; i < quads->count; i++) {
        const struct path2d_quad *q = &quads->data[i];
        if (i == 0)
            start = q->p0;
        else if (q->p0.x != quads->data[i - 1].p2.x || q->p0.y != quads->data[i - 1].p2.y)
            start = q->p0; /* new contour: the previous one must be closed */
        if (i + 1 == quads->count ||
            quads->data[i + 1].p0.x != q->p2.x || quads->data[i + 1].p0.y != q->p2.y) {
            if (q->p2.x != start.x || q->p2.y != start.y)
                return 0;
        }
    }
    return 1;
}

static void test_builder(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    /* A line on an empty path starts at the origin */
    CHECK(ngli_path2d_line_to(&p, 10.f, 0.f) == 0);
    CHECK_VERBS(&p, "ML");
    CHECK_POINTS(&p, 0.f, 0.f, 10.f, 0.f);

    /* A move after a move replaces it */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_move_to(&p, 1.f, 1.f) == 0);
    CHECK(ngli_path2d_move_to(&p, 2.f, 2.f) == 0);
    CHECK(ngli_path2d_line_to(&p, 3.f, 2.f) == 0);
    CHECK_VERBS(&p, "ML");
    CHECK_POINTS(&p, 2.f, 2.f, 3.f, 2.f);

    /* Drawing after a close starts at the closed contour start */
    CHECK(ngli_path2d_close(&p) == 0);
    CHECK(ngli_path2d_close(&p) == 0); /* no-op */
    struct point last;
    CHECK(ngli_path2d_get_last_point(&p, &last));
    CHECK(last.x == 2.f && last.y == 2.f);
    CHECK(ngli_path2d_line_to(&p, 2.f, 5.f) == 0);
    CHECK_VERBS(&p, "MLZML");
    CHECK_POINTS(&p, 2.f, 2.f, 3.f, 2.f, 2.f, 2.f, 2.f, 5.f);

    /* Copy and append */
    struct path2d q;
    ngli_path2d_init(&q);
    CHECK(ngli_path2d_copy(&q, &p) == 0);
    CHECK(ngli_path2d_append(&q, &p) == 0);
    CHECK_VERBS(&q, "MLZMLMLZML");
    CHECK(ngli_path2d_line_to(&q, 0.f, 0.f) == 0);
    CHECK_VERBS(&q, "MLZMLMLZMLL");

    /* Transform */
    const float m[] = {2.f, 0.f, 0.f, 3.f, 1.f, -1.f};
    ngli_path2d_transform(&p, m);
    CHECK_POINTS(&p, 5.f, 5.f, 7.f, 5.f, 5.f, 5.f, 5.f, 14.f);

    ngli_path2d_reset(&q);
    ngli_path2d_reset(&p);
    CHECK(ngli_path2d_is_empty(&p));
}

static int parse(struct path2d *p, const char *svg)
{
    ngli_path2d_clear(p);
    return ngli_path2d_add_svg(p, svg);
}

static void test_svg(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    CHECK(parse(&p, "") == 0);
    CHECK(ngli_path2d_is_empty(&p));
    CHECK(parse(&p, "  \t\n") == 0);
    CHECK(ngli_path2d_is_empty(&p));

    /* Implicit linetos after a moveto, absolute and relative */
    CHECK(parse(&p, "M10 20 30 40") == 0);
    CHECK_VERBS(&p, "ML");
    CHECK_POINTS(&p, 10.f, 20.f, 30.f, 40.f);
    CHECK(parse(&p, "m10 20 5 5 l1 1") == 0);
    CHECK_POINTS(&p, 10.f, 20.f, 15.f, 25.f, 16.f, 26.f);

    /* Compact numbers: signs and dots separate numbers */
    CHECK(parse(&p, "M.5.5L-1-1h1.5e1v-2E-1") == 0);
    CHECK_POINTS(&p, .5f, .5f, -1.f, -1.f, 14.f, -1.f, 14.f, -1.2f);
    CHECK(parse(&p, "M 1,2 , 3 4") == 0);
    CHECK_POINTS(&p, 1.f, 2.f, 3.f, 4.f);

    /* Relative coordinates after a close start at the contour start */
    CHECK(parse(&p, "M10 10 l10 0 z l0 10") == 0);
    CHECK_VERBS(&p, "MLZML");
    CHECK_POINTS(&p, 10.f, 10.f, 20.f, 10.f, 10.f, 10.f, 10.f, 20.f);
    CHECK(parse(&p, "M0 0 L1 0 Z M5 5 Z") == 0);
    CHECK_VERBS(&p, "MLZMZ");

    /* Smooth curves reflect the previous control point */
    CHECK(parse(&p, "M0 0 C0 10 10 10 10 0 S20 -10 20 0") == 0);
    CHECK_VERBS(&p, "MCC");
    CHECK_POINTS(&p, 0.f, 0.f, 0.f, 10.f, 10.f, 10.f, 10.f, 0.f, 10.f, -10.f, 20.f, -10.f, 20.f, 0.f);
    CHECK(parse(&p, "M0 0 S10 10 20 0") == 0); /* no previous cubic */
    CHECK_POINTS(&p, 0.f, 0.f, 0.f, 0.f, 10.f, 10.f, 20.f, 0.f);
    CHECK(parse(&p, "M0 0 Q5 10 10 0 T20 0 t10 0") == 0);
    CHECK_VERBS(&p, "MQQQ");
    CHECK_POINTS(&p, 0.f, 0.f, 5.f, 10.f, 10.f, 0.f, 15.f, -10.f, 20.f, 0.f, 25.f, 10.f, 30.f, 0.f);
    CHECK(parse(&p, "M0 0 L10 0 T20 0") == 0); /* no previous quad */
    CHECK_POINTS(&p, 0.f, 0.f, 10.f, 0.f, 10.f, 0.f, 20.f, 0.f);

    /* Arcs: compact flags, zero radius, same endpoints */
    CHECK(parse(&p, "M0 0a10 10 0 0120 0") == 0);
    float b[4];
    CHECK(ngli_path2d_get_bounds(&p, b));
    CHECK_NEAR(b[0], 0.0, 1e-4);
    CHECK_NEAR(b[1], -10.0, 1e-4);
    CHECK_NEAR(b[2], 20.0, 1e-4);
    CHECK_NEAR(b[3], 0.0, 1e-4);
    CHECK(p.points.data[p.points.count - 1].x == 20.f && p.points.data[p.points.count - 1].y == 0.f);
    CHECK(parse(&p, "M0 0 A0 10 0 0 1 20 0") == 0);
    CHECK_VERBS(&p, "ML");
    CHECK(parse(&p, "M5 5 A10 10 0 0 1 5 5") == 0);
    CHECK_VERBS(&p, "M");

    /* Invalid data */
    const char *invalid[] = {
        "L10 10", "M10", "M10 10 L", "M10 10,", "M10 10 L10 10, Z", "M10 10 X 5",
        "M1e 2", "M1 2 A1 1 0 2 0 5 5", "M- 1", "M1 2 Z 3 4", "M0x10 0", "Mnan 0",
        "M1e100 0", ",M1 1", "M 1 1 L 2,,3",
    };
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(invalid); i++) {
        const int ret = parse(&p, invalid[i]);
        if (ret != NGL_ERROR_INVALID_DATA) {
            fprintf(stderr, "\"%s\" was accepted\n", invalid[i]);
            nb_failures++;
        }
    }

    /* The contours before an error are kept */
    CHECK(parse(&p, "M0 0 L1 1 L") == NGL_ERROR_INVALID_DATA);
    CHECK_VERBS(&p, "ML");

    ngli_path2d_reset(&p);
}

static void test_arc(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    /* Radii too small to reach the endpoint are scaled up: half circle */
    CHECK(ngli_path2d_move_to(&p, 0.f, 0.f) == 0);
    CHECK(ngli_path2d_arc_to(&p, 1.f, 1.f, 0.f, 0, 0, 20.f, 0.f) == 0);
    CHECK(ngli_path2d_close(&p) == 0);
    /* sweep 0: counter-clockwise on screen, through (10, 10) */
    float b[4];
    CHECK(ngli_path2d_get_bounds(&p, b));
    CHECK_NEAR(b[3], 10.0, 1e-4);
    CHECK_NEAR(fill_area(&p, 1e-3f), -PI * 100.0 / 2.0, 1e-2);

    /* Large arc of a rotated ellipse: 3/4 of it plus the chord */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_move_to(&p, 10.f, 0.f) == 0);
    CHECK(ngli_path2d_arc_to(&p, 10.f, 5.f, 90.f, 1, 1, 0.f, -10.f) == 0);
    struct point last;
    CHECK(ngli_path2d_get_last_point(&p, &last));
    CHECK(last.x == 0.f && last.y == -10.f);

    /* Non-finite parameters: no arc, the contour goes straight to the end */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_move_to(&p, 0.f, 0.f) == 0);
    CHECK(ngli_path2d_arc_to(&p, NAN, 5.f, 0.f, 0, 1, 10.f, 0.f) == 0);
    CHECK_VERBS(&p, "ML");
    CHECK_POINTS(&p, 0.f, 0.f, 10.f, 0.f);

    ngli_path2d_reset(&p);
}

static void test_rect(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    const float rect[] = {10.f, 20.f, 100.f, 50.f};
    CHECK(ngli_path2d_add_rect(&p, rect, NULL, NGLI_PATH2D_DIRECTION_CW) == 0);
    CHECK_VERBS(&p, "MLLLZ");
    CHECK_POINTS(&p, 10.f, 20.f, 110.f, 20.f, 110.f, 70.f, 10.f, 70.f);
    CHECK_NEAR(fill_area(&p, 1e-3f), 5000.0, 1e-3);

    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_rect(&p, rect, NULL, NGLI_PATH2D_DIRECTION_CCW) == 0);
    CHECK_VERBS(&p, "MLLLZ");
    CHECK_POINTS(&p, 10.f, 20.f, 10.f, 70.f, 110.f, 70.f, 110.f, 20.f);
    CHECK_NEAR(fill_area(&p, 1e-3f), -5000.0, 1e-3);

    /* Rounded corners */
    const float radii[] = {10.f, 10.f, 10.f, 10.f, 10.f, 10.f, 10.f, 10.f};
    const double rounded_area = 5000.0 - (4.0 - PI) * 100.0;
    const enum path2d_direction dirs[] = {NGLI_PATH2D_DIRECTION_CW, NGLI_PATH2D_DIRECTION_CCW};
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(dirs); i++) {
        const enum path2d_direction dir = dirs[i];
        ngli_path2d_clear(&p);
        CHECK(ngli_path2d_add_rect(&p, rect, radii, dir) == 0);
        CHECK_VERBS(&p, dir == NGLI_PATH2D_DIRECTION_CW ? "MLCCLCCLCCLCCZ" : "MCCLCCLCCLCCZ");
        CHECK_NEAR(fill_area(&p, 1e-4f), dir == NGLI_PATH2D_DIRECTION_CW ? rounded_area : -rounded_area, 1e-2);
        float b[4];
        CHECK(ngli_path2d_get_bounds(&p, b));
        CHECK_NEAR(b[0], 10.0, 1e-4);
        CHECK_NEAR(b[1], 20.0, 1e-4);
        CHECK_NEAR(b[2], 110.0, 1e-4);
        CHECK_NEAR(b[3], 70.0, 1e-4);
    }

    /* Radii larger than the sides are scaled down together: a pill */
    const float big[] = {40.f, 40.f, 40.f, 40.f, 40.f, 40.f, 40.f, 40.f};
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_rect(&p, rect, big, NGLI_PATH2D_DIRECTION_CW) == 0);
    CHECK_VERBS(&p, "MLCCCCLCCCCZ");
    CHECK_NEAR(fill_area(&p, 1e-4f), 50.0 * 50.0 + PI * 25.0 * 25.0, 1e-2);

    /* Mixed sharp and rounded corners, elliptical radii */
    const float mixed[] = {0.f, 0.f, 20.f, 10.f, 0.f, 5.f, 10.f, 10.f};
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_rect(&p, rect, mixed, NGLI_PATH2D_DIRECTION_CW) == 0);
    CHECK_VERBS(&p, "MLCCLLCCZ");
    CHECK_NEAR(fill_area(&p, 1e-4f), 5000.0 - (1.0 - PI / 4.0) * (200.0 + 100.0), 1e-2);
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_rect(&p, rect, mixed, NGLI_PATH2D_DIRECTION_CCW) == 0);
    CHECK_VERBS(&p, "MLCCLLCCZ");
    CHECK_NEAR(fill_area(&p, 1e-4f), -(5000.0 - (1.0 - PI / 4.0) * (200.0 + 100.0)), 1e-2);

    /* Empty rects add nothing */
    const float empty[] = {0.f, 0.f, 0.f, 10.f};
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_rect(&p, empty, NULL, NGLI_PATH2D_DIRECTION_CW) == 0);
    CHECK(ngli_path2d_is_empty(&p));

    ngli_path2d_reset(&p);
}

static void test_ellipse(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    const float c[] = {50.f, 40.f};
    const float r[] = {30.f, 20.f};
    CHECK(ngli_path2d_add_ellipse(&p, c, r, 0.f, 360.f, NGLI_PATH2D_ARC_MODE_OPEN) == 0);
    CHECK_VERBS(&p, "MCCCCCCCCZ");
    CHECK_NEAR(fill_area(&p, 1e-4f), PI * 30.0 * 20.0, 1e-2);
    float b[4];
    CHECK(ngli_path2d_get_bounds(&p, b));
    CHECK_NEAR(b[0], 20.0, 1e-4);
    CHECK_NEAR(b[1], 20.0, 1e-4);
    CHECK_NEAR(b[2], 80.0, 1e-4);
    CHECK_NEAR(b[3], 60.0, 1e-4);

    /* Arc radial error below 5e-6 radius */
    struct path2d_quad_darray quads = {0};
    const float cr[] = {0.f, 0.f};
    const float rr[] = {1000.f, 1000.f};
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_ellipse(&p, cr, rr, 0.f, -360.f, NGLI_PATH2D_ARC_MODE_PIE) == 0);
    CHECK(ngli_path2d_get_fill_quads(&p, 1e-4f, &quads) == 0);
    CHECK(is_watertight(&quads));
    double max_err = 0.0;
    for (size_t i = 0; i < quads.count; i++) {
        const struct path2d_quad *q = &quads.data[i];
        for (int k = 0; k <= 8; k++) {
            const double t = k / 8.0, mt = 1.0 - t;
            const double x = mt * mt * q->p0.x + 2.0 * mt * t * q->p1.x + t * t * q->p2.x;
            const double y = mt * mt * q->p0.y + 2.0 * mt * t * q->p1.y + t * t * q->p2.y;
            max_err = NGLI_MAX(max_err, fabs(sqrt(x * x + y * y) - 1000.0));
        }
    }
    CHECK(max_err < 5e-3);
    CHECK_NEAR(quads_area(&quads) / (-PI * 1e6), 1.0, 1e-5);
    ngli_darray_reset(&quads);

    /* Open arc and pie slice */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_ellipse(&p, c, r, -90.f, 90.f, NGLI_PATH2D_ARC_MODE_OPEN) == 0);
    CHECK_VERBS(&p, "MCC");
    CHECK(p.points.data[0].x == 50.f && p.points.data[0].y == 20.f);
    CHECK(p.points.data[6].x == 80.f && p.points.data[6].y == 40.f);
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_ellipse(&p, c, r, 0.f, 90.f, NGLI_PATH2D_ARC_MODE_PIE) == 0);
    CHECK_VERBS(&p, "MLCCZ");
    CHECK_NEAR(fill_area(&p, 1e-4f), PI * 30.0 * 20.0 / 4.0, 1e-2);
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_ellipse(&p, c, r, 0.f, 90.f, NGLI_PATH2D_ARC_MODE_CHORD) == 0);
    CHECK_VERBS(&p, "MCCZ");
    CHECK_NEAR(fill_area(&p, 1e-4f), PI * 30.0 * 20.0 / 4.0 - 30.0 * 20.0 / 2.0, 1e-2);

    ngli_path2d_reset(&p);
}

static void test_polystar(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    /* Square polygon: first point at the top */
    const struct path2d_polystar square = {
        .center = {0.f, 0.f}, .nb_points = 4, .outer_radius = 10.f,
    };
    CHECK(ngli_path2d_add_polystar(&p, &square) == 0);
    CHECK_VERBS(&p, "MLLLZ");
    CHECK_POINTS(&p, 0.f, -10.f, 10.f, 0.f, 0.f, 10.f, -10.f, 0.f);
    CHECK_NEAR(fill_area(&p, 1e-4f), 200.0, 1e-3);

    /* Star: alternating outer and inner vertices */
    const struct path2d_polystar star = {
        .center = {0.f, 0.f}, .star = 1, .nb_points = 5,
        .outer_radius = 10.f, .inner_radius = 4.f, .direction = NGLI_PATH2D_DIRECTION_CCW,
    };
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_polystar(&p, &star) == 0);
    CHECK_VERBS(&p, "MLLLLLLLLLZ");
    const double star_area = 5.0 * 10.0 * 4.0 * sin(PI / 5.0);
    CHECK_NEAR(fill_area(&p, 1e-4f), -star_area, 1e-3);

    /* Full roundness approximates the circle */
    const struct path2d_polystar round = {
        .center = {0.f, 0.f}, .nb_points = 4, .outer_radius = 10.f, .outer_roundness = 1.f,
    };
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_polystar(&p, &round) == 0);
    CHECK_VERBS(&p, "MCCCCZ");
    const double area = fill_area(&p, 1e-4f);
    CHECK(area > 200.0 && area < PI * 100.0);

    ngli_path2d_reset(&p);
}

static void test_bounds_and_quads(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    float b[4];
    CHECK(!ngli_path2d_get_bounds(&p, b));

    /* Tight bounds include the curve extrema, not the control points */
    CHECK(parse(&p, "M0 0 C0 -10 10 -10 10 0 Q15 10 20 0") == 0);
    CHECK(ngli_path2d_get_bounds(&p, b));
    CHECK_NEAR(b[0], 0.0, 1e-5);
    CHECK_NEAR(b[1], -7.5, 1e-5);
    CHECK_NEAR(b[2], 20.0, 1e-5);
    CHECK_NEAR(b[3], 5.0, 1e-5);

    /* Fill quads close every contour and keep curves connected */
    struct path2d_quad_darray quads = {0};
    CHECK(parse(&p, "M0 0 L10 0 L10 10 M20 20 C30 0 40 40 50 20 Z M0 0") == 0);
    CHECK(ngli_path2d_get_fill_quads(&p, 1e-3f, &quads) == 0);
    CHECK(is_watertight(&quads));
    CHECK(quads.count > 4);
    CHECK_NEAR(quads.data[0].p1.x, 5.0, 0.0); /* lines are degree elevated */
    CHECK_NEAR(quads_area(&quads), 50.0 + 0.0, 1e-3);
    ngli_darray_reset(&quads);

    ngli_path2d_reset(&p);
}

struct stroke_stats {
    size_t nb_curves, nb_disks, nb_miters, nb_bevels, nb_caps, nb_squares;
    size_t nb_soft_starts, nb_soft_ends;
    int bad_tangent;   /* not a unit vector */
    int bad_seam;      /* a join or cap not sharing the point and tangent of its curves */
};

static int is_unit(struct point t)
{
    return fabsf(t.x * t.x + t.y * t.y - 1.f) < 1e-5f;
}

static int same_point(struct point a, struct point b)
{
    return a.x == b.x && a.y == b.y;
}

static int has_curve_end(const struct path2d_stroke_element_darray *elements, struct point p, struct point t, int end)
{
    for (size_t i = 0; i < elements->count; i++) {
        const struct path2d_stroke_element *e = &elements->data[i];
        if (e->shape != NGLI_PATH2D_STROKE_SHAPE_CURVE)
            continue;
        if (same_point(e->p[end ? 2 : 0], p) && same_point(e->t[end ? 1 : 0], t))
            return 1;
    }
    return 0;
}

static struct stroke_stats stroke_svg(const char *svg, enum path2d_cap cap, enum path2d_join join,
                                      float miter_limit, struct path2d_stroke_element_darray *elements)
{
    struct stroke_stats st = {0};
    struct path2d p;
    ngli_path2d_init(&p);
    CHECK(ngli_path2d_add_svg(&p, svg) == 0);
    const struct path2d_stroke_params params = {
        .width = 2.f, .cap = cap, .join = join, .miter_limit = miter_limit,
    };
    ngli_darray_clear(elements);
    CHECK(ngli_path2d_stroke(&p, &params, 1e-2f, elements) == 0);
    ngli_path2d_reset(&p);

    for (size_t i = 0; i < elements->count; i++) {
        const struct path2d_stroke_element *e = &elements->data[i];
        switch (e->shape) {
        case NGLI_PATH2D_STROKE_SHAPE_CURVE:
            st.nb_curves++;
            st.nb_soft_starts += !!(e->flags & NGLI_PATH2D_STROKE_SOFT_START);
            st.nb_soft_ends += !!(e->flags & NGLI_PATH2D_STROKE_SOFT_END);
            st.bad_tangent |= !is_unit(e->t[0]) || !is_unit(e->t[1]);
            /* A bevel is shared by the curve ending at the vertex and the one starting there */
            if (e->flags & NGLI_PATH2D_STROKE_BEVEL_END) {
                st.nb_bevels++;
                st.bad_seam |= !has_curve_end(elements, e->p[2], e->t[3], 0);
            }
            if (e->flags & NGLI_PATH2D_STROKE_BEVEL_START)
                st.bad_seam |= !has_curve_end(elements, e->p[0], e->t[2], 1);
            break;
        case NGLI_PATH2D_STROKE_SHAPE_DISK:
            st.nb_disks++;
            break;
        case NGLI_PATH2D_STROKE_SHAPE_JOIN:
            st.nb_miters++;
            st.bad_seam |= !has_curve_end(elements, e->p[0], e->t[0], 1) ||
                           !has_curve_end(elements, e->p[0], e->t[1], 0);
            break;
        case NGLI_PATH2D_STROKE_SHAPE_CAP: {
            st.nb_caps++;
            /* The end cap continues the last curve, the start cap the first, reversed */
            const struct point rt = {-e->t[0].x, -e->t[0].y};
            st.bad_seam |= !has_curve_end(elements, e->p[0], e->t[0], 1) &&
                           !has_curve_end(elements, e->p[0], rt, 0);
            break;
        }
        case NGLI_PATH2D_STROKE_SHAPE_SQUARE:
            st.nb_squares++;
            break;
        }
    }

    /* Consecutive curves share the vertex, and the tangent where smooth */
    for (size_t i = 1; i < elements->count; i++) {
        const struct path2d_stroke_element *a = &elements->data[i - 1];
        const struct path2d_stroke_element *b = &elements->data[i];
        if (a->shape != NGLI_PATH2D_STROKE_SHAPE_CURVE || b->shape != NGLI_PATH2D_STROKE_SHAPE_CURVE ||
            !same_point(a->p[2], b->p[0]))
            continue;
        const float c = a->t[1].x * b->t[0].y - a->t[1].y * b->t[0].x;
        if (fabsf(c) < 1e-4f && a->t[1].x * b->t[0].x + a->t[1].y * b->t[0].y > 0.f)
            st.bad_seam |= !same_point(a->t[1], b->t[0]);
    }
    return st;
}

static void test_stroke(void)
{
    struct path2d_stroke_element_darray e = {0};
    struct stroke_stats st;

    /* Open polyline, butt caps, miter join: soft ends, the join between */
    st = stroke_svg("M0 0 L10 0 L10 10", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_curves == 2 && st.nb_miters == 1 && st.nb_disks == 0 && st.nb_caps == 0);
    CHECK(st.nb_soft_starts == 1 && st.nb_soft_ends == 1 && !st.bad_tangent && !st.bad_seam);
    CHECK(e.data[0].flags == NGLI_PATH2D_STROKE_SOFT_START && e.data[1].flags == NGLI_PATH2D_STROKE_SOFT_END);
    CHECK(e.data[2].p[0].x == 10.f && e.data[2].p[0].y == 0.f);
    CHECK(e.data[2].t[0].x == 1.f && e.data[2].t[0].y == 0.f && e.data[2].t[1].x == 0.f && e.data[2].t[1].y == 1.f);

    /* Round join and caps */
    st = stroke_svg("M0 0 L10 0 L10 10", NGLI_PATH2D_CAP_ROUND, NGLI_PATH2D_JOIN_ROUND, 4.f, &e);
    CHECK(st.nb_curves == 2 && st.nb_disks == 3 && st.nb_miters + st.nb_bevels == 0);
    CHECK(st.nb_soft_starts == 0 && st.nb_soft_ends == 0);

    /* Square caps, bevel join: the curves extend into the bevel */
    st = stroke_svg("M0 0 L10 0 L10 10", NGLI_PATH2D_CAP_SQUARE, NGLI_PATH2D_JOIN_BEVEL, 4.f, &e);
    CHECK(st.nb_curves == 2 && st.nb_bevels == 1 && st.nb_miters == 0 && st.nb_caps == 2 && !st.bad_seam);
    CHECK(e.data[0].flags == NGLI_PATH2D_STROKE_BEVEL_END && e.data[1].flags == NGLI_PATH2D_STROKE_BEVEL_START);
    const struct path2d_stroke_element *start_cap = &e.data[2];
    CHECK(start_cap->shape == NGLI_PATH2D_STROKE_SHAPE_CAP && start_cap->t[0].x == -1.f);

    /* Miter limit: a 10 degrees angle needs a ratio of about 11.5 */
    const char *sharp = "M0 0 L100 0 L1.5192247 17.364818";
    st = stroke_svg(sharp, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_bevels == 1 && st.nb_miters == 0);
    st = stroke_svg(sharp, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 12.f, &e);
    CHECK(st.nb_bevels == 0 && st.nb_miters == 1 && !st.bad_seam);

    /* Closed contour: joins everywhere, no cap */
    st = stroke_svg("M0 0 L10 0 L10 10 L0 10 Z", NGLI_PATH2D_CAP_ROUND, NGLI_PATH2D_JOIN_BEVEL, 4.f, &e);
    CHECK(st.nb_curves == 4 && st.nb_bevels == 4 && st.nb_disks == 0 && st.nb_caps == 0);
    CHECK(st.nb_soft_starts == 0 && st.nb_soft_ends == 0 && !st.bad_seam);
    st = stroke_svg("M0 0 L10 0 L10 10 L0 0 Z", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_ROUND, 4.f, &e);
    CHECK(st.nb_curves == 3 && st.nb_disks == 3);

    /* Closed smooth contour: the closing vertex shares its tangent too */
    st = stroke_svg("M150 100 A50 50 0 0 1 50 100 A50 50 0 0 1 150 100 Z", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_curves > 4 && st.nb_miters + st.nb_bevels == 0 && !st.bad_seam);
    const struct path2d_stroke_element *first = &e.data[0], *last = &e.data[st.nb_curves - 1];
    CHECK(same_point(first->t[0], last->t[1]));

    /* Zero-length contours: dots with round and square caps only */
    st = stroke_svg("M5 5 Z", NGLI_PATH2D_CAP_ROUND, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_disks == 1 && e.count == 1);
    CHECK(e.data[0].p[0].x == 5.f && e.data[0].p[0].y == 5.f);
    st = stroke_svg("M5 5 L5 5", NGLI_PATH2D_CAP_SQUARE, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_squares == 1 && e.count == 1);
    st = stroke_svg("M5 5 Z", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(e.count == 0);
    st = stroke_svg("M5 5 M0 0 L1 0", NGLI_PATH2D_CAP_ROUND, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_curves == 1 && st.nb_disks == 2); /* a lone moveto is not a contour */

    /* Collinear continuation needs no join, a U-turn only a round one */
    st = stroke_svg("M0 0 L5 0 L10 0", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_curves == 2 && st.nb_miters + st.nb_bevels == 0 && !st.bad_seam);
    st = stroke_svg("M0 0 L10 0 L0 0", NGLI_PATH2D_CAP_ROUND, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_curves == 2 && st.nb_miters + st.nb_bevels == 0 && st.nb_disks == 2);
    CHECK(e.data[0].flags == NGLI_PATH2D_STROKE_SOFT_END && e.data[1].flags == NGLI_PATH2D_STROKE_SOFT_START);
    st = stroke_svg("M0 0 L10 0 L0 0", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_ROUND, 4.f, &e);
    CHECK(st.nb_disks == 1);

    /* Cubics become curves, soft only at the contour ends */
    st = stroke_svg("M0 0 C0 -50 100 -50 100 0", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER, 4.f, &e);
    CHECK(st.nb_curves >= 2 && st.nb_soft_starts == 1 && st.nb_soft_ends == 1);
    CHECK(!st.bad_tangent && !st.bad_seam);

    /* No width, no stroke */
    struct path2d p;
    ngli_path2d_init(&p);
    CHECK(ngli_path2d_add_svg(&p, "M0 0 L10 0") == 0);
    const struct path2d_stroke_params params = {.width = 0.f};
    ngli_darray_clear(&e);
    CHECK(ngli_path2d_stroke(&p, &params, 1e-2f, &e) == 0 && e.count == 0);
    ngli_path2d_reset(&p);

    ngli_darray_reset(&e);
}

/* Every curve ends where another one starts */
static int is_closed(const struct path2d_quad_darray *quads, float eps)
{
    for (size_t i = 0; i < quads->count; i++) {
        const struct point e = quads->data[i].p2;
        int found = 0;
        for (size_t j = 0; j < quads->count && !found; j++) {
            const struct point s = quads->data[j].p0;
            found = fabsf(s.x - e.x) <= eps && fabsf(s.y - e.y) <= eps;
        }
        if (!found)
            return 0;
    }
    return 1;
}

static void add_svg_region(struct path2d_boundary *b, const char *svg, int set)
{
    struct path2d p;
    ngli_path2d_init(&p);
    struct path2d_quad_darray quads = {0};
    CHECK(ngli_path2d_add_svg(&p, svg) == 0);
    CHECK(ngli_path2d_get_fill_quads(&p, 1e-3f, &quads) == 0);
    CHECK(ngli_path2d_boundary_add_region(b, quads.data, quads.count, set) == 0);
    ngli_darray_reset(&quads);
    ngli_path2d_reset(&p);
}

/* Area of the boundary of the regions of SVG paths, svg2 in the set 1 */
static double boundary_area(const char *svg0, const char *svg1, const char *svg2, enum path2d_boundary_op op,
                            size_t *nb_curves)
{
    struct path2d_boundary b = {0};
    struct path2d_quad_darray dst = {0};
    add_svg_region(&b, svg0, 0);
    if (svg1)
        add_svg_region(&b, svg1, 0);
    if (svg2)
        add_svg_region(&b, svg2, 1);
    CHECK(ngli_path2d_boundary_get(&b, op, &dst) == 0);
    CHECK(is_closed(&dst, 1e-4f));
    const double area = quads_area(&dst);
    if (nb_curves)
        *nb_curves = dst.count;
    ngli_darray_reset(&dst);
    ngli_path2d_boundary_reset(&b);
    return area;
}

static void test_boundary(void)
{
    const char *a = "M0 0 L10 0 L10 10 L0 10 Z";
    const char *b = "M5 5 L15 5 L15 15 L5 15 Z";
    const char *b_reversed = "M5 5 L5 15 L15 15 L15 5 Z";
    size_t n;

    /* Apart or alone, the curves are unchanged */
    const char *apart = "M0 0 L10 0 L10 10 L0 10 Z M20 0 L30 0 L30 10 L20 10 Z";
    CHECK_NEAR(boundary_area(apart, NULL, NULL, NGLI_PATH2D_BOUNDARY_OP_UNION, &n), 200.0, 1e-3);
    CHECK(n == 8);

    /* Overlapping contours of one region: nonzero rule */
    char svg[256];
    snprintf(svg, sizeof(svg), "%s %s", a, b);
    CHECK_NEAR(fabs(boundary_area(svg, NULL, NULL, NGLI_PATH2D_BOUNDARY_OP_UNION, &n)), 175.0, 1e-3);
    CHECK(n == 8);
    snprintf(svg, sizeof(svg), "%s %s", a, b_reversed);
    CHECK_NEAR(fabs(boundary_area(svg, NULL, NULL, NGLI_PATH2D_BOUNDARY_OP_UNION, NULL)), 150.0, 1e-3);
    snprintf(svg, sizeof(svg), "%s M2 2 L8 2 L8 8 L2 8 Z", a);
    CHECK_NEAR(fabs(boundary_area(svg, NULL, NULL, NGLI_PATH2D_BOUNDARY_OP_UNION, &n)), 100.0, 1e-3);
    CHECK(n == 4);

    /* Regions unite whatever their orientations */
    CHECK_NEAR(fabs(boundary_area(a, b_reversed, NULL, NGLI_PATH2D_BOUNDARY_OP_UNION, NULL)), 175.0, 1e-3);

    /* Edges coincident within rounding bound the union once */
    const char *c = "M5 5 L15 5 L15 10.000001 L5 10.000001 Z";
    CHECK_NEAR(fabs(boundary_area(a, c, NULL, NGLI_PATH2D_BOUNDARY_OP_UNION, NULL)), 125.0, 1e-3);

    /* Combined with the second set */
    CHECK_NEAR(fabs(boundary_area(a, NULL, b_reversed, NGLI_PATH2D_BOUNDARY_OP_INTERSECT, NULL)), 25.0, 1e-3);
    CHECK_NEAR(fabs(boundary_area(a, NULL, b, NGLI_PATH2D_BOUNDARY_OP_SUBTRACT, NULL)), 75.0, 1e-3);
    CHECK_NEAR(fabs(boundary_area(a, NULL, "M20 20 L30 20 L30 30 Z", NGLI_PATH2D_BOUNDARY_OP_INTERSECT, &n)), 0.0, 1e-3);
    CHECK(n == 0);
}

/* Area of the boundary of the stroke regions, the width 2 */
static double stroke_region_area(const char *svg, enum path2d_cap cap, enum path2d_join join)
{
    struct path2d_stroke_element_darray e = {0};
    stroke_svg(svg, cap, join, 4.f, &e);
    struct path2d_boundary b = {0};
    struct path2d_quad_darray dst = {0};
    CHECK(ngli_path2d_stroke_add_regions(e.data, e.count, 1.f, 1e-4f, &b) == 0);
    CHECK(ngli_path2d_boundary_get(&b, NGLI_PATH2D_BOUNDARY_OP_UNION, &dst) == 0);
    CHECK(is_closed(&dst, 1e-4f));
    const double area = fabs(quads_area(&dst));
    ngli_darray_reset(&dst);
    ngli_path2d_boundary_reset(&b);
    ngli_darray_reset(&e);
    return area;
}

/* Area of the boundary of the stroke regions inside the fill of the path, the width 2 */
static double inside_stroke_region_area(const char *svg)
{
    struct path2d_stroke_element_darray e = {0};
    stroke_svg(svg, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_ROUND, 4.f, &e);
    struct path2d_boundary b = {0};
    struct path2d_quad_darray dst = {0};
    CHECK(ngli_path2d_stroke_add_regions(e.data, e.count, 1.f, 1e-4f, &b) == 0);
    add_svg_region(&b, svg, 1);
    CHECK(ngli_path2d_boundary_get(&b, NGLI_PATH2D_BOUNDARY_OP_INTERSECT, &dst) == 0);
    CHECK(is_closed(&dst, 1e-4f));
    const double area = fabs(quads_area(&dst));
    ngli_darray_reset(&dst);
    ngli_path2d_boundary_reset(&b);
    ngli_darray_reset(&e);
    return area;
}

static void test_stroke_regions(void)
{
    const char *square = "M0 0 L10 0 L10 10 L0 10 Z";
    CHECK_NEAR(stroke_region_area(square, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER), 80.0, 1e-3);
    CHECK_NEAR(stroke_region_area(square, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_BEVEL), 78.0, 1e-3);
    CHECK_NEAR(stroke_region_area(square, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_ROUND), 76.0 + PI, 1e-3);

    /* Caps, and a U-turn bounding the stroke once */
    CHECK_NEAR(stroke_region_area("M0 0 L10 0", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER), 20.0, 1e-3);
    CHECK_NEAR(stroke_region_area("M0 0 L10 0", NGLI_PATH2D_CAP_SQUARE, NGLI_PATH2D_JOIN_MITER), 24.0, 1e-3);
    CHECK_NEAR(stroke_region_area("M0 0 L10 0", NGLI_PATH2D_CAP_ROUND, NGLI_PATH2D_JOIN_MITER), 20.0 + PI, 1e-3);
    CHECK_NEAR(stroke_region_area("M0 0 L10 0 L0 0", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER), 20.0, 1e-3);

    /* Offsets of curves: a ring */
    const char *circle = "M150 100 A50 50 0 0 1 50 100 A50 50 0 0 1 150 100 Z";
    CHECK_NEAR(stroke_region_area(circle, NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER), 200.0 * PI, 1e-2);

    /* Turning tighter than the half width: the area the normals sweep, closed */
    const double area = stroke_region_area("M0 0 Q10 0 0 1", NGLI_PATH2D_CAP_BUTT, NGLI_PATH2D_JOIN_MITER);
    CHECK(area > 0.0);

    /*
     * A shape thinner than the stroke, all inside it: the parts of its
     * outline tested on the normals separating the band pieces of their own
     * curves
     */
    const char *stem = "M1.34 0 Q1.15 0 1.015 -0.12 Q0.88 -0.24 0.88 -0.41 L0.88 -6.6 L1.71 -6.6 L1.71 -0.41 "
                       "Q1.71 -0.24 1.61 -0.12 Q1.51 0 1.34 0 Z";
    struct path2d p;
    ngli_path2d_init(&p);
    CHECK(ngli_path2d_add_svg(&p, stem) == 0);
    CHECK_NEAR(inside_stroke_region_area(stem), fill_area(&p, 1e-3f), 1e-3);
    ngli_path2d_reset(&p);
}

static size_t count_moves(const struct path2d *p)
{
    size_t n = 0;
    for (size_t i = 0; i < p->verbs.count; i++)
        n += p->verbs.data[i] == NGLI_PATH2D_VERB_MOVE;
    return n;
}

static void test_trim(void)
{
    struct path2d p, t, u;
    ngli_path2d_init(&p);
    ngli_path2d_init(&t);
    ngli_path2d_init(&u);

    /* Lengths: the closing line of a contour counts */
    CHECK(ngli_path2d_add_rect(&p, (const float[]){0.f, 0.f, 100.f, 50.f}, NULL, NGLI_PATH2D_DIRECTION_CW) == 0);
    CHECK_NEAR(ngli_path2d_get_length(&p), 300.0, 1e-9);
    ngli_path2d_clear(&t);
    CHECK(ngli_path2d_add_ellipse(&t, (const float[]){0.f, 0.f}, (const float[]){50.f, 50.f}, 0.f, 360.f,
                                  NGLI_PATH2D_ARC_MODE_OPEN) == 0);
    CHECK_NEAR(ngli_path2d_get_length(&t), 2.0 * PI * 50.0, 2.0 * PI * 50.0 * 1e-4);

    /* Half of the rectangle, from the middle of the top side */
    CHECK(ngli_path2d_trim(&t, &p, 0.25f, 0.75f, 0.f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK_VERBS(&t, "MLLL");
    CHECK_POINTS(&t, 75.f, 0.f, 100.f, 0.f, 100.f, 50.f, 25.f, 50.f);
    CHECK_NEAR(ngli_path2d_get_length(&t), 150.0, 1e-4);

    /* All of it, closed as it was; nothing */
    CHECK(ngli_path2d_trim(&t, &p, 0.f, 1.f, 0.3f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK_VERBS(&t, "MLLLZ");
    CHECK(ngli_path2d_trim(&t, &p, 0.5f, 0.5f, 0.f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK(ngli_path2d_is_empty(&t));

    /* Across the start of a closed contour: one contour */
    CHECK(ngli_path2d_trim(&t, &p, 0.f, 0.2f, 0.9f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK(count_moves(&t) == 1);
    CHECK_NEAR(ngli_path2d_get_length(&t), 60.0, 1e-4);

    /* Across the end of an open contour: two */
    ngli_path2d_clear(&u);
    CHECK(ngli_path2d_move_to(&u, 0.f, 0.f) == 0);
    CHECK(ngli_path2d_line_to(&u, 100.f, 0.f) == 0);
    CHECK(ngli_path2d_trim(&t, &u, 0.f, 0.3f, 0.8f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK_VERBS(&t, "MLML");
    CHECK_POINTS(&t, 80.f, 0.f, 100.f, 0.f, 0.f, 0.f, 10.f, 0.f);

    /* Each contour, or the contours one after the other */
    CHECK(ngli_path2d_add_rect(&u, (const float[]){200.f, 0.f, 50.f, 50.f}, NULL, NGLI_PATH2D_DIRECTION_CW) == 0);
    CHECK(ngli_path2d_trim(&t, &u, 0.f, 0.5f, 0.f, NGLI_PATH2D_TRIM_MODE_CONTOUR) == 0);
    CHECK(count_moves(&t) == 2);
    CHECK_NEAR(ngli_path2d_get_length(&t), 50.0 + 100.0, 1e-4);
    CHECK(ngli_path2d_trim(&t, &u, 0.f, 0.5f, 0.f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK(count_moves(&t) == 2);
    CHECK_NEAR(ngli_path2d_get_length(&t), 150.0, 1e-4);

    /* Curves cut exactly: consecutive parts meet, their lengths add up */
    ngli_path2d_clear(&u);
    CHECK(ngli_path2d_move_to(&u, 0.f, 0.f) == 0);
    CHECK(ngli_path2d_cubic_to(&u, 10.f, 80.f, 90.f, -60.f, 100.f, 20.f) == 0);
    const double length = ngli_path2d_get_length(&u);
    CHECK(ngli_path2d_trim(&t, &u, 0.f, 0.3f, 0.f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    struct point end_of_first;
    CHECK(ngli_path2d_get_last_point(&t, &end_of_first));
    CHECK_NEAR(ngli_path2d_get_length(&t), 0.3 * length, 1e-4);
    CHECK(ngli_path2d_trim(&t, &u, 0.3f, 0.7f, 0.f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK_VERBS(&t, "MC");
    CHECK_NEAR(t.points.data[0].x, end_of_first.x, 1e-3);
    CHECK_NEAR(t.points.data[0].y, end_of_first.y, 1e-3);
    CHECK_NEAR(ngli_path2d_get_length(&t), 0.4 * length, 1e-4);

    /* A contour of no length is no part of a trimmed path */
    ngli_path2d_clear(&u);
    CHECK(ngli_path2d_add_svg(&u, "M0 0 L10 0 M20 5 Z M30 0 L40 0") == 0);
    CHECK(ngli_path2d_trim(&t, &u, 0.25f, 0.75f, 0.f, NGLI_PATH2D_TRIM_MODE_PATH) == 0);
    CHECK_VERBS(&t, "MLML");
    CHECK_POINTS(&t, 5.f, 0.f, 10.f, 0.f, 30.f, 0.f, 35.f, 0.f);

    ngli_path2d_reset(&p);
    ngli_path2d_reset(&t);
    ngli_path2d_reset(&u);
}

/* Point and tangent at a distance, checked against the expected ones */
static void check_point(const struct path2d *p, double distance, double x, double y, double tx, double ty, int line)
{
    struct path2d_measure measure;
    double point[2], tangent[2];
    if (ngli_path2d_measure_init(&measure, p) < 0 || !ngli_path2d_measure_get_point(&measure, distance, point, tangent)) {
        fprintf(stderr, "line %d: no point at %g\n", line, distance);
        nb_failures++;
    } else if (fabs(point[0] - x) > 1e-4 || fabs(point[1] - y) > 1e-4 ||
               fabs(tangent[0] - tx) > 1e-4 || fabs(tangent[1] - ty) > 1e-4) {
        fprintf(stderr, "line %d: at %g: (%g %g) tangent (%g %g), expected (%g %g) tangent (%g %g)\n", line,
                distance, point[0], point[1], tangent[0], tangent[1], x, y, tx, ty);
        nb_failures++;
    }
    ngli_path2d_measure_reset(&measure);
}

#define CHECK_POINT(p, distance, x, y, tx, ty) check_point(p, distance, x, y, tx, ty, __LINE__)

static void test_measure(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    CHECK(parse(&p, "M0,0 L100,0") == 0);
    CHECK_POINT(&p, 30.0, 30.0, 0.0, 1.0, 0.0);
    /* Clamped to the length */
    CHECK_POINT(&p, -10.0, 0.0, 0.0, 1.0, 0.0);
    CHECK_POINT(&p, 1e9, 100.0, 0.0, 1.0, 0.0);

    /* A quarter of a circle from its rightmost point, clockwise on screen: of its
       measured length, which its cubics make slightly differ from 2 pi r */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_ellipse(&p, (const float[]){0.f, 0.f}, (const float[]){50.f, 50.f}, 0.f, 360.f,
                                  NGLI_PATH2D_ARC_MODE_OPEN) == 0);
    CHECK_POINT(&p, ngli_path2d_get_length(&p) / 4.0, 0.0, 50.0, -1.0, 0.0);

    /* No derivative at the ends: the direction to the next distinct control point */
    CHECK(parse(&p, "M0,0 C0,0 100,0 100,0") == 0);
    CHECK_POINT(&p, 0.0, 0.0, 0.0, 1.0, 0.0);
    CHECK_POINT(&p, 100.0, 100.0, 0.0, 1.0, 0.0);

    /* The contours one after the other: 10 into the second one */
    CHECK(parse(&p, "M0,0 L0,100 M200,0 L200,-50") == 0);
    CHECK_POINT(&p, 110.0, 200.0, -10.0, 0.0, -1.0);

    struct path2d_measure measure;
    double point[2], tangent[2];
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_measure_init(&measure, &p) == 0);
    CHECK(!ngli_path2d_measure_get_point(&measure, 0.0, point, tangent));
    ngli_path2d_measure_reset(&measure);

    /* A path of a non-finite length has no point */
    CHECK(ngli_path2d_move_to(&p, 0.f, 0.f) == 0);
    CHECK(ngli_path2d_line_to(&p, NAN, 0.f) == 0);
    CHECK(ngli_path2d_measure_init(&measure, &p) == 0);
    CHECK(!ngli_path2d_measure_get_point(&measure, 1.0, point, tangent));
    ngli_path2d_measure_reset(&measure);

    ngli_path2d_reset(&p);
}

/* Samples of a path: their count, the turns and jumps of the tangent, and the chords within tolerance */
static void check_samples(const struct path2d *p, double tolerance, double max_angle, size_t nb_samples,
                          size_t nb_jumps, int line)
{
    struct path2d_measure measure;
    struct path2d_sample_darray samples = {0};
    if (ngli_path2d_measure_init(&measure, p) < 0 ||
        ngli_path2d_measure_get_samples(&measure, tolerance, max_angle, &samples) < 0 || !samples.count) {
        fprintf(stderr, "line %d: no samples\n", line);
        nb_failures++;
        goto end;
    }
    size_t jumps = 0;
    for (size_t i = 1; i < samples.count; i++) {
        const struct path2d_sample *a = &samples.data[i - 1];
        const struct path2d_sample *b = &samples.data[i];
        if (b->contour_start)
            continue;
        const double cos_turn = a->tangent[0] * b->tangent[0] + a->tangent[1] * b->tangent[1];
        if (b->distance == a->distance) {
            jumps++;
            if (a->point[0] != b->point[0] || a->point[1] != b->point[1] || cos_turn >= 1.0) {
                fprintf(stderr, "line %d: sample %zu is not a jump of the tangent\n", line, i);
                nb_failures++;
            }
            continue;
        }
        /* The path halfway between the samples, off their chord */
        double mid[2], tangent[2];
        ngli_path2d_measure_get_point(&measure, (a->distance + b->distance) / 2.0, mid, tangent);
        const double dx = b->point[0] - a->point[0], dy = b->point[1] - a->point[1];
        const double off = fabs((mid[0] - a->point[0]) * dy - (mid[1] - a->point[1]) * dx) / sqrt(dx * dx + dy * dy);
        if (!(b->distance > a->distance) || cos_turn < cos(max_angle) - 1e-12 || off > tolerance + 1e-6) {
            fprintf(stderr, "line %d: samples %zu-%zu: distances %g %g, turn %g, %g off the chord\n", line, i - 1,
                    i, a->distance, b->distance, acos(NGLI_CLAMP(cos_turn, -1.0, 1.0)), off);
            nb_failures++;
        }
    }
    if ((nb_samples && samples.count != nb_samples) || jumps != nb_jumps || samples.data[0].distance != 0.0 ||
        fabs(ngli_darray_tail(&samples)->distance - measure.length) > 1e-9) {
        fprintf(stderr, "line %d: %zu samples with %zu jumps, expected %zu with %zu, over %g of %g\n", line,
                samples.count, jumps, nb_samples, nb_jumps, ngli_darray_tail(&samples)->distance, measure.length);
        nb_failures++;
    }
end:
    ngli_darray_reset(&samples);
    ngli_path2d_measure_reset(&measure);
}

#define CHECK_SAMPLES(p, tolerance, max_angle, nb_samples, nb_jumps) \
    check_samples(p, tolerance, max_angle, nb_samples, nb_jumps, __LINE__)

static void test_samples(void)
{
    struct path2d p;
    ngli_path2d_init(&p);

    /* The ends of the lines, the corner twice */
    CHECK(parse(&p, "M0,0 L100,0 L100,50") == 0);
    CHECK_SAMPLES(&p, 0.01, 0.05, 4, 1);

    /* A circle, its cubics joining smoothly */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_ellipse(&p, (const float[]){10.f, 20.f}, (const float[]){50.f, 50.f}, 0.f, 360.f,
                                  NGLI_PATH2D_ARC_MODE_OPEN) == 0);
    CHECK_SAMPLES(&p, 0.01, 0.035, 0, 0);
    CHECK_SAMPLES(&p, 1.0, 0.035, 0, 0);
    CHECK_SAMPLES(&p, 0.001, 1.0, 0, 0);

    /* The second contour from the end of the first one, then its closing line */
    CHECK(parse(&p, "M0,0 L0,100 M200,0 L200,-50 L250,-50 Z") == 0);
    CHECK_SAMPLES(&p, 0.01, 0.05, 2 + 6, 2);

    /* A curve turning back on itself: the tangent jumps at its two cusps */
    CHECK(parse(&p, "M0,0 C100,0 -50,0 50,0") == 0);
    CHECK_SAMPLES(&p, 0.01, 0.05, 0, 2);

    ngli_path2d_reset(&p);
}

/* Dash a path: the number of dashes and their total length */
static void check_dash(const struct path2d *p, const double *intervals, size_t nb_intervals, float offset,
                       size_t nb_dashes, double length, int line)
{
    struct path2d d;
    ngli_path2d_init(&d);
    const int ret = ngli_path2d_dash(&d, p, intervals, nb_intervals, offset);
    const size_t moves = count_moves(&d);
    const double dashed = ngli_path2d_get_length(&d);
    if (ret < 0 || moves != nb_dashes || fabs(dashed - length) > 1e-3) {
        fprintf(stderr, "line %d: %zu dashes of length %g, expected %zu of length %g\n", line, moves, dashed,
                nb_dashes, length);
        nb_failures++;
    }
    ngli_path2d_reset(&d);
}

#define CHECK_DASH(p, intervals, offset, nb_dashes, length) \
    check_dash(p, intervals, NGLI_ARRAY_SIZE(intervals), offset, nb_dashes, length, __LINE__)

static void test_dash(void)
{
    struct path2d p, d;
    ngli_path2d_init(&p);
    ngli_path2d_init(&d);

    CHECK(parse(&p, "M0,0 L100,0") == 0);
    static const double dashes[] = {10.0, 5.0};
    CHECK_DASH(&p, dashes, 0.f, 7, 70.0);
    /* Moved into the first dash, then before it: a gap first */
    CHECK_DASH(&p, dashes, 5.f, 7, 65.0);
    CHECK_DASH(&p, dashes, -5.f, 7, 65.0);
    CHECK_DASH(&p, dashes, 15.f * 1000.f + 5.f, 7, 65.0);
    /* An odd count of intervals is repeated */
    static const double odd[] = {10.0};
    CHECK_DASH(&p, odd, 0.f, 5, 50.0);

    /* Dashes of no length are dots: contours of no length */
    static const double dots[] = {0.0, 20.0};
    CHECK(ngli_path2d_dash(&d, &p, dots, NGLI_ARRAY_SIZE(dots), 0.f) == 0);
    CHECK_VERBS(&d, "MLMLMLMLML");
    CHECK_POINTS(&d, 0.f, 0.f, 0.f, 0.f, 20.f, 0.f, 20.f, 0.f, 40.f, 0.f, 40.f, 0.f, 60.f, 0.f, 60.f, 0.f,
                 80.f, 0.f, 80.f, 0.f);

    /* A closed square of perimeter 400: the dash across its start stays in one piece */
    ngli_path2d_clear(&p);
    CHECK(ngli_path2d_add_rect(&p, (const float[]){0.f, 0.f, 100.f, 100.f}, NULL, NGLI_PATH2D_DIRECTION_CW) == 0);
    static const double square_dashes[] = {30.0, 20.0};
    CHECK_DASH(&p, square_dashes, 10.f, 8, 240.0);
    CHECK(ngli_path2d_dash(&d, &p, square_dashes, NGLI_ARRAY_SIZE(square_dashes), 10.f) == 0);
    struct point last;
    CHECK(ngli_path2d_get_last_point(&d, &last) && fabsf(last.x - 20.f) < 1e-4f && fabsf(last.y) < 1e-4f);
    /* Starting on a gap: no joining */
    CHECK_DASH(&p, square_dashes, 40.f, 8, 240.0);

    /* A dash covering the whole contour keeps it closed, its closing line explicit */
    static const double long_dash[] = {1000.0, 10.0};
    CHECK(ngli_path2d_dash(&d, &p, long_dash, NGLI_ARRAY_SIZE(long_dash), 0.f) == 0);
    CHECK_VERBS(&d, "MLLLLZ");

    /* Negative intervals are invalid, a pattern of no length leaves the path undashed */
    static const double negative[] = {10.0, -5.0};
    CHECK(ngli_path2d_dash(&d, &p, negative, NGLI_ARRAY_SIZE(negative), 0.f) == NGL_ERROR_INVALID_ARG);
    static const double none[] = {0.0, 0.0};
    CHECK_DASH(&p, none, 0.f, 1, 400.0);

    /* Too many dashes: undashed */
    CHECK(parse(&p, "M0,0 L10000000,0") == 0);
    static const double tiny[] = {1.0, 1.0};
    CHECK_DASH(&p, tiny, 0.f, 1, 1e7);

    ngli_path2d_reset(&d);
    ngli_path2d_reset(&p);
}

static void test_interpolate(void)
{
    struct path2d a, b, m;
    ngli_path2d_init(&a);
    ngli_path2d_init(&b);
    ngli_path2d_init(&m);

    /* The same verbs: the points interpolated */
    CHECK(parse(&a, "M0 0 L10 0 L10 10 Z") == 0);
    CHECK(parse(&b, "M0 0 L20 0 L20 20 Z") == 0);
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 0.5f) == 0);
    CHECK_VERBS(&m, "MLLZ");
    CHECK_POINTS(&m, 0.f, 0.f, 15.f, 0.f, 15.f, 15.f);
    /* Extrapolated past the ends */
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 2.f) == 0);
    CHECK_POINTS(&m, 0.f, 0.f, 30.f, 0.f, 30.f, 30.f);

    /* A line and a cubic: the line elevated, a point a third and two thirds of the way */
    CHECK(parse(&a, "M0 0 L30 0") == 0);
    CHECK(parse(&b, "M0 0 C0 30 30 30 30 0") == 0);
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 0.f) == 0);
    CHECK_VERBS(&m, "MC");
    CHECK_POINTS(&m, 0.f, 0.f, 10.f, 0.f, 20.f, 0.f, 30.f, 0.f);
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 1.f) == 0);
    CHECK_POINTS(&m, 0.f, 0.f, 0.f, 30.f, 30.f, 30.f, 30.f, 0.f);
    /* A quadratic elevated: the same curve */
    CHECK(parse(&a, "M0 0 Q15 30 30 0") == 0);
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 0.f) == 0);
    CHECK_POINTS(&m, 0.f, 0.f, 10.f, 20.f, 20.f, 20.f, 30.f, 0.f);

    /* Different structures */
    CHECK(parse(&a, "M0 0 L10 0 Z") == 0);
    CHECK(parse(&b, "M0 0 L10 0 L10 10") == 0);
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 0.5f) == NGL_ERROR_INVALID_DATA);
    CHECK(ngli_path2d_is_empty(&m));
    CHECK(parse(&b, "M0 0 L10 0 M5 5") == 0);
    CHECK(ngli_path2d_interpolate(&m, &a, &b, 0.5f) == NGL_ERROR_INVALID_DATA);

    ngli_path2d_reset(&a);
    ngli_path2d_reset(&b);
    ngli_path2d_reset(&m);
}

int main(void)
{
    test_builder();
    test_svg();
    test_arc();
    test_rect();
    test_ellipse();
    test_polystar();
    test_bounds_and_quads();
    test_stroke();
    test_boundary();
    test_stroke_regions();
    test_trim();
    test_measure();
    test_samples();
    test_dash();
    test_interpolate();
    if (nb_failures)
        fprintf(stderr, "%d failure(s)\n", nb_failures);
    return nb_failures ? 1 : 0;
}
