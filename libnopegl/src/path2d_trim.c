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
#include "path2d_trim.h"
#include "libnopeutil/utils.h"

/* Append the part [a, b] of a path length spanning its contours one after the other */
static int append_path_part(struct path2d *dst, const struct path2d_measure *s, double a, double b)
{
    double position = 0.0;
    for (size_t i = 0; i < s->contours.count; i++) {
        const struct path2d_contour *contour = &s->contours.data[i];
        const double contour_start = position;
        position += contour->length;
        if (position <= a || contour_start >= b)
            continue;
        int ret = ngli_path2d_measure_append_part(s, contour, a - contour_start, b - contour_start, 0, dst);
        if (ret < 0)
            return ret;
    }
    return 0;
}

int ngli_path2d_trim_measured(struct path2d *dst, const struct path2d *src, const struct path2d_measure *measure,
                              float start, float end, float offset, enum path2d_trim_mode mode)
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

    int ret;
    if (mode == NGLI_PATH2D_TRIM_MODE_PATH) {
        const double l = measure->length;
        const int single_closed = measure->contours.count == 1 && measure->contours.data[0].closed;
        if (single_closed && s1 > 1.0) {
            /* Across the start of a closed contour: one part */
            const struct path2d_contour *contour = &measure->contours.data[0];
            if ((ret = ngli_path2d_measure_append_part(measure, contour, s0 * l, l, 0, dst)) < 0 ||
                (ret = ngli_path2d_measure_append_part(measure, contour, 0.0, (s1 - 1.0) * l,
                                                       !ngli_path2d_is_empty(dst), dst)) < 0)
                return ret;
        } else {
            if ((ret = append_path_part(dst, measure, s0 * l, NGLI_MIN(s1, 1.0) * l)) < 0)
                return ret;
            if (s1 > 1.0 && (ret = append_path_part(dst, measure, 0.0, (s1 - 1.0) * l)) < 0)
                return ret;
        }
    } else {
        for (size_t i = 0; i < measure->contours.count; i++) {
            const struct path2d_contour *contour = &measure->contours.data[i];
            const double l = contour->length;
            const size_t count = dst->verbs.count;
            if ((ret = ngli_path2d_measure_append_part(measure, contour, s0 * l, NGLI_MIN(s1, 1.0) * l, 0, dst)) < 0)
                return ret;
            if (s1 > 1.0) {
                /* A closed contour continues across its start */
                const int connect = contour->closed && dst->verbs.count > count;
                if ((ret = ngli_path2d_measure_append_part(measure, contour, 0.0, (s1 - 1.0) * l, connect, dst)) < 0)
                    return ret;
            }
        }
    }
    return 0;
}

int ngli_path2d_trim(struct path2d *dst, const struct path2d *src, float start, float end, float offset,
                     enum path2d_trim_mode mode)
{
    struct path2d_measure measure;
    int ret = ngli_path2d_measure_init(&measure, src);
    if (ret >= 0)
        ret = ngli_path2d_trim_measured(dst, src, &measure, start, end, offset, mode);
    ngli_path2d_measure_reset(&measure);
    return ret;
}
