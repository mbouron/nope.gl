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

#ifndef PATH2D_DASH_H
#define PATH2D_DASH_H

#include <stddef.h>

#include "path2d.h"
#include "path2d_measure.h"

/*
 * Dash a path as SVG and Skia do: intervals alternate the lengths of dashes
 * and gaps, in path units, an odd count of them repeated to make it even. The
 * pattern restarts on each contour, moved forward by offset. A dash of no
 * length is a dot. On a closed contour, a dash across its start stays in one
 * piece, and a dash covering the whole contour keeps it closed.
 *
 * Intervals of no total length leave the path undashed. Negative intervals
 * are invalid. Beyond a million dashes, the path is left undashed and an
 * error is logged, as Skia does.
 */
int ngli_path2d_dash(struct path2d *dst, const struct path2d *src, const double *intervals, size_t nb_intervals,
                     float offset);

/* ngli_path2d_dash() with the measure of src */
int ngli_path2d_dash_measured(struct path2d *dst, const struct path2d *src, const struct path2d_measure *measure,
                              const double *intervals, size_t nb_intervals, float offset);

#endif
