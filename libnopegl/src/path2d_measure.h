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

#ifndef PATH2D_MEASURE_H
#define PATH2D_MEASURE_H

#include <stddef.h>

#include "path2d.h"
#include "libnopeutil/darray.h"

/*
 * Arc length measure of a path: its contours as segments in double precision
 * with their lengths, a closing line where a contour closes away from its
 * start. Lengths are exact to 1e-9 relative (adaptive Gauss-Legendre
 * quadrature), parameters at a length to 1e-7 path units.
 */

struct path2d_segment {
    enum path2d_verb verb; /* LINE, QUAD or CUBIC */
    double p[4][2];
    double start; /* distance from the start of its contour */
    double length;
    size_t first_knot; /* curves: the knots of their settled quadrature intervals */
    size_t nb_knots;
};

/* End of a quadrature interval of a curve and the length of the curve up to it */
struct path2d_knot {
    double t;
    double length;
};

struct path2d_contour {
    size_t first_segment;
    size_t nb_segments;
    double length;
    int closed;
};

NGLI_DECLARE_DARRAY_WITH_NAME(path2d_segment_darray, struct path2d_segment);
NGLI_DECLARE_DARRAY_WITH_NAME(path2d_contour_darray, struct path2d_contour);
NGLI_DECLARE_DARRAY_WITH_NAME(path2d_knot_darray, struct path2d_knot);

struct path2d_measure {
    struct path2d_segment_darray segments;
    struct path2d_contour_darray contours;
    struct path2d_knot_darray knots;
    double length; /* of the contours one after the other */
};

int ngli_path2d_measure_init(struct path2d_measure *s, const struct path2d *path);
void ngli_path2d_measure_reset(struct path2d_measure *s);

/*
 * Append the part [a, b] of the length of a contour, cut exactly; parts
 * shorter than 1e-6 path units are dropped. A closed contour kept whole stays
 * closed. With connect, the part continues the current contour of dst instead
 * of starting one.
 */
int ngli_path2d_measure_append_part(const struct path2d_measure *s, const struct path2d_contour *contour,
                                    double a, double b, int connect, struct path2d *dst);

/* Length of a path: of its contours, the closing lines included */
double ngli_path2d_get_length(const struct path2d *s);

/*
 * Point and unit tangent at a distance along the path, its contours one after
 * the other, clamped to its length. Return 0 if the path has no length.
 */
int ngli_path2d_measure_get_point(const struct path2d_measure *s, double distance, double *point, double *tangent);

/* Point and unit tangent at a distance along a contour, clamped to its length */
int ngli_path2d_measure_get_contour_point(const struct path2d_measure *s, const struct path2d_contour *contour,
                                          double distance, double *point, double *tangent);

/* A point of a path at a distance along it, its contours one after the other */
struct path2d_sample {
    double distance;
    double point[2];
    double tangent[2]; /* unit */
    int contour_start; /* first sample of its contour */
};

NGLI_DECLARE_DARRAY_WITH_NAME(path2d_sample_darray, struct path2d_sample);

/*
 * Points of the contours of length, from their start to their end: the chords
 * between them stay within tolerance of the path, the tangent turns by
 * max_angle radians at most from one to the next. Where the tangent jumps, at
 * the joins of the segments and the cusps, the point comes twice, with the
 * tangent before then after.
 */
int ngli_path2d_measure_get_samples(const struct path2d_measure *s, double tolerance, double max_angle,
                                    struct path2d_sample_darray *dst);

#endif
