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

#ifndef PATH2D_STROKE_H
#define PATH2D_STROKE_H

#include <stdint.h>

#include "path2d.h"
#include "libnopeutil/darray.h"

/*
 * Stroke decomposition: the stroke of a path as the union of elements, each
 * covering the points within the stroke half width of a part of the path, as
 * SVG defines strokes:
 *   - a band along each curve, between the normals at its ends;
 *   - a disk for each round join, round cap and round zero-length contour;
 *   - the outer wedge between the normals of two curves for each miter join,
 *     limited by the miter lines;
 *   - a box past the end of the open contours with square caps, and around
 *     the square zero-length contours.
 * At a bevel join, the two curves extend past their end into the bevel:
 * their band ends with the disk of the vertex, which the bevel line cuts.
 *
 * Elements are meant to be rendered with their maximum coverage. Where they
 * meet inside the stroke, at the normals of the curve ends, both sides test
 * the same point and unit tangent: the curves sharing a smooth vertex share
 * its tangent, and joins and caps use the tangents of their curves. Only the
 * edges on the stroke boundary are anti-aliased.
 */

enum path2d_cap {
    NGLI_PATH2D_CAP_BUTT,
    NGLI_PATH2D_CAP_ROUND,
    NGLI_PATH2D_CAP_SQUARE,
};

enum path2d_join {
    NGLI_PATH2D_JOIN_MITER,
    NGLI_PATH2D_JOIN_ROUND,
    NGLI_PATH2D_JOIN_BEVEL,
};

struct path2d_stroke_params {
    float width;
    enum path2d_cap cap;
    enum path2d_join join;
    float miter_limit; /* maximum ratio of the miter length to the width */
};

enum path2d_stroke_shape {
    NGLI_PATH2D_STROKE_SHAPE_CURVE,  /* p: quadratic curve, t: unit tangents, see below */
    NGLI_PATH2D_STROKE_SHAPE_DISK,   /* p[0]: center */
    NGLI_PATH2D_STROKE_SHAPE_JOIN,   /* p[0]: vertex, t[0] and t[1]: unit tangents before and after it */
    NGLI_PATH2D_STROKE_SHAPE_CAP,    /* p[0]: contour end, t[0]: outward unit tangent */
    NGLI_PATH2D_STROKE_SHAPE_SQUARE, /* p[0]: center of an axis aligned square */
};

/*
 * Curves: t[0] and t[1] are the unit tangents at the start and the end. The
 * normal at an end is on the stroke boundary (butt cap, U-turn) with the soft
 * flag. With the bevel flag, the curve extends past that end into the bevel
 * of a join, with t[2] the end tangent of the previous curve, t[3] the start
 * tangent of the next one.
 */
#define NGLI_PATH2D_STROKE_SOFT_START  (1U << 0)
#define NGLI_PATH2D_STROKE_SOFT_END    (1U << 1)
#define NGLI_PATH2D_STROKE_BEVEL_START (1U << 2)
#define NGLI_PATH2D_STROKE_BEVEL_END   (1U << 3)

/*
 * A soft edge (butt cap, U-turn) near a curve, reached across smooth
 * vertices: its point, its unit tangent pointing out of the stroke, and the
 * length along the path from the curve to it, 0 when the curve holds it,
 * negative without one. Its anti-aliasing ramp reaches half a pixel inside
 * the stroke: when the curve holding it is shorter than that, the curves
 * before it must apply the ramp too, as they cover the rest of it.
 */
struct path2d_stroke_edge {
    struct point p;
    struct point t;
    float distance;
};

struct path2d_stroke_element {
    enum path2d_stroke_shape shape;
    uint32_t flags;
    struct point p[3];
    struct point t[4];
    struct path2d_stroke_edge edges[2]; /* curves: the nearest soft edges before and after */
};

NGLI_DECLARE_DARRAY_WITH_NAME(path2d_stroke_element_darray, struct path2d_stroke_element);

/*
 * Append the stroke elements of the path. Cubics are approximated with
 * quadratic curves within tolerance.
 */
int ngli_path2d_stroke(const struct path2d *path, const struct path2d_stroke_params *params,
                       float tolerance, struct path2d_stroke_element_darray *dst);

struct path2d_boundary;

/*
 * Add the regions of the stroke elements of half width hw to the first set
 * of a boundary (path2d_boundary.h), their curves within tolerance
 */
int ngli_path2d_stroke_add_regions(const struct path2d_stroke_element *elements, size_t nb_elements, float hw,
                                   float tolerance, struct path2d_boundary *dst);

#endif
