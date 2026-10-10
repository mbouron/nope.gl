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
#include <string.h>

#include "log.h"
#include "nopegl/nopegl.h"
#include "path2d.h"
#include "utils/cubic_to_quad.h"
#include "libnopeutil/utils.h"

#define PI_D 3.14159265358979323846

/* Number of points following each verb */
static const size_t verb_nb_points[] = {
    [NGLI_PATH2D_VERB_MOVE]  = 1,
    [NGLI_PATH2D_VERB_LINE]  = 1,
    [NGLI_PATH2D_VERB_QUAD]  = 2,
    [NGLI_PATH2D_VERB_CUBIC] = 3,
    [NGLI_PATH2D_VERB_CLOSE] = 0,
};

/* Append n elements of src to the darray a; return 0 or NGL_ERROR_MEMORY */
#define darray_try_append(a, src, n)                                            \
    (ngli_darray_try_reserve((a), (a)->count + (n)) < 0 ? NGL_ERROR_MEMORY :    \
     (memcpy((a)->data + (a)->count, (src), (n) * sizeof(*(a)->data)),          \
      (a)->count += (n), 0))

void ngli_path2d_init(struct path2d *s)
{
    memset(s, 0, sizeof(*s));
}

void ngli_path2d_reset(struct path2d *s)
{
    ngli_darray_reset(&s->verbs);
    ngli_darray_reset(&s->points);
    ngli_path2d_init(s);
}

void ngli_path2d_clear(struct path2d *s)
{
    ngli_darray_clear(&s->verbs);
    ngli_darray_clear(&s->points);
    s->contour_start = 0;
    s->contour_open = 0;
}

int ngli_path2d_is_empty(const struct path2d *s)
{
    return s->verbs.count == 0;
}

int ngli_path2d_copy(struct path2d *dst, const struct path2d *src)
{
    ngli_path2d_clear(dst);
    return ngli_path2d_append(dst, src);
}

int ngli_path2d_append(struct path2d *dst, const struct path2d *src)
{
    if (ngli_path2d_is_empty(src))
        return 0;

    const size_t points_offset = dst->points.count;
    if (darray_try_append(&dst->verbs, src->verbs.data, src->verbs.count) < 0 ||
        darray_try_append(&dst->points, src->points.data, src->points.count) < 0)
        return NGL_ERROR_MEMORY;
    dst->contour_start = points_offset + src->contour_start;
    dst->contour_open = src->contour_open;
    return 0;
}

static int push_verb(struct path2d *s, enum path2d_verb verb, const struct point *points)
{
    const uint8_t v = (uint8_t)verb;
    if (ngli_darray_try_push(&s->verbs, v) < 0)
        return NGL_ERROR_MEMORY;
    const size_t nb_points = verb_nb_points[verb];
    if (nb_points && darray_try_append(&s->points, points, nb_points) < 0) {
        s->verbs.count--;
        return NGL_ERROR_MEMORY;
    }
    return 0;
}

int ngli_path2d_move_to(struct path2d *s, float x, float y)
{
    const struct point point = {x, y};
    if (s->verbs.count && s->verbs.data[s->verbs.count - 1] == NGLI_PATH2D_VERB_MOVE) {
        s->points.data[s->points.count - 1] = point;
        return 0;
    }
    int ret = push_verb(s, NGLI_PATH2D_VERB_MOVE, &point);
    if (ret < 0)
        return ret;
    s->contour_start = s->points.count - 1;
    s->contour_open = 1;
    return 0;
}

int ngli_path2d_get_last_point(const struct path2d *s, struct point *point)
{
    if (!s->points.count)
        return 0;
    *point = s->contour_open ? s->points.data[s->points.count - 1] : s->points.data[s->contour_start];
    return 1;
}

/* Drawing starts a contour at the current point when none is open */
static int ensure_contour(struct path2d *s)
{
    if (s->contour_open)
        return 0;
    struct point start = {0.f, 0.f};
    ngli_path2d_get_last_point(s, &start);
    return ngli_path2d_move_to(s, start.x, start.y);
}

int ngli_path2d_line_to(struct path2d *s, float x, float y)
{
    int ret = ensure_contour(s);
    if (ret < 0)
        return ret;
    const struct point point = {x, y};
    return push_verb(s, NGLI_PATH2D_VERB_LINE, &point);
}

int ngli_path2d_quad_to(struct path2d *s, float cx, float cy, float x, float y)
{
    int ret = ensure_contour(s);
    if (ret < 0)
        return ret;
    const struct point points[] = {{cx, cy}, {x, y}};
    return push_verb(s, NGLI_PATH2D_VERB_QUAD, points);
}

