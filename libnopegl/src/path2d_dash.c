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

#include "log.h"
#include "nopegl/nopegl.h"
#include "path2d_dash.h"
#include "path2d_measure.h"
#include "libnopeutil/utils.h"

#define MAX_DASHES 1000000

/* Dashes shorter than this, in path units, are dots */
#define MIN_LENGTH 1e-6

/* The intervals, repeated to an even count when odd */
struct pattern {
    const double *intervals;
    size_t nb_intervals;
    size_t count;
    double length;
};

static double get_interval(const struct pattern *p, size_t i)
{
    return p->intervals[i % p->nb_intervals];
}

/* A dot: a contour of no length, at a distance along a contour */
static int append_dot(struct path2d *dst, const struct path2d_measure *m, const struct path2d_contour *contour,
                      double distance)
{
    double point[2], tangent[2];
    if (!ngli_path2d_measure_get_contour_point(m, contour, distance, point, tangent))
        return 0;
    int ret = ngli_path2d_move_to(dst, (float)point[0], (float)point[1]);
    if (ret < 0)
        return ret;
    return ngli_path2d_line_to(dst, (float)point[0], (float)point[1]);
}

/* Append the dash [a, b] of a contour, continuing the current contour of dst with connect */
static int append_dash(struct path2d *dst, const struct path2d_measure *m, const struct path2d_contour *contour,
                       double a, double b, int connect)
{
    if (b - a < MIN_LENGTH)
        return connect ? 0 : append_dot(dst, m, contour, a);
    return ngli_path2d_measure_append_part(m, contour, a, b, connect, dst);
}

static int dash_contour(struct path2d *dst, const struct path2d_measure *m, const struct path2d_contour *contour,
                        const struct pattern *p, float offset)
{
    const double length = contour->length;
    if (length <= 0.0)
        return 0;

    /* The interval the offset falls in, and what remains of it: on an interval end, the next one, but a dot */
    double phase = fmod((double)offset, p->length);
    if (phase < 0.0)
        phase += p->length;
    size_t index = 0;
    double remaining = get_interval(p, 0);
    while (phase > remaining || (phase == remaining && remaining > 0.0)) {
        phase -= remaining;
        index = (index + 1) % p->count;
        remaining = get_interval(p, index);
    }
    remaining -= phase;

    /* On a closed contour, a first dash at its start is appended last, joining the dash ending there */
    const int deferred = contour->closed && index % 2 == 0;
    const double first_end = remaining;
    double position = 0.0;
    int at_end = 0;
    for (int first = 1; position < length; first = 0) {
        const double end = position + remaining;
        at_end = 0;
        if (index % 2 == 0 && !(first && deferred)) {
            int ret = append_dash(dst, m, contour, position, NGLI_MIN(end, length), 0);
            if (ret < 0)
                return ret;
            at_end = end >= length;
        }
        position = end;
        index = (index + 1) % p->count;
        remaining = get_interval(p, index);
    }

    if (!deferred)
        return 0;
    if (first_end >= length)
        return ngli_path2d_measure_append_part(m, contour, 0.0, length, 0, dst);
    return append_dash(dst, m, contour, 0.0, first_end, at_end);
}

int ngli_path2d_dash_measured(struct path2d *dst, const struct path2d *src, const struct path2d_measure *measure,
                              const double *intervals, size_t nb_intervals, float offset)
{
    ngli_path2d_clear(dst);

    double total = 0.0;
    for (size_t i = 0; i < nb_intervals; i++) {
        if (!(intervals[i] >= 0.0) || isinf(intervals[i])) {
            LOG(ERROR, "dash intervals must be positive or zero");
            return NGL_ERROR_INVALID_ARG;
        }
        total += intervals[i];
    }
    if (total <= 0.0 || !isfinite(offset))
        return ngli_path2d_copy(dst, src);

    const struct pattern pattern = {
        .intervals    = intervals,
        .nb_intervals = nb_intervals,
        .count        = nb_intervals % 2 ? 2 * nb_intervals : nb_intervals,
        .length       = nb_intervals % 2 ? 2.0 * total : total,
    };

    double nb_dashes = 0.0;
    for (size_t i = 0; i < measure->contours.count; i++)
        nb_dashes += ceil(measure->contours.data[i].length / pattern.length) * (double)(pattern.count / 2);
    if (nb_dashes > MAX_DASHES) {
        LOG(ERROR, "dashing would create more than %d dashes, the path is left undashed", MAX_DASHES);
        return ngli_path2d_copy(dst, src);
    }

    for (size_t i = 0; i < measure->contours.count; i++) {
        int ret = dash_contour(dst, measure, &measure->contours.data[i], &pattern, offset);
        if (ret < 0)
            return ret;
    }
    return 0;
}

int ngli_path2d_dash(struct path2d *dst, const struct path2d *src, const double *intervals, size_t nb_intervals,
                     float offset)
{
    struct path2d_measure measure;
    int ret = ngli_path2d_measure_init(&measure, src);
    if (ret >= 0)
        ret = ngli_path2d_dash_measured(dst, src, &measure, intervals, nb_intervals, offset);
    ngli_path2d_measure_reset(&measure);
    return ret;
}
