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

#ifndef PATH2D_BOUNDARY_H
#define PATH2D_BOUNDARY_H

#include <stdint.h>

#include "path2d.h"
#include "libnopeutil/darray.h"

/*
 * Boundary of a shape made of regions, each the nonzero fill of its closed
 * contours: the union of the regions of the set 0, alone, inside or outside
 * the union of those of the set 1
 */
enum path2d_boundary_op {
    NGLI_PATH2D_BOUNDARY_OP_UNION,     /* first set */
    NGLI_PATH2D_BOUNDARY_OP_INTERSECT, /* first set inside the second */
    NGLI_PATH2D_BOUNDARY_OP_SUBTRACT,  /* first set outside the second */
};

struct path2d_boundary_region {
    size_t start;
    size_t count;
    int set;
    float bounds[4];
};

NGLI_DECLARE_DARRAY_WITH_NAME(path2d_boundary_region_darray, struct path2d_boundary_region);
NGLI_DECLARE_DARRAY_WITH_NAME(path2d_boundary_flag_darray, uint8_t);

/* Zero initialized */
struct path2d_boundary {
    struct path2d_quad_darray curves;
    struct path2d_boundary_flag_darray candidates;
    struct path2d_boundary_region_darray regions;
    size_t region_start;
};

void ngli_path2d_boundary_clear(struct path2d_boundary *s);
void ngli_path2d_boundary_reset(struct path2d_boundary *s);

/* Add a curve to the region being built */
int ngli_path2d_boundary_add_curve(struct path2d_boundary *s, const struct path2d_quad *curve, int candidate);

/* Close the region of the curves added since the last one, in the set 0 or 1 */
int ngli_path2d_boundary_close_region(struct path2d_boundary *s, int set);

/* Add a region of curves all candidates to the boundary */
int ngli_path2d_boundary_add_region(struct path2d_boundary *s, const struct path2d_quad *curves, size_t nb_curves,
                                    int set);

/* Append the parts of the candidate curves on the boundary, the shape on their left or all on their right */
int ngli_path2d_boundary_get(const struct path2d_boundary *s, enum path2d_boundary_op op,
                             struct path2d_quad_darray *dst);

#endif