int ngli_path2d_cubic_to(struct path2d *s, float c1x, float c1y, float c2x, float c2y, float x, float y)
{
    int ret = ensure_contour(s);
    if (ret < 0)
        return ret;
    const struct point points[] = {{c1x, c1y}, {c2x, c2y}, {x, y}};
    return push_verb(s, NGLI_PATH2D_VERB_CUBIC, points);
}

int ngli_path2d_close(struct path2d *s)
{
    if (!s->contour_open)
        return 0;
    int ret = push_verb(s, NGLI_PATH2D_VERB_CLOSE, NULL);
    if (ret < 0)
        return ret;
    s->contour_open = 0;
    return 0;
}

/*
 * Append the arc of the ellipse of center (cx, cy), radii (rx, ry) and x-axis
 * rotation phi, from angle theta sweeping dtheta (radians), as cubics of at
 * most 45 degrees. The current point must be the arc start; the arc ends
 * exactly on end when set.
 */
static int append_arc(struct path2d *s, double cx, double cy, double rx, double ry, double phi,
                      double theta, double dtheta, const struct point *end)
{
    /* Non-finite parameters: no arc, the contour goes straight to its end */
    if (!isfinite(dtheta))
        return end ? ngli_path2d_line_to(s, end->x, end->y) : 0;

    const int n = NGLI_MAX((int)ceil(fabs(dtheta) / (PI_D / 4.0) - 1e-9), 1);
    const double delta = dtheta / n;
    const double k = 4.0 / 3.0 * tan(delta / 4.0);
    const double cos_phi = cos(phi), sin_phi = sin(phi);

#define MAP_X(ux, uy) (float)(cx + rx * cos_phi * (ux) - ry * sin_phi * (uy))
#define MAP_Y(ux, uy) (float)(cy + rx * sin_phi * (ux) + ry * cos_phi * (uy))
    double a = theta;
    for (int i = 0; i < n; i++) {
        const double b = i == n - 1 ? theta + dtheta : a + delta;
        const double ca = cos(a), sa = sin(a);
        const double cb = cos(b), sb = sin(b);
        const double c1x = ca - k * sa, c1y = sa + k * ca;
        const double c2x = cb + k * sb, c2y = sb - k * cb;
        float x = MAP_X(cb, sb);
        float y = MAP_Y(cb, sb);
        if (i == n - 1 && end) {
            x = end->x;
            y = end->y;
        }
        int ret = ngli_path2d_cubic_to(s, MAP_X(c1x, c1y), MAP_Y(c1x, c1y),
                                          MAP_X(c2x, c2y), MAP_Y(c2x, c2y), x, y);
        if (ret < 0)
            return ret;
        a = b;
    }
#undef MAP_X
#undef MAP_Y
    return 0;
}

static double vector_angle(double ux, double uy, double vx, double vy)
{
    return atan2(ux * vy - uy * vx, ux * vx + uy * vy);
}

/* Endpoint to center parameterization: SVG 2 appendix B.2.4 and B.2.5 */
int ngli_path2d_arc_to(struct path2d *s, float rx, float ry, float rotation,
                       int large_arc, int sweep, float x, float y)
{
    int ret = ensure_contour(s);
    if (ret < 0)
        return ret;

    struct point start = {0};
    ngli_path2d_get_last_point(s, &start);
    if (start.x == x && start.y == y)
        return 0;

    double rxd = fabs((double)rx), ryd = fabs((double)ry);
    if (rxd == 0.0 || ryd == 0.0)
        return ngli_path2d_line_to(s, x, y);

    const double phi = fmod((double)rotation, 360.0) * PI_D / 180.0;
    const double cos_phi = cos(phi), sin_phi = sin(phi);
    const double dx2 = ((double)start.x - x) / 2.0;
    const double dy2 = ((double)start.y - y) / 2.0;
    const double x1p =  cos_phi * dx2 + sin_phi * dy2;
    const double y1p = -sin_phi * dx2 + cos_phi * dy2;

    const double lambda = (x1p * x1p) / (rxd * rxd) + (y1p * y1p) / (ryd * ryd);
    if (lambda > 1.0) {
        const double scale = sqrt(lambda);
        rxd *= scale;
        ryd *= scale;
    }

    const double rx2 = rxd * rxd, ry2 = ryd * ryd;
    const double num = rx2 * ry2 - rx2 * y1p * y1p - ry2 * x1p * x1p;
    const double den = rx2 * y1p * y1p + ry2 * x1p * x1p;
    double coef = den > 0.0 ? sqrt(NGLI_MAX(num / den, 0.0)) : 0.0;
    if (!!large_arc == !!sweep)
        coef = -coef;
    const double cxp =  coef * rxd * y1p / ryd;
    const double cyp = -coef * ryd * x1p / rxd;
    const double cx = cos_phi * cxp - sin_phi * cyp + ((double)start.x + x) / 2.0;
    const double cy = sin_phi * cxp + cos_phi * cyp + ((double)start.y + y) / 2.0;

    const double ux = (x1p - cxp) / rxd, uy = (y1p - cyp) / ryd;
    const double vx = (-x1p - cxp) / rxd, vy = (-y1p - cyp) / ryd;
    const double theta = vector_angle(1.0, 0.0, ux, uy);
    double dtheta = vector_angle(ux, uy, vx, vy);
    if (!sweep && dtheta > 0.0)
        dtheta -= 2.0 * PI_D;
    else if (sweep && dtheta < 0.0)
        dtheta += 2.0 * PI_D;

    const struct point end = {x, y};
    return append_arc(s, cx, cy, rxd, ryd, phi, theta, dtheta, &end);
}

