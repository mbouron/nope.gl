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

#ifndef PATH2D_H
#define PATH2D_H

#include <stddef.h>
#include <stdint.h>

#include "utils/conic.h"
#include "libnopeutil/darray.h"

/*
 * 2D path geometry: contours of lines, quadratic and cubic Bézier curves.
 *
 * Each contour starts with a MOVE and ends either open or with a CLOSE, which
 * implies a line back to the contour start. Arcs and conic shapes are stored
 * as cubics spanning at most 45 degrees (radial error below 5e-6 radius).
 *
 * Drawing after a CLOSE starts a new contour at the start of the closed one,
 * and a MOVE following a MOVE replaces it, as in SVG.
 */

enum path2d_verb {
    NGLI_PATH2D_VERB_MOVE,  /* 1 point */
    NGLI_PATH2D_VERB_LINE,  /* 1 point */
    NGLI_PATH2D_VERB_QUAD,  /* 2 points: control, end */
    NGLI_PATH2D_VERB_CUBIC, /* 3 points: control 1, control 2, end */
    NGLI_PATH2D_VERB_CLOSE, /* no point */
};

enum path2d_direction {
    NGLI_PATH2D_DIRECTION_CW,  /* clockwise on screen (y down) */
    NGLI_PATH2D_DIRECTION_CCW,
};

NGLI_DECLARE_DARRAY_WITH_NAME(path2d_verb_darray, uint8_t);
NGLI_DECLARE_DARRAY_WITH_NAME(path2d_point_darray, struct point);

struct path2d {
    struct path2d_verb_darray verbs;
    struct path2d_point_darray points;
    size_t contour_start; /* index in points of the last MOVE */
    int contour_open;     /* a MOVE was emitted and no CLOSE followed */
};

/* A quadratic Bézier curve */
struct path2d_quad {
    struct point p0, p1, p2;
};

NGLI_DECLARE_DARRAY_WITH_NAME(path2d_quad_darray, struct path2d_quad);

/* Affine transform: x' = m[0]*x + m[2]*y + m[4], y' = m[1]*x + m[3]*y + m[5] */
#define NGLI_PATH2D_MATRIX_IDENTITY {1.f, 0.f, 0.f, 1.f, 0.f, 0.f}

void ngli_path2d_init(struct path2d *s);
void ngli_path2d_reset(struct path2d *s);

/* Remove the contours and keep the allocations */
void ngli_path2d_clear(struct path2d *s);

int ngli_path2d_is_empty(const struct path2d *s);
int ngli_path2d_copy(struct path2d *dst, const struct path2d *src);
int ngli_path2d_append(struct path2d *dst, const struct path2d *src);

int ngli_path2d_move_to(struct path2d *s, float x, float y);
int ngli_path2d_line_to(struct path2d *s, float x, float y);
int ngli_path2d_quad_to(struct path2d *s, float cx, float cy, float x, float y);
int ngli_path2d_cubic_to(struct path2d *s, float c1x, float c1y, float c2x, float c2y, float x, float y);

/*
 * SVG elliptical arc from the current point to (x, y): radii, rotation of the
 * x-axis in degrees, large arc and sweep flags. Out of range radii are
 * corrected as in SVG: zero radii give a line, too small radii are scaled up.
 */
int ngli_path2d_arc_to(struct path2d *s, float rx, float ry, float rotation,
                       int large_arc, int sweep, float x, float y);

int ngli_path2d_close(struct path2d *s);

/* Store the current point; return 0 if the path has none */
int ngli_path2d_get_last_point(const struct path2d *s, struct point *point);

/*
 * Closed rectangle starting at the top-left corner, after its radius. radii
 * holds the elliptical (rx, ry) radii of the top-left, top-right,
 * bottom-right and bottom-left corners; they are clamped to positive values
 * then scaled down together until adjacent radii fit the sides, as in CSS.
 * NULL gives sharp corners.
 */
int ngli_path2d_add_rect(struct path2d *s, const float *rect, const float *radii,
                         enum path2d_direction direction);

enum path2d_arc_mode {
    NGLI_PATH2D_ARC_MODE_OPEN,  /* the arc alone */
    NGLI_PATH2D_ARC_MODE_CHORD, /* closed by the chord */
    NGLI_PATH2D_ARC_MODE_PIE,   /* closed through the center */
};

/*
 * Ellipse arc of center c and radii r, from start_angle sweeping sweep_angle
 * (degrees, positive is clockwise on screen). A sweep of 360 degrees or more
 * gives the closed ellipse, whatever the mode.
 */
int ngli_path2d_add_ellipse(struct path2d *s, const float *c, const float *r,
                            float start_angle, float sweep_angle, enum path2d_arc_mode mode);

/*
 * Polygon or star (After Effects polystar) of nb_points points, centered on c,
 * with the first outer point at rotation degrees from the top. Roundness
 * values in [0, 1] curve the outer and inner vertices; inner_radius and
 * inner_roundness are only used by stars.
 */
struct path2d_polystar {
    float center[2];
    int star;
    enum path2d_direction direction;
    int32_t nb_points;
    float outer_radius;
    float inner_radius;
    float outer_roundness;
    float inner_roundness;
    float rotation;
};

int ngli_path2d_add_polystar(struct path2d *s, const struct path2d_polystar *params);

/*
 * Append the contours of SVG path data (every command of the SVG 2 grammar,
 * absolute and relative). On a syntax error, log its position and return
 * NGL_ERROR_INVALID_DATA, the path is left with the contours before the error.
 */
int ngli_path2d_add_svg(struct path2d *s, const char *svg);

void ngli_path2d_transform(struct path2d *s, const float *matrix);

/*
 * Interpolate two paths of the same structure, t = 0 giving a and t = 1 b:
 * the same contours, of the same numbers of segments, closed alike. Segments
 * of different kinds are both elevated to cubics. Return
 * NGL_ERROR_INVALID_DATA, dst empty, when the structures differ.
 */
int ngli_path2d_interpolate(struct path2d *dst, const struct path2d *a, const struct path2d *b, float t);

/* Tight bounds (x0, y0, x1, y1); return 0 if the path has no point */
int ngli_path2d_get_bounds(const struct path2d *s, float *bounds);

/*
 * Append the path as closed quadratic curves, for filling: open contours
 * are closed and lines are degree elevated. Cubics are approximated within
 * tolerance.
 */
int ngli_path2d_get_fill_quads(const struct path2d *s, float tolerance, struct path2d_quad_darray *dst);

#endif
