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


#ifndef TEXT2D_BAND_H
#define TEXT2D_BAND_H

#include <stddef.h>

#include "path2d_measure.h"
#include "libnopeutil/darray.h"

struct ngl_ctx;
struct ngli_mat4;

struct text2d_band_contour {
    size_t first; /* samples */
    size_t last;
};

NGLI_DECLARE_DARRAY_WITH_NAME(text2d_band_contour_darray, struct text2d_band_contour);

struct text2d_band_path {
    struct path2d_sample_darray samples;
    struct text2d_band_contour_darray contours;
    double length;
    int wrap; /* a single closed contour: the distances wrap around it */
    struct path2d_sample_darray frames; /* scratch */
};

struct text2d_band_vertex {
    float pos[2];   /* local space */
    float rest[2];  /* in the box at rest */
    float part[2];  /* moved by the effects, in the text laid out straight */
    float distance; /* along the path */
    float range[2]; /* distances of the ends of its contour, unbounded around a wrapping path */
};

NGLI_DECLARE_DARRAY_WITH_NAME(text2d_band_vertex_darray, struct text2d_band_vertex);

struct text2d_band_params {
    float rect[4];   /* box at rest: x0, y0, x1, y1 */
    float matrix[4]; /* effects transform, invertible: position = matrix * position at rest + offset */
    float offset[2];
    float blur;      /* standard deviation at rest of the blur, its reach grows the band */
    float x;         /* an x of the text laid out straight, at distance along the path */
    float distance;
    float spacing;   /* distance along the path per unit of x, nonzero */
    float baseline;  /* y running on the path */
};

int ngli_text2d_band_path_init(struct text2d_band_path *s, const struct path2d_measure *measure, int wrap);
void ngli_text2d_band_path_reset(struct text2d_band_path *s);

/* Append the band of a box to dst as a triangle strip; ring is set for a band of one turn or more */
int ngli_text2d_band_append(struct text2d_band_path *s, const struct ngl_ctx *ctx,
                            const struct ngli_mat4 *modelview, const struct text2d_band_params *params,
                            struct text2d_band_vertex_darray *dst, int *ring);

#endif