int ngli_path2d_add_rect(struct path2d *s, const float *rect, const float *radii,
                         enum path2d_direction direction)
{
    const float x = rect[0], y = rect[1], w = rect[2], h = rect[3];
    if (!(w > 0.f) || !(h > 0.f))
        return 0;

    /* (rx, ry) of the top-left, top-right, bottom-right and bottom-left corners */
    float r[8] = {0};
    if (radii) {
        for (size_t i = 0; i < 8; i++)
            r[i] = radii[i] > 0.f ? radii[i] : 0.f;
        for (size_t i = 0; i < 4; i++) {
            if (r[2 * i] == 0.f || r[2 * i + 1] == 0.f)
                r[2 * i] = r[2 * i + 1] = 0.f;
        }
        /* Adjacent radii along each side: top, right, bottom, left */
        const float sums[] = {r[0] + r[2], r[3] + r[5], r[4] + r[6], r[7] + r[1]};
        const float sides[] = {w, h, w, h};
        float f = 1.f;
        for (size_t i = 0; i < 4; i++) {
            if (sums[i] > sides[i])
                f = NGLI_MIN(f, sides[i] / sums[i]);
        }
        for (size_t i = 0; i < 8; i++)
            r[i] *= f;
    }

    /*
     * Corners in clockwise order from the top-left one: the clockwise arc goes
     * from the entry point to the exit point, starting at angle.
     */
    const struct corner {
        struct point entry, exit, center;
        float rx, ry;
        double angle;
    } corners[] = {
        {{x, y + r[1]},         {x + r[0], y},         {x + r[0], y + r[1]},         r[0], r[1], PI_D},
        {{x + w - r[2], y},     {x + w, y + r[3]},     {x + w - r[2], y + r[3]},     r[2], r[3], -PI_D / 2.0},
        {{x + w, y + h - r[5]}, {x + w - r[4], y + h}, {x + w - r[4], y + h - r[5]}, r[4], r[5], 0.0},
        {{x + r[6], y + h},     {x, y + h - r[7]},     {x + r[6], y + h - r[7]},     r[6], r[7], PI_D / 2.0},
    };

    /* Start after the top-left corner, at the start of the top side */
    int ret = ngli_path2d_move_to(s, corners[0].exit.x, corners[0].exit.y);
    if (ret < 0)
        return ret;

    const int cw = direction == NGLI_PATH2D_DIRECTION_CW;
    for (size_t i = 0; i < 4; i++) {
        const struct corner *c = &corners[cw ? (i + 1) % 4 : (4 - i) % 4];
        const struct point from = cw ? c->entry : c->exit;
        const struct point to = cw ? c->exit : c->entry;
        /*
         * The side to the corner, except the clockwise left side to a sharp
         * top-left corner: it ends on the start, the close implies it.
         */
        const int closing = cw && i == 3 && c->rx == 0.f;
        struct point cur = {0};
        ngli_path2d_get_last_point(s, &cur);
        if ((cur.x != from.x || cur.y != from.y) && !closing &&
            (ret = ngli_path2d_line_to(s, from.x, from.y)) < 0)
            return ret;

        if (c->rx == 0.f)
            continue;
        const double start_angle = cw ? c->angle : c->angle + PI_D / 2.0;
        const double sweep = cw ? PI_D / 2.0 : -PI_D / 2.0;
        if ((ret = append_arc(s, c->center.x, c->center.y, c->rx, c->ry, 0.0, start_angle, sweep, &to)) < 0)
            return ret;
    }
    return ngli_path2d_close(s);
}

int ngli_path2d_add_ellipse(struct path2d *s, const float *c, const float *r,
                            float start_angle, float sweep_angle, enum path2d_arc_mode mode)
{
    if (!(r[0] > 0.f) || !(r[1] > 0.f) || sweep_angle == 0.f)
        return 0;

    const double theta = (double)start_angle * PI_D / 180.0;
    const int full = fabsf(sweep_angle) >= 360.f;
    const double dtheta = full ? copysign(2.0 * PI_D, sweep_angle) : (double)sweep_angle * PI_D / 180.0;
    const struct point start = {
        (float)(c[0] + r[0] * cos(theta)),
        (float)(c[1] + r[1] * sin(theta)),
    };

    const int pie = mode == NGLI_PATH2D_ARC_MODE_PIE && !full;
    int ret;
    if (pie) {
        if ((ret = ngli_path2d_move_to(s, c[0], c[1])) < 0 ||
            (ret = ngli_path2d_line_to(s, start.x, start.y)) < 0)
            return ret;
    } else if ((ret = ngli_path2d_move_to(s, start.x, start.y)) < 0) {
        return ret;
    }

    ret = append_arc(s, c[0], c[1], r[0], r[1], 0.0, theta, dtheta, full ? &start : NULL);
    if (ret < 0)
        return ret;
    return full || mode != NGLI_PATH2D_ARC_MODE_OPEN ? ngli_path2d_close(s) : 0;
}

/* Polystar vertices and tangents as in After Effects (and Lottie) */
int ngli_path2d_add_polystar(struct path2d *s, const struct path2d_polystar *params)
{
    const int32_t nb_vertices = params->star ? params->nb_points * 2 : params->nb_points;
    if (params->nb_points < 1)
        return 0;

    const double dir = params->direction == NGLI_PATH2D_DIRECTION_CCW ? -1.0 : 1.0;
    const double step = 2.0 * PI_D / nb_vertices * dir;
    double angle = -PI_D / 2.0 + (double)params->rotation * PI_D / 180.0;

    struct vertex {
        double x, y;   /* position */
        double tx, ty; /* tangent, scaled by the handle length */
    };

    struct vertex first = {0}, prev = {0};
    for (int32_t i = 0; i <= nb_vertices; i++) {
        struct vertex v = first;
        if (i < nb_vertices) {
            const int outer = !params->star || i % 2 == 0;
            const double radius = outer ? params->outer_radius : params->inner_radius;
            const double roundness = outer ? params->outer_roundness : params->inner_roundness;
            /* A quarter of the perimeter share of each outer point */
            const double handle = 2.0 * PI_D * radius / (4.0 * params->nb_points) * roundness;
            const double ca = cos(angle), sa = sin(angle);
            v = (struct vertex) {
                .x  = params->center[0] + radius * ca,
                .y  = params->center[1] + radius * sa,
                .tx = -sa * handle * dir,
                .ty =  ca * handle * dir,
            };
            angle += step;
        }

        int ret;
        if (i == 0) {
            first = v;
            ret = ngli_path2d_move_to(s, (float)v.x, (float)v.y);
        } else if (prev.tx == 0.0 && prev.ty == 0.0 && v.tx == 0.0 && v.ty == 0.0) {
            /* The last side, back to the first vertex, is implied by the close */
            ret = i < nb_vertices ? ngli_path2d_line_to(s, (float)v.x, (float)v.y) : 0;
        } else {
            ret = ngli_path2d_cubic_to(s, (float)(prev.x + prev.tx), (float)(prev.y + prev.ty),
                                          (float)(v.x - v.tx), (float)(v.y - v.ty),
                                          (float)v.x, (float)v.y);
        }
        if (ret < 0)
            return ret;
        prev = v;
    }
    return ngli_path2d_close(s);
}

/*
 * SVG path data parser, following the SVG 2 path grammar.
 */

struct svg_parser {
    const char *start;
    const char *p;
    const char *error;
};

static int is_wsp(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

static int is_digit(char c)
{
    return c >= '0' && c <= '9';
}

static int is_number_start(char c)
{
    return is_digit(c) || c == '+' || c == '-' || c == '.';
}

static void skip_wsp(struct svg_parser *ps)
{
    while (is_wsp(*ps->p))
        ps->p++;
}

static int fail(struct svg_parser *ps, const char *error)
{
    ps->error = error;
    return NGL_ERROR_INVALID_DATA;
}

/*
 * number: sign? (digits ("." digits?)? | "." digits) (("e" | "E") sign? digits)?
 * Locale independent, as SVG requires.
 */
static int parse_number(struct svg_parser *ps, float *dst)
{
    const char *p = ps->p;
    double sign = 1.0;
    if (*p == '+' || *p == '-')
        sign = *p++ == '-' ? -1.0 : 1.0;

    /* Beyond 18 significant digits, the digits only scale the exponent */
    double mantissa = 0.0;
    int nb_digits = 0, nb_significant = 0;
    int exponent = 0;
    for (; is_digit(*p); p++, nb_digits++) {
        if (nb_significant < 18) {
            mantissa = mantissa * 10.0 + (*p - '0');
            nb_significant += mantissa > 0.0;
        } else {
            exponent++;
        }
    }
    if (*p == '.') {
        p++;
        for (; is_digit(*p); p++, nb_digits++) {
            if (nb_significant < 18) {
                mantissa = mantissa * 10.0 + (*p - '0');
                nb_significant += mantissa > 0.0;
                exponent--;
            }
        }
    }
    if (!nb_digits)
        return fail(ps, "expected a number");

    if (*p == 'e' || *p == 'E') {
        const char *e = p + 1;
        int exp_sign = 1;
        if (*e == '+' || *e == '-')
            exp_sign = *e++ == '-' ? -1 : 1;
        if (!is_digit(*e))
            return fail(ps, "expected exponent digits");
        int exp_value = 0;
        for (; is_digit(*e); e++)
            exp_value = NGLI_MIN(exp_value * 10 + (*e - '0'), 1000);
        exponent += exp_sign * exp_value;
        p = e;
    }

    const double value = sign * mantissa * pow(10.0, exponent);
    if (!isfinite(value) || fabs(value) > FLT_MAX)
        return fail(ps, "number out of range");
    *dst = (float)value;
    ps->p = p;
    return 0;
}

static int parse_flag(struct svg_parser *ps, int *dst)
{
    if (*ps->p != '0' && *ps->p != '1')
        return fail(ps, "expected a flag (0 or 1)");
    *dst = *ps->p++ == '1';
    return 0;
}

/* comma_wsp: (wsp+ ","? wsp*) | ("," wsp*) */
static void skip_comma_wsp(struct svg_parser *ps)
{
    skip_wsp(ps);
    if (*ps->p == ',') {
        ps->p++;
        skip_wsp(ps);
    }
}

static int parse_numbers(struct svg_parser *ps, float *dst, size_t count)
{
    for (size_t i = 0; i < count; i++) {
        if (i > 0)
            skip_comma_wsp(ps);
        int ret = parse_number(ps, &dst[i]);
        if (ret < 0)
            return ret;
    }
    return 0;
}

/*
 * After an argument group: return 1 if another group follows (the command
 * repeats), 0 if a command or the end follows.
 */
static int has_next_group(struct svg_parser *ps)
{
    skip_wsp(ps);
    if (*ps->p == ',') {
        ps->p++;
        skip_wsp(ps);
        return 1; /* a group must follow the comma */
    }
    return is_number_start(*ps->p);
}

struct svg_state {
    struct point cur;
    struct point ctrl; /* last control point, for the smooth commands */
    char prev_cmd;     /* uppercase */
};

static int parse_command(struct svg_parser *ps, struct path2d *s, struct svg_state *st, char cmd)
{
    const int rel = cmd >= 'a' && cmd <= 'z';
    const char ucmd = rel ? (char)(cmd - 'a' + 'A') : cmd;
    const float ox = rel ? st->cur.x : 0.f;
    const float oy = rel ? st->cur.y : 0.f;
    float v[7];
    int ret;

    switch (ucmd) {
    case 'M':
        if ((ret = parse_numbers(ps, v, 2)) < 0 ||
            (ret = ngli_path2d_move_to(s, ox + v[0], oy + v[1])) < 0)
            return ret;
        st->cur = (struct point){ox + v[0], oy + v[1]};
        break;
    case 'L':
        if ((ret = parse_numbers(ps, v, 2)) < 0 ||
            (ret = ngli_path2d_line_to(s, ox + v[0], oy + v[1])) < 0)
            return ret;
        st->cur = (struct point){ox + v[0], oy + v[1]};
        break;
    case 'H':
        if ((ret = parse_numbers(ps, v, 1)) < 0 ||
            (ret = ngli_path2d_line_to(s, ox + v[0], st->cur.y)) < 0)
            return ret;
        st->cur.x = ox + v[0];
        break;
    case 'V':
        if ((ret = parse_numbers(ps, v, 1)) < 0 ||
            (ret = ngli_path2d_line_to(s, st->cur.x, oy + v[0])) < 0)
            return ret;
        st->cur.y = oy + v[0];
        break;
    case 'C':
    case 'S': {
        struct point c1;
        if (ucmd == 'C') {
            if ((ret = parse_numbers(ps, v, 6)) < 0)
                return ret;
            c1 = (struct point){ox + v[0], oy + v[1]};
        } else {
            if ((ret = parse_numbers(ps, v + 2, 4)) < 0)
                return ret;
            c1 = st->prev_cmd == 'C' || st->prev_cmd == 'S'
               ? (struct point){2.f * st->cur.x - st->ctrl.x, 2.f * st->cur.y - st->ctrl.y}
               : st->cur;
        }
        const struct point c2 = {ox + v[2], oy + v[3]};
        const struct point p = {ox + v[4], oy + v[5]};
        if ((ret = ngli_path2d_cubic_to(s, c1.x, c1.y, c2.x, c2.y, p.x, p.y)) < 0)
            return ret;
        st->ctrl = c2;
        st->cur = p;
        break;
    }
    case 'Q':
    case 'T': {
        struct point c;
        if (ucmd == 'Q') {
            if ((ret = parse_numbers(ps, v, 4)) < 0)
                return ret;
            c = (struct point){ox + v[0], oy + v[1]};
        } else {
            if ((ret = parse_numbers(ps, v + 2, 2)) < 0)
                return ret;
            c = st->prev_cmd == 'Q' || st->prev_cmd == 'T'
              ? (struct point){2.f * st->cur.x - st->ctrl.x, 2.f * st->cur.y - st->ctrl.y}
              : st->cur;
        }
        const struct point p = {ox + v[2], oy + v[3]};
        if ((ret = ngli_path2d_quad_to(s, c.x, c.y, p.x, p.y)) < 0)
            return ret;
        st->ctrl = c;
        st->cur = p;
        break;
    }
    case 'A': {
        int large_arc, sweep;
        if ((ret = parse_numbers(ps, v, 3)) < 0)
            return ret;
        skip_comma_wsp(ps);
        if ((ret = parse_flag(ps, &large_arc)) < 0)
            return ret;
        skip_comma_wsp(ps);
        if ((ret = parse_flag(ps, &sweep)) < 0)
            return ret;
        skip_comma_wsp(ps);
        if ((ret = parse_numbers(ps, v + 3, 2)) < 0)
            return ret;
        const struct point p = {ox + v[3], oy + v[4]};
        if ((ret = ngli_path2d_arc_to(s, v[0], v[1], v[2], large_arc, sweep, p.x, p.y)) < 0)
            return ret;
        st->cur = p;
        break;
    }
    default:
        return fail(ps, "unknown command");
    }

    st->prev_cmd = ucmd;
    return 0;
}

static int parse_svg(struct svg_parser *ps, struct path2d *s)
{
    struct svg_state st = {0};

    skip_wsp(ps);
    if (!*ps->p)
        return 0;
    if (*ps->p != 'M' && *ps->p != 'm')
        return fail(ps, "path data must start with a moveto");

    while (*ps->p) {
        char cmd = *ps->p++;
        if (cmd == 'Z' || cmd == 'z') {
            int ret = ngli_path2d_close(s);
            if (ret < 0)
                return ret;
            ngli_path2d_get_last_point(s, &st.cur);
            st.prev_cmd = 'Z';
            skip_wsp(ps);
            continue;
        }
        if (!strchr("MmLlHhVvCcSsQqTtAa", cmd)) {
            ps->p--;
            return fail(ps, "expected a command");
        }

        skip_wsp(ps);
        do {
            int ret = parse_command(ps, s, &st, cmd);
            if (ret < 0)
                return ret;
            /* Coordinates following a moveto are implicit linetos */
            if (cmd == 'M')
                cmd = 'L';
            else if (cmd == 'm')
                cmd = 'l';
        } while (has_next_group(ps));
    }
    return 0;
}

int ngli_path2d_add_svg(struct path2d *s, const char *svg)
{
    struct svg_parser ps = {.start = svg, .p = svg};
    int ret = parse_svg(&ps, s);
    if (ret == NGL_ERROR_INVALID_DATA)
        LOG(ERROR, "invalid SVG path data at offset %zu: %s", (size_t)(ps.p - ps.start), ps.error);
    return ret;
}

static size_t get_verb_points(enum path2d_verb verb)
{
    switch (verb) {
    case NGLI_PATH2D_VERB_MOVE:
    case NGLI_PATH2D_VERB_LINE:  return 1;
    case NGLI_PATH2D_VERB_QUAD:  return 2;
    case NGLI_PATH2D_VERB_CUBIC: return 3;
    default:                     return 0;
    }
}

/* The control points of a segment from p0 as a cubic (degree elevation) */
static void elevate(enum path2d_verb verb, struct point p0, const struct point *p, struct point *dst)
{
    switch (verb) {
    case NGLI_PATH2D_VERB_LINE:
        dst[0] = (struct point){p0.x + (p[0].x - p0.x) / 3.f, p0.y + (p[0].y - p0.y) / 3.f};
        dst[1] = (struct point){p0.x + (p[0].x - p0.x) * 2.f / 3.f, p0.y + (p[0].y - p0.y) * 2.f / 3.f};
        dst[2] = p[0];
        break;
    case NGLI_PATH2D_VERB_QUAD:
        dst[0] = (struct point){p0.x + (p[0].x - p0.x) * 2.f / 3.f, p0.y + (p[0].y - p0.y) * 2.f / 3.f};
        dst[1] = (struct point){p[1].x + (p[0].x - p[1].x) * 2.f / 3.f, p[1].y + (p[0].y - p[1].y) * 2.f / 3.f};
        dst[2] = p[1];
        break;
    default:
        memcpy(dst, p, 3 * sizeof(*dst));
        break;
    }
}

static int is_drawing(enum path2d_verb verb)
{
    return verb == NGLI_PATH2D_VERB_LINE || verb == NGLI_PATH2D_VERB_QUAD || verb == NGLI_PATH2D_VERB_CUBIC;
}

static struct point lerp(struct point a, struct point b, float t)
{
    return (struct point){a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t};
}

int ngli_path2d_interpolate(struct path2d *dst, const struct path2d *a, const struct path2d *b, float t)
{
    ngli_path2d_clear(dst);
    if (a->verbs.count != b->verbs.count)
        return NGL_ERROR_INVALID_DATA;

    const struct point *pa = a->points.data, *pb = b->points.data;
    size_t ia = 0, ib = 0;
    struct point ca = {0}, cb = {0}; /* current points */
    struct point sa = {0}, sb = {0}; /* contour starts */
    int ret = 0;
    for (size_t i = 0; i < a->verbs.count && ret >= 0; i++) {
        const enum path2d_verb va = a->verbs.data[i], vb = b->verbs.data[i];
        if (va != vb && !(is_drawing(va) && is_drawing(vb))) {
            ret = NGL_ERROR_INVALID_DATA;
            break;
        }
        if (va == NGLI_PATH2D_VERB_CLOSE) {
            ret = ngli_path2d_close(dst);
            ca = sa;
            cb = sb;
            continue;
        }
        const size_t na = get_verb_points(va), nb = get_verb_points(vb);
        if (va == vb) {
            struct point p[3];
            for (size_t k = 0; k < na; k++)
                p[k] = lerp(pa[ia + k], pb[ib + k], t);
            switch (va) {
            case NGLI_PATH2D_VERB_MOVE:  ret = ngli_path2d_move_to(dst, p[0].x, p[0].y); break;
            case NGLI_PATH2D_VERB_LINE:  ret = ngli_path2d_line_to(dst, p[0].x, p[0].y); break;
            case NGLI_PATH2D_VERB_QUAD:  ret = ngli_path2d_quad_to(dst, p[0].x, p[0].y, p[1].x, p[1].y); break;
            default: ret = ngli_path2d_cubic_to(dst, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y); break;
            }
        } else {
            struct point ea[3], eb[3], p[3];
            elevate(va, ca, &pa[ia], ea);
            elevate(vb, cb, &pb[ib], eb);
            for (size_t k = 0; k < 3; k++)
                p[k] = lerp(ea[k], eb[k], t);
            ret = ngli_path2d_cubic_to(dst, p[0].x, p[0].y, p[1].x, p[1].y, p[2].x, p[2].y);
        }
        ca = pa[ia + na - 1];
        cb = pb[ib + nb - 1];
        if (va == NGLI_PATH2D_VERB_MOVE) {
            sa = ca;
            sb = cb;
        }
        ia += na;
        ib += nb;
    }
    if (ret < 0)
        ngli_path2d_clear(dst);
    return ret;
}

void ngli_path2d_transform(struct path2d *s, const float *m)
{
    for (size_t i = 0; i < s->points.count; i++) {
        struct point *p = &s->points.data[i];
        const float x = p->x, y = p->y;
        p->x = m[0] * x + m[2] * y + m[4];
        p->y = m[1] * x + m[3] * y + m[5];
    }
}

static void bounds_add(float *bounds, float x, float y)
{
    bounds[0] = NGLI_MIN(bounds[0], x);
    bounds[1] = NGLI_MIN(bounds[1], y);
    bounds[2] = NGLI_MAX(bounds[2], x);
    bounds[3] = NGLI_MAX(bounds[3], y);
}

/* Extremum of a quadratic along one axis, at its derivative root */
static void quad_extrema(float *bounds, const struct point *p)
{
    const float d[2][3] = {
        {p[0].x, p[1].x, p[2].x},
        {p[0].y, p[1].y, p[2].y},
    };
    for (size_t axis = 0; axis < 2; axis++) {
        const float a = d[axis][0] - 2.f * d[axis][1] + d[axis][2];
        if (a == 0.f)
            continue;
        const float t = (d[axis][0] - d[axis][1]) / a;
        if (t <= 0.f || t >= 1.f)
            continue;
        const float mt = 1.f - t;
        const float x = mt * mt * p[0].x + 2.f * mt * t * p[1].x + t * t * p[2].x;
        const float y = mt * mt * p[0].y + 2.f * mt * t * p[1].y + t * t * p[2].y;
        bounds_add(bounds, x, y);
    }
}

static void cubic_eval(const struct point *p, float t, float *x, float *y)
{
    const float mt = 1.f - t;
    const float a = mt * mt * mt, b = 3.f * mt * mt * t, c = 3.f * mt * t * t, d = t * t * t;
    *x = a * p[0].x + b * p[1].x + c * p[2].x + d * p[3].x;
    *y = a * p[0].y + b * p[1].y + c * p[2].y + d * p[3].y;
}

/* Extrema of a cubic along each axis, at the roots of its derivative */
static void cubic_extrema(float *bounds, const struct point *p)
{
    const float d[2][4] = {
        {p[0].x, p[1].x, p[2].x, p[3].x},
        {p[0].y, p[1].y, p[2].y, p[3].y},
    };
    for (size_t axis = 0; axis < 2; axis++) {
        /* derivative / 3: a t^2 + b t + c */
        const float *v = d[axis];
        const float a = -v[0] + 3.f * v[1] - 3.f * v[2] + v[3];
        const float b = 2.f * (v[0] - 2.f * v[1] + v[2]);
        const float c = v[1] - v[0];
        float roots[2];
        size_t nb_roots = 0;
        if (fabsf(a) < 1e-12f) {
            if (b != 0.f)
                roots[nb_roots++] = -c / b;
        } else {
            const float disc = b * b - 4.f * a * c;
            if (disc >= 0.f) {
                const float sq = sqrtf(disc);
                roots[nb_roots++] = (-b + sq) / (2.f * a);
                roots[nb_roots++] = (-b - sq) / (2.f * a);
            }
        }
        for (size_t i = 0; i < nb_roots; i++) {
            if (roots[i] <= 0.f || roots[i] >= 1.f)
                continue;
            float x, y;
            cubic_eval(p, roots[i], &x, &y);
            bounds_add(bounds, x, y);
        }
    }
}

int ngli_path2d_get_bounds(const struct path2d *s, float *bounds)
{
    if (!s->points.count)
        return 0;

    bounds[0] = bounds[1] = FLT_MAX;
    bounds[2] = bounds[3] = -FLT_MAX;

    const struct point *points = s->points.data;
    size_t pi = 0;
    for (size_t i = 0; i < s->verbs.count; i++) {
        const enum path2d_verb verb = s->verbs.data[i];
        const size_t nb_points = verb_nb_points[verb];
        if (!nb_points)
            continue;
        const struct point *end = &points[pi + nb_points - 1];
        bounds_add(bounds, end->x, end->y);
        if (verb == NGLI_PATH2D_VERB_QUAD)
            quad_extrema(bounds, &points[pi - 1]);
        else if (verb == NGLI_PATH2D_VERB_CUBIC)
            cubic_extrema(bounds, &points[pi - 1]);
        pi += nb_points;
    }
    return 1;
}

static int push_quad(struct path2d_quad_darray *dst, struct point p0, struct point p1, struct point p2)
{
    const struct path2d_quad quad = {p0, p1, p2};
    if (ngli_darray_try_push(dst, quad) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static int push_line(struct path2d_quad_darray *dst, struct point p0, struct point p1)
{
    if (p0.x == p1.x && p0.y == p1.y)
        return 0;
    const struct point mid = {(p0.x + p1.x) * .5f, (p0.y + p1.y) * .5f};
    return push_quad(dst, p0, mid, p1);
}

int ngli_path2d_get_fill_quads(const struct path2d *s, float tolerance, struct path2d_quad_darray *dst)
{
    const struct point *points = s->points.data;
    struct point start = {0}, cur = {0};
    size_t pi = 0;
    int ret;

    for (size_t i = 0; i < s->verbs.count; i++) {
        const enum path2d_verb verb = s->verbs.data[i];
        switch (verb) {
        case NGLI_PATH2D_VERB_MOVE:
            if ((ret = push_line(dst, cur, start)) < 0)
                return ret;
            start = cur = points[pi];
            break;
        case NGLI_PATH2D_VERB_LINE:
            if ((ret = push_line(dst, cur, points[pi])) < 0)
                return ret;
            cur = points[pi];
            break;
        case NGLI_PATH2D_VERB_QUAD:
            if ((ret = push_quad(dst, cur, points[pi], points[pi + 1])) < 0)
                return ret;
            cur = points[pi + 1];
            break;
        case NGLI_PATH2D_VERB_CUBIC: {
            const struct point cubic[4] = {cur, points[pi], points[pi + 1], points[pi + 2]};
            struct cubic_converter cvt;
            cubic_converter_to_quadratics(&cvt, cubic, tolerance);
            const struct point *q = cvt.quadratics;
            for (int j = 0; j < cvt.quadratic_count; j++) {
                if ((ret = push_quad(dst, q[2 * j], q[2 * j + 1], q[2 * j + 2])) < 0)
                    return ret;
            }
            cur = points[pi + 2];
            break;
        }
        case NGLI_PATH2D_VERB_CLOSE:
            if ((ret = push_line(dst, cur, start)) < 0)
                return ret;
            cur = start;
            break;
        }
        pi += verb_nb_points[verb];
    }
    return push_line(dst, cur, start);
}
