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

#include <nopegpu/nopegpu.h>

#include "internal.h"
#include "libnopeutil/darray.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"
#include "log.h"
#include "path.h"
#include "path2d.h"
#include "path2d_stroke.h"
#include "slug.h"
#include "utils/cubic_to_quad.h"

#define NGLI_SLUG_BAND_TEX_WIDTH 4096
#define NGLI_SLUG_CUBIC_TO_QUAD_TOLERANCE 0.01f
#define NGLI_SLUG_MIN_TEX_WIDTH 64
#define NGLI_SLUG_STROKE_ELEMENT_TEXELS 6
#define NGLI_SLUG_STROKE_MAX_GRID 64

NGLI_DECLARE_DARRAY_WITH_NAME(slug_texel_darray, struct ngli_vec4);

struct glyph_entry {
    struct slug_glyph_data data;
    struct path2d_quad_darray curves;
    struct path2d_stroke_element_darray stroke_elements;
    float stroke_half_width; /* positive for a stroke */
    int32_t curve_start;     /* first curve texel */
    int32_t header_start;    /* first band header texel */
};

struct band_entry {
    int32_t curve_index;
    float min, max; /* extent of the curve along the rays of the band */
};

NGLI_DECLARE_DARRAY_WITH_NAME(band_entry_darray, struct band_entry);

/* Curves of a band by descending maximum and by ascending minimum along its rays */
struct band_lists {
    struct band_entry_darray desc;
    struct band_entry_darray asc;
};

struct slug {
    struct ngl_ctx *ctx;
    NGLI_DARRAY(struct glyph_entry) glyphs;

    /* Packed texture data (built during finalize) */
    struct slug_texel_darray curve_texels; /* float[4] per texel */
    struct slug_texel_darray band_texels;  /* float[4] per texel */
    struct band_lists band_lists;          /* scratch of the band being written */

    /*
     * Keep single-row textures narrow. Multiple rows use the fixed width
     * expected by the shader's address calculations.
     */
    struct ngpu_texture *curve_texture;
    struct ngpu_texture *band_texture;
};

struct slug *ngli_slug_create(struct ngl_ctx *ctx)
{
    struct slug *s = ngli_try_calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->ctx = ctx;
    return s;
}

static void get_texture_size(size_t nb_texels, uint32_t *width, uint32_t *height)
{
    *width = NGLI_SLUG_MIN_TEX_WIDTH;
    *height = 1;
    while (*width < NGLI_SLUG_BAND_TEX_WIDTH && *width < nb_texels)
        *width *= 2;
    while ((size_t)*width * *height < nb_texels)
        *height *= 2;
}

static int ensure_texture_capacity(struct slug *s, struct ngpu_texture **texturep, size_t nb_texels)
{
    uint32_t width, height;
    get_texture_size(nb_texels, &width, &height);
    if (*texturep) {
        const struct ngpu_texture_params *params = ngpu_texture_get_params(*texturep);
        if (params->width >= width && params->height >= height)
            return 0;
        width = NGLI_MAX(width, params->width);
        height = NGLI_MAX(height, params->height);
    }

    struct ngpu_ctx *gpu_ctx = s->ctx->gpu_ctx;
    struct ngpu_texture *texture = ngpu_texture_create(gpu_ctx);
    if (!texture)
        return NGL_ERROR_MEMORY;

    const struct ngpu_texture_params tex_params = {
        .type       = NGPU_TEXTURE_TYPE_2D,
        .width      = width,
        .height     = height,
        .format     = NGPU_FORMAT_R32G32B32A32_SFLOAT,
        .min_filter = NGPU_FILTER_NEAREST,
        .mag_filter = NGPU_FILTER_NEAREST,
        .usage      = NGPU_TEXTURE_USAGE_TRANSFER_DST_BIT | NGPU_TEXTURE_USAGE_SAMPLED_BIT,
    };
    int ret = ngpu_texture_init(texture, &tex_params);
    if (ret < 0) {
        ngpu_texture_freep(&texture);
        return ret;
    }

    ngpu_texture_freep(texturep);
    *texturep = texture;
    return 0;
}

int ngli_slug_init(struct slug *s)
{
    return 0;
}

int ngli_slug_prefetch(struct slug *s)
{
    int ret = ensure_texture_capacity(s, &s->curve_texture, 0);
    if (ret < 0)
        return ret;
    return ensure_texture_capacity(s, &s->band_texture, 0);
}

void ngli_slug_release(struct slug *s)
{
    ngpu_texture_freep(&s->curve_texture);
    ngpu_texture_freep(&s->band_texture);
}

/*
 * Convert path segments to quadratic bezier curves and collect them.
 */
static int collect_curves(struct slug *s, const struct path *path, uint32_t flags,
                          struct path2d_quad_darray *curves_out, float bounds[4])
{
    const struct ngli_path_segment_darray *segments = ngli_path_get_segments(path);
    const struct path_segment *segs = segments->data;
    const size_t nb_segs = segments->count;

    float last[2] = {0.f, 0.f};
    float subpath_start[2] = {0.f, 0.f};

    bounds[0] = bounds[1] = 1e30f;
    bounds[2] = bounds[3] = -1e30f;

    for (size_t i = 0; i < nb_segs; i++) {
        const struct path_segment *seg = &segs[i];

        if (seg->flags & NGLI_PATH_SEGMENT_FLAG_NEW_ORIGIN) {
            /* Close previous sub-path if auto-close is requested */
            if ((flags & NGLI_SLUG_FLAG_PATH_AUTO_CLOSE) && i > 0) {
                if (last[0] != subpath_start[0] || last[1] != subpath_start[1]) {
                    const struct path2d_quad closing = {
                        .p0 = {last[0], last[1]},
                        .p1 = {(last[0] + subpath_start[0]) * .5f, (last[1] + subpath_start[1]) * .5f},
                        .p2 = {subpath_start[0], subpath_start[1]},
                    };
                    if (ngli_darray_try_push(curves_out, closing) < 0)
                        return NGL_ERROR_MEMORY;
                }
            }
            subpath_start[0] = seg->bezier_x[0];
            subpath_start[1] = seg->bezier_y[0];
        }

        const float start[2] = {seg->bezier_x[0], seg->bezier_y[0]};

        if (seg->degree == 1) {
            /* Line: degenerate quadratic with midpoint as control */
            const float end[2] = {seg->bezier_x[1], seg->bezier_y[1]};
            const struct path2d_quad c = {
                .p0 = {start[0], start[1]},
                .p1 = {(start[0] + end[0]) * .5f, (start[1] + end[1]) * .5f},
                .p2 = {end[0], end[1]},
            };
            if (ngli_darray_try_push(curves_out, c) < 0)
                return NGL_ERROR_MEMORY;
            last[0] = end[0];
            last[1] = end[1];
        } else if (seg->degree == 2) {
            /* Quadratic bezier: use directly */
            const struct path2d_quad c = {
                .p0 = {seg->bezier_x[0], seg->bezier_y[0]},
                .p1 = {seg->bezier_x[1], seg->bezier_y[1]},
                .p2 = {seg->bezier_x[2], seg->bezier_y[2]},
            };
            if (ngli_darray_try_push(curves_out, c) < 0)
                return NGL_ERROR_MEMORY;
            last[0] = seg->bezier_x[2];
            last[1] = seg->bezier_y[2];
        } else if (seg->degree == 3) {
            /* Cubic bezier: convert to quadratics */
            const struct point cubic[4] = {
                {seg->bezier_x[0], seg->bezier_y[0]},
                {seg->bezier_x[1], seg->bezier_y[1]},
                {seg->bezier_x[2], seg->bezier_y[2]},
                {seg->bezier_x[3], seg->bezier_y[3]},
            };
            struct cubic_converter cvt;
            cubic_converter_to_quadratics(&cvt, cubic, NGLI_SLUG_CUBIC_TO_QUAD_TOLERANCE);
            const struct point *quads = cvt.quadratics;
            for (int j = 0; j < cvt.quadratic_count; j++) {
                const struct path2d_quad c = {quads[2 * j + 0], quads[2 * j + 1], quads[2 * j + 2]};
                if (ngli_darray_try_push(curves_out, c) < 0)
                    return NGL_ERROR_MEMORY;
            }
            last[0] = seg->bezier_x[3];
            last[1] = seg->bezier_y[3];
        }

        /* Update bounds */
        for (int d = 0; d <= seg->degree; d++) {
            bounds[0] = NGLI_MIN(bounds[0], seg->bezier_x[d]);
            bounds[1] = NGLI_MIN(bounds[1], seg->bezier_y[d]);
            bounds[2] = NGLI_MAX(bounds[2], seg->bezier_x[d]);
            bounds[3] = NGLI_MAX(bounds[3], seg->bezier_y[d]);
        }
    }

    /* Close last sub-path if auto-close */
    if ((flags & NGLI_SLUG_FLAG_PATH_AUTO_CLOSE) && nb_segs > 0) {
        if (last[0] != subpath_start[0] || last[1] != subpath_start[1]) {
            const struct path2d_quad closing = {
                .p0 = {last[0], last[1]},
                .p1 = {(last[0] + subpath_start[0]) * .5f, (last[1] + subpath_start[1]) * .5f},
                .p2 = {subpath_start[0], subpath_start[1]},
            };
            if (ngli_darray_try_push(curves_out, closing) < 0)
                return NGL_ERROR_MEMORY;
        }
    }

    return 0;
}

int ngli_slug_add_glyph(struct slug *s, const struct path *path, uint32_t flags,
                        float glyph_w, float glyph_h)
{
    struct glyph_entry entry = {0};

    float bounds[4];
    int ret = collect_curves(s, path, flags, &entry.curves, bounds);
    if (ret < 0) {
        ngli_darray_reset(&entry.curves);
        return ret;
    }

    /* Use provided glyph dimensions for em bounds, falling back to path bounds */
    if (glyph_w > 0.f && glyph_h > 0.f) {
        entry.data.em_bounds[0] = 0.f;
        entry.data.em_bounds[1] = 0.f;
        entry.data.em_bounds[2] = glyph_w;
        entry.data.em_bounds[3] = glyph_h;
    } else {
        entry.data.em_bounds[0] = bounds[0];
        entry.data.em_bounds[1] = bounds[1];
        entry.data.em_bounds[2] = bounds[2];
        entry.data.em_bounds[3] = bounds[3];
    }

    if (ngli_darray_try_push(&s->glyphs, entry) < 0) {
        ngli_darray_reset(&entry.curves);
        return NGL_ERROR_MEMORY;
    }

    /* Return glyph index; full data available after ngli_slug_finalize() via ngli_slug_get_glyph_data() */
    return (int)s->glyphs.count - 1;
}

int ngli_slug_add_curves(struct slug *s, const struct path2d_quad *curves, size_t nb_curves)
{
    struct glyph_entry entry = {0};

    for (size_t i = 0; i < nb_curves; i++) {
        const struct path2d_quad *c = &curves[i];
        const struct point *points[] = {&c->p0, &c->p1, &c->p2};
        for (size_t j = 0; j < NGLI_ARRAY_SIZE(points); j++) {
            const struct point *p = points[j];
            float *b = entry.data.em_bounds;
            if (i == 0 && j == 0) {
                b[0] = b[2] = p->x;
                b[1] = b[3] = p->y;
            }
            b[0] = NGLI_MIN(b[0], p->x);
            b[1] = NGLI_MIN(b[1], p->y);
            b[2] = NGLI_MAX(b[2], p->x);
            b[3] = NGLI_MAX(b[3], p->y);
        }
    }

    if (nb_curves && ngli_darray_try_reserve(&entry.curves, nb_curves) < 0)
        return NGL_ERROR_MEMORY;
    for (size_t i = 0; i < nb_curves; i++)
        ngli_darray_push(&entry.curves, curves[i]);

    if (ngli_darray_try_push(&s->glyphs, entry) < 0) {
        ngli_darray_reset(&entry.curves);
        return NGL_ERROR_MEMORY;
    }
    return (int)s->glyphs.count - 1;
}

/* Bounds of the points an element covers: within its reach of its points */
static void get_element_bounds(const struct path2d_stroke_element *e, float hw, float *bounds)
{
    float reach = hw;
    size_t nb_points = 1;
    switch (e->shape) {
    case NGLI_PATH2D_STROKE_SHAPE_CURVE:
        nb_points = 3;
        break;
    case NGLI_PATH2D_STROKE_SHAPE_JOIN: {
        /* Miters: the tip, at hw / cos(turn / 2) from the vertex */
        const float d = e->t[0].x * e->t[1].x + e->t[0].y * e->t[1].y;
        reach = hw / sqrtf(NGLI_MAX((1.f + d) / 2.f, 1e-12f));
        break;
    }
    case NGLI_PATH2D_STROKE_SHAPE_CAP:
    case NGLI_PATH2D_STROKE_SHAPE_SQUARE:
        reach = hw * 1.41421356f; /* the box corners */
        break;
    default:
        break;
    }
    bounds[0] = bounds[2] = e->p[0].x;
    bounds[1] = bounds[3] = e->p[0].y;
    for (size_t i = 1; i < nb_points; i++) {
        bounds[0] = NGLI_MIN(bounds[0], e->p[i].x);
        bounds[1] = NGLI_MIN(bounds[1], e->p[i].y);
        bounds[2] = NGLI_MAX(bounds[2], e->p[i].x);
        bounds[3] = NGLI_MAX(bounds[3], e->p[i].y);
    }
    bounds[0] -= reach;
    bounds[1] -= reach;
    bounds[2] += reach;
    bounds[3] += reach;
}

int ngli_slug_add_stroke(struct slug *s, const struct path2d_stroke_element *elements, size_t nb_elements,
                         float half_width)
{
    if (!(half_width > 0.f))
        return NGL_ERROR_INVALID_ARG;

    struct glyph_entry entry = {.stroke_half_width = half_width};
    float *b = entry.data.em_bounds;
    for (size_t i = 0; i < nb_elements; i++) {
        float eb[4];
        get_element_bounds(&elements[i], half_width, eb);
        if (i == 0)
            memcpy(b, eb, sizeof(eb));
        b[0] = NGLI_MIN(b[0], eb[0]);
        b[1] = NGLI_MIN(b[1], eb[1]);
        b[2] = NGLI_MAX(b[2], eb[2]);
        b[3] = NGLI_MAX(b[3], eb[3]);
    }

    if (nb_elements && ngli_darray_try_reserve(&entry.stroke_elements, nb_elements) < 0)
        return NGL_ERROR_MEMORY;
    for (size_t i = 0; i < nb_elements; i++)
        ngli_darray_push(&entry.stroke_elements, elements[i]);

    if (ngli_darray_try_push(&s->glyphs, entry) < 0) {
        ngli_darray_reset(&entry.stroke_elements);
        return NGL_ERROR_MEMORY;
    }
    return (int)s->glyphs.count - 1;
}

static void reset_glyph(struct glyph_entry *glyph)
{
    ngli_darray_reset(&glyph->curves);
    ngli_darray_reset(&glyph->stroke_elements);
}

void ngli_slug_clear(struct slug *s)
{
    for (size_t i = 0; i < s->glyphs.count; i++)
        reset_glyph(&s->glyphs.data[i]);
    ngli_darray_clear(&s->glyphs);
}

static int cmp_band_entry_desc(const void *a, const void *b)
{
    const struct band_entry *ea = a;
    const struct band_entry *eb = b;
    if (ea->max > eb->max)
        return -1;
    if (ea->max < eb->max)
        return 1;
    return 0;
}

static int cmp_band_entry_asc(const void *a, const void *b)
{
    const struct band_entry *ea = a;
    const struct band_entry *eb = b;
    if (ea->min < eb->min)
        return -1;
    if (ea->min > eb->min)
        return 1;
    return 0;
}

/*
 * Compute the second difference before translating to the fragment so
 * rounding of the translated control points does not affect it.
 *
 * Snap small residuals from midpoint construction and cubic conversion.
 * The tolerance is a heuristic, about 4*FLT_EPSILON for binary32, with no
 * derived error bound. For FLT_EPSILON, see C11 draft N1570, 5.2.4.2.2:
 * https://www.open-std.org/jtc1/sc22/wg14/www/docs/n1570.pdf#page=51
 *
 * The cutoff grows with distance from the origin and can discard real
 * curvature. Since the shader keeps its linear coefficient, zeroing a
 * also shifts the evaluated endpoint by -a.
 */
static float second_difference(float p0, float p1, float p2)
{
    const double a = (double)p0 - 2.0 * p1 + p2;
    return fabs(a) <= 4.8e-7 * (fabs(p0) + fabs(p2)) ? 0.f : (float)a;
}

static int push_texel(struct slug_texel_darray *texels, float x, float y, float z, float w)
{
    const struct ngli_vec4 v = {{x, y, z, w}};
    if (ngli_darray_try_push(texels, v) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static int pad_texels(struct slug_texel_darray *texels, size_t count)
{
    if (texels->count >= count)
        return 0;
    if (ngli_darray_try_reserve(texels, count) < 0)
        return NGL_ERROR_MEMORY;
    memset(texels->data + texels->count, 0, (count - texels->count) * sizeof(*texels->data));
    texels->count = count;
    return 0;
}

static int ensure_band_texels_in_row(struct slug *s, int32_t n)
{
    if (n > NGLI_SLUG_BAND_TEX_WIDTH) {
        LOG(ERROR, "%d slug band texels do not fit in a texture row", n);
        return NGL_ERROR_LIMIT_EXCEEDED;
    }

    const int32_t x = (int32_t)s->band_texels.count % NGLI_SLUG_BAND_TEX_WIDTH;
    if (x + n <= NGLI_SLUG_BAND_TEX_WIDTH)
        return 0;

    const int32_t pad = NGLI_SLUG_BAND_TEX_WIDTH - x;
    return pad_texels(&s->band_texels, s->band_texels.count + (size_t)pad);
}

static int upload_texture(struct slug *s, struct slug_texel_darray *texels, struct ngpu_texture **texturep)
{
    int ret = ensure_texture_capacity(s, texturep, texels->count);
    if (ret < 0)
        return ret;

    /* Upload only the used rows; the shader never reads the spare capacity */
    const struct ngpu_texture_params *params = ngpu_texture_get_params(*texturep);
    const size_t nb_rows = NGLI_MAX((texels->count + params->width - 1) / params->width, 1);
    ret = pad_texels(texels, nb_rows * params->width);
    if (ret < 0)
        return ret;

    const struct ngpu_texture_transfer_params transfer_params = {
        .pixels_per_row = params->width,
        .width          = params->width,
        .height         = (uint32_t)nb_rows,
        .depth          = params->depth,
        .layer_count    = 1,
    };
    return ngpu_texture_upload_with_params(*texturep, (const uint8_t *)texels->data, &transfer_params);
}

/* Coordinate of a point along an axis: 0 for x, 1 for y */
static float get_coord(const struct point *p, int axis)
{
    return axis ? p->y : p->x;
}

/*
 * Balance the estimated curve visits on either side of the split. Test
 * the curve maxima, keeping curves with the same maximum together. The
 * estimate omits the shader's half-pixel coverage margin.
 */
static float get_band_split(const struct band_lists *lists)
{
    const struct band_entry *desc = lists->desc.data;
    const struct band_entry *asc = lists->asc.data;
    const size_t nb_entries = lists->desc.count;

    float split = 0.f;
    size_t best = SIZE_MAX;
    size_t nb_before = nb_entries;
    for (size_t i = 0; i < nb_entries; i++) {
        const float x = desc[i].max;
        if (i + 1 < nb_entries && desc[i + 1].max == x)
            continue;
        while (nb_before > 0 && asc[nb_before - 1].min > x)
            nb_before--;
        const size_t longest = NGLI_MAX(i + 1, nb_before);
        if (longest < best) {
            best = longest;
            split = x;
        }
    }
    return split;
}

/*
 * Keep each list in one row: the shader increments x without wrapping.
 * Offsets are relative to the glyph headers.
 */
static int write_curve_list(struct slug *s, const struct glyph_entry *glyph, const struct band_entry_darray *entries,
                            int32_t *offset)
{
    int ret = ensure_band_texels_in_row(s, (int32_t)entries->count);
    if (ret < 0)
        return ret;
    *offset = (int32_t)s->band_texels.count - glyph->header_start;
    for (size_t i = 0; i < entries->count; i++) {
        const int32_t curve_texel = glyph->curve_start + entries->data[i].curve_index * 2;
        const int32_t cx = curve_texel % NGLI_SLUG_BAND_TEX_WIDTH;
        const int32_t cy = curve_texel / NGLI_SLUG_BAND_TEX_WIDTH;
        ret = push_texel(&s->band_texels, (float)cx, (float)cy, 0.f, 0.f);
        if (ret < 0)
            return ret;
    }
    return 0;
}

/*
 * axis is the ray direction (0 for x, 1 for y); the band slices the other
 * axis. Store both orders so either ray can stop early.
 */
static int write_band(struct slug *s, const struct glyph_entry *glyph, int axis, int32_t band)
{
    const struct slug_glyph_data *data = &glyph->data;
    const struct path2d_quad *curves = glyph->curves.data;
    const size_t nb_curves = glyph->curves.count;
    struct band_lists *lists = &s->band_lists;
    const int cross = !axis;

    const int32_t nb_bands = data->band_max[axis] + 1;
    const float start = data->em_bounds[cross];
    const float size = data->em_bounds[cross + 2] - start;
    const float lo = start + size * (float)band / (float)nb_bands;
    const float hi = start + size * (float)(band + 1) / (float)nb_bands;

    ngli_darray_clear(&lists->desc);
    ngli_darray_clear(&lists->asc);
    for (size_t ci = 0; ci < nb_curves; ci++) {
        const struct path2d_quad *c = &curves[ci];
        const float c0 = get_coord(&c->p0, cross), c1 = get_coord(&c->p1, cross), c2 = get_coord(&c->p2, cross);
        if (NGLI_MAX(NGLI_MAX(c0, c1), c2) >= lo && NGLI_MIN(NGLI_MIN(c0, c1), c2) <= hi) {
            const float a0 = get_coord(&c->p0, axis), a1 = get_coord(&c->p1, axis), a2 = get_coord(&c->p2, axis);
            const struct band_entry e = {
                .curve_index = (int32_t)ci,
                .min         = NGLI_MIN(NGLI_MIN(a0, a1), a2),
                .max         = NGLI_MAX(NGLI_MAX(a0, a1), a2),
            };
            if (ngli_darray_try_push(&lists->desc, e) < 0 || ngli_darray_try_push(&lists->asc, e) < 0)
                return NGL_ERROR_MEMORY;
        }
    }

    const size_t nb_entries = lists->desc.count;
    if (nb_entries > 1) {
        qsort(lists->desc.data, nb_entries, sizeof(*lists->desc.data), cmp_band_entry_desc);
        qsort(lists->asc.data, nb_entries, sizeof(*lists->asc.data), cmp_band_entry_asc);
    }

    int32_t desc_offset, asc_offset;
    int ret = write_curve_list(s, glyph, &lists->desc, &desc_offset);
    if (ret < 0)
        return ret;
    ret = write_curve_list(s, glyph, &lists->asc, &asc_offset);
    if (ret < 0)
        return ret;

    /*
     * Band header: (count, offset to the descending list, offset to the
     * ascending list, split), the vertical bands after the horizontal ones
     */
    const int32_t header_index = axis ? data->band_max[0] + 1 + band : band;
    s->band_texels.data[glyph->header_start + header_index] = (struct ngli_vec4){{
        (float)nb_entries, (float)desc_offset, (float)asc_offset, get_band_split(lists),
    }};
    return 0;
}

static int finalize_fill_glyph(struct slug *s, struct glyph_entry *glyph)
{
    int ret;
    const struct path2d_quad *curves = glyph->curves.data;
    const size_t nb_curves = glyph->curves.count;

    /* Write all curves for this glyph to the curve texture */
    glyph->curve_start = (int32_t)s->curve_texels.count;
    for (size_t i = 0; i < nb_curves; i++) {
        const struct path2d_quad *c = &curves[i];
        /* Texel 0: (p0.x, p0.y, p1.x, p1.y) */
        ret = push_texel(&s->curve_texels, c->p0.x, c->p0.y, c->p1.x, c->p1.y);
        if (ret < 0)
            return ret;
        /* Texel 1: (p2.x, p2.y, a.x, a.y), a the second difference */
        ret = push_texel(&s->curve_texels, c->p2.x, c->p2.y,
                         second_difference(c->p0.x, c->p1.x, c->p2.x),
                         second_difference(c->p0.y, c->p1.y, c->p2.y));
        if (ret < 0)
            return ret;
    }

    /* Compute band counts */
    const float bx0 = glyph->data.em_bounds[0];
    const float by0 = glyph->data.em_bounds[1];
    const float bx1 = glyph->data.em_bounds[2];
    const float by1 = glyph->data.em_bounds[3];
    const float em_w = bx1 - bx0;
    const float em_h = by1 - by0;

    int32_t nb_hbands, nb_vbands;
    if (nb_curves == 0) {
        nb_hbands = 1;
        nb_vbands = 1;
    } else {
        const int32_t n = (int32_t)ceilf(sqrtf((float)nb_curves));
        nb_hbands = NGLI_CLAMP(n, 1, 255);
        nb_vbands = NGLI_CLAMP(n, 1, 255);
    }

    /* Record glyph location in band texture */
    ret = ensure_band_texels_in_row(s, nb_hbands + nb_vbands);
    if (ret < 0)
        return ret;
    glyph->header_start = (int32_t)s->band_texels.count;
    glyph->data.glyph_loc[0] = glyph->header_start % NGLI_SLUG_BAND_TEX_WIDTH;
    glyph->data.glyph_loc[1] = glyph->header_start / NGLI_SLUG_BAND_TEX_WIDTH;
    glyph->data.band_max[0] = nb_hbands - 1;
    glyph->data.band_max[1] = nb_vbands - 1;

    /* Band transform: maps em-space coord to band index */
    if (em_w > 0.f)
        glyph->data.band_transform[0] = (float)nb_vbands / em_w;
    else
        glyph->data.band_transform[0] = 0.f;
    if (em_h > 0.f)
        glyph->data.band_transform[1] = (float)nb_hbands / em_h;
    else
        glyph->data.band_transform[1] = 0.f;
    glyph->data.band_transform[2] = -bx0 * glyph->data.band_transform[0];
    glyph->data.band_transform[3] = -by0 * glyph->data.band_transform[1];

    /* Reserve space for band headers (nb_hbands + nb_vbands entries) */
    ret = pad_texels(&s->band_texels, s->band_texels.count + (size_t)(nb_hbands + nb_vbands));
    if (ret < 0)
        return ret;

    /* Horizontal bands (slices of the y-axis, rays along x), then vertical bands */
    for (int axis = 0; axis < 2; axis++) {
        for (int32_t j = 0; j <= glyph->data.band_max[axis]; j++) {
            ret = write_band(s, glyph, axis, j);
            if (ret < 0)
                return ret;
        }
    }
    return 0;
}

/* Range of the grid cells overlapping bounds, along one axis */
static void get_cell_range(float lo, float hi, float origin, float cells_per_unit, int32_t nb_cells,
                           int32_t *first, int32_t *last)
{
    /* Clamped before the conversion: NaN goes to the first cell */
    const float max_cell = (float)(nb_cells - 1);
    *first = (int32_t)NGLI_CLAMP(floorf((lo - origin) * cells_per_unit), 0.f, max_cell);
    *last  = (int32_t)NGLI_CLAMP(floorf((hi - origin) * cells_per_unit), 0.f, max_cell);
}

/*
 * Stroke glyph: the elements in the curve texture, then a grid over the
 * stroke bounds in the band texture, each cell listing the elements whose
 * bounds overlap it. The glyph data maps a position to its cell like the
 * fill bands: band_transform gives the cell coordinates, band_max the last
 * cell.
 */
static int finalize_stroke_glyph(struct slug *s, struct glyph_entry *glyph)
{
    const struct path2d_stroke_element *elements = glyph->stroke_elements.data;
    const size_t nb_elements = glyph->stroke_elements.count;
    const float hw = glyph->stroke_half_width;
    int32_t *cell_offsets = NULL, *cell_fill = NULL, *cell_elements = NULL;
    int32_t (*cell_ranges)[4] = NULL;
    int ret;

    int32_t *element_texels = ngli_calloc(NGLI_MAX(nb_elements, 1), sizeof(*element_texels));
    if (!element_texels)
        return NGL_ERROR_MEMORY;

    /* Elements: a fixed number of texels each, never straddling a row */
    for (size_t i = 0; i < nb_elements; i++) {
        while (s->curve_texels.count % NGLI_SLUG_BAND_TEX_WIDTH >
               NGLI_SLUG_BAND_TEX_WIDTH - NGLI_SLUG_STROKE_ELEMENT_TEXELS) {
            if ((ret = push_texel(&s->curve_texels, 0.f, 0.f, 0.f, 0.f)) < 0)
                goto end;
        }
        element_texels[i] = (int32_t)s->curve_texels.count;
        /* (shape, flags, p0) (p1, p2) (t0, t2) (t1, t3) then the soft edges (p, tangent angle, distance) */
        const struct path2d_stroke_element *e = &elements[i];
        const struct path2d_stroke_edge *b = &e->edges[0], *a = &e->edges[1];
        if ((ret = push_texel(&s->curve_texels, (float)e->shape, (float)e->flags, e->p[0].x, e->p[0].y)) < 0 ||
            (ret = push_texel(&s->curve_texels, e->p[1].x, e->p[1].y, e->p[2].x, e->p[2].y)) < 0 ||
            (ret = push_texel(&s->curve_texels, e->t[0].x, e->t[0].y, e->t[2].x, e->t[2].y)) < 0 ||
            (ret = push_texel(&s->curve_texels, e->t[1].x, e->t[1].y, e->t[3].x, e->t[3].y)) < 0 ||
            (ret = push_texel(&s->curve_texels, b->p.x, b->p.y, atan2f(b->t.y, b->t.x), b->distance)) < 0 ||
            (ret = push_texel(&s->curve_texels, a->p.x, a->p.y, atan2f(a->t.y, a->t.x), a->distance)) < 0)
            goto end;
    }

    /* About one cell per element, following the bounds aspect ratio */
    const float *b = glyph->data.em_bounds;
    const float w = b[2] - b[0];
    const float h = b[3] - b[1];
    int32_t nx = 1, ny = 1;
    if (w > 0.f && h > 0.f && nb_elements > 1) {
        const float n = (float)nb_elements;
        nx = (int32_t)NGLI_CLAMP(ceilf(sqrtf(n * w / h)), 1.f, (float)NGLI_SLUG_STROKE_MAX_GRID);
        ny = (int32_t)NGLI_CLAMP(ceilf(n / (float)nx), 1.f, (float)NGLI_SLUG_STROKE_MAX_GRID);
    }
    const float cells_per_unit_x = w > 0.f ? (float)nx / w : 0.f;
    const float cells_per_unit_y = h > 0.f ? (float)ny / h : 0.f;
    glyph->data.band_transform[0] = cells_per_unit_x;
    glyph->data.band_transform[1] = cells_per_unit_y;
    glyph->data.band_transform[2] = -b[0] * cells_per_unit_x;
    glyph->data.band_transform[3] = -b[1] * cells_per_unit_y;
    glyph->data.band_max[0] = nx - 1;
    glyph->data.band_max[1] = ny - 1;

    /* Bucket the elements by cell: counts, then offsets, then indices */
    const size_t nb_cells = (size_t)nx * (size_t)ny;
    cell_offsets = ngli_calloc(nb_cells + 1, sizeof(*cell_offsets));
    cell_fill = ngli_calloc(nb_cells, sizeof(*cell_fill));
    cell_ranges = ngli_calloc(NGLI_MAX(nb_elements, 1), sizeof(*cell_ranges));
    if (!cell_offsets || !cell_fill || !cell_ranges) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }

    /* Elements bounds are dilated a little against rounding at cell edges */
    const float epsilon = 1e-4f * NGLI_MAX(w, h);
    for (size_t i = 0; i < nb_elements; i++) {
        float eb[4];
        get_element_bounds(&elements[i], hw, eb);
        int32_t *r = cell_ranges[i];
        get_cell_range(eb[0] - epsilon, eb[2] + epsilon, b[0], cells_per_unit_x, nx, &r[0], &r[1]);
        get_cell_range(eb[1] - epsilon, eb[3] + epsilon, b[1], cells_per_unit_y, ny, &r[2], &r[3]);
        for (int32_t y = r[2]; y <= r[3]; y++)
            for (int32_t x = r[0]; x <= r[1]; x++)
                cell_offsets[(size_t)y * (size_t)nx + (size_t)x + 1]++;
    }
    for (size_t c = 0; c < nb_cells; c++)
        cell_offsets[c + 1] += cell_offsets[c];
    cell_elements = ngli_calloc((size_t)NGLI_MAX(cell_offsets[nb_cells], 1), sizeof(*cell_elements));
    if (!cell_elements) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    for (size_t i = 0; i < nb_elements; i++) {
        const int32_t *r = cell_ranges[i];
        for (int32_t y = r[2]; y <= r[3]; y++) {
            for (int32_t x = r[0]; x <= r[1]; x++) {
                const size_t cell = (size_t)y * (size_t)nx + (size_t)x;
                cell_elements[cell_offsets[cell] + cell_fill[cell]++] = (int32_t)i;
            }
        }
    }

    /* Cell headers on a single row, then the element lists */
    if ((ret = ensure_band_texels_in_row(s, (int32_t)nb_cells)) < 0)
        goto end;
    glyph->header_start = (int32_t)s->band_texels.count;
    glyph->data.glyph_loc[0] = glyph->header_start % NGLI_SLUG_BAND_TEX_WIDTH;
    glyph->data.glyph_loc[1] = glyph->header_start / NGLI_SLUG_BAND_TEX_WIDTH;
    if ((ret = pad_texels(&s->band_texels, s->band_texels.count + nb_cells)) < 0)
        goto end;

    for (size_t c = 0; c < nb_cells; c++) {
        const int32_t count = cell_offsets[c + 1] - cell_offsets[c];
        if ((ret = ensure_band_texels_in_row(s, count)) < 0)
            goto end;
        /* Cell header: (count, offset to the element list) */
        const int32_t offset = (int32_t)s->band_texels.count - glyph->header_start;
        s->band_texels.data[glyph->header_start + (int32_t)c] = (struct ngli_vec4){{
            (float)count, (float)offset, 0.f, 0.f,
        }};
        for (int32_t i = 0; i < count; i++) {
            const int32_t element = cell_elements[cell_offsets[c] + i];
            const int32_t texel = element_texels[element];
            const float tx = (float)(texel % NGLI_SLUG_BAND_TEX_WIDTH);
            const float ty = (float)(texel / NGLI_SLUG_BAND_TEX_WIDTH);
            if ((ret = push_texel(&s->band_texels, tx, ty, 0.f, 0.f)) < 0)
                goto end;
        }
    }

end:
    ngli_free(element_texels);
    ngli_free(cell_offsets);
    ngli_free(cell_fill);
    ngli_free(cell_elements);
    ngli_free(cell_ranges);
    return ret;
}

static int finalize_internal(struct slug *s)
{
    int ret = 0;
    for (size_t g = 0; g < s->glyphs.count && ret >= 0; g++) {
        struct glyph_entry *glyph = &s->glyphs.data[g];
        if (glyph->stroke_half_width > 0.f)
            ret = finalize_stroke_glyph(s, glyph);
        else
            ret = finalize_fill_glyph(s, glyph);
    }
    ngli_darray_reset(&s->band_lists.desc);
    ngli_darray_reset(&s->band_lists.asc);
    if (ret < 0)
        return ret;

    ret = upload_texture(s, &s->curve_texels, &s->curve_texture);
    if (ret < 0)
        return ret;

    return upload_texture(s, &s->band_texels, &s->band_texture);
}

int ngli_slug_finalize(struct slug *s)
{
    /* Clear texel data (textures are preserved and grown as needed) */
    ngli_darray_clear(&s->curve_texels);
    ngli_darray_clear(&s->band_texels);

    return finalize_internal(s);
}

size_t ngli_slug_get_glyph_count(const struct slug *s)
{
    return s->glyphs.count;
}

void ngli_slug_get_glyph_data(const struct slug *s, int32_t index, struct slug_glyph_data *out)
{
    *out = s->glyphs.data[index].data;
}

struct ngpu_texture *ngli_slug_get_curve_texture(const struct slug *s)
{
    return s->curve_texture;
}

struct ngpu_texture *ngli_slug_get_band_texture(const struct slug *s)
{
    return s->band_texture;
}

void ngli_slug_freep(struct slug **sp)
{
    struct slug *s = *sp;
    if (!s)
        return;

    for (size_t i = 0; i < s->glyphs.count; i++)
        reset_glyph(&s->glyphs.data[i]);
    ngli_darray_reset(&s->glyphs);
    ngli_darray_reset(&s->curve_texels);
    ngli_darray_reset(&s->band_texels);
    ngpu_texture_freep(&s->curve_texture);
    ngpu_texture_freep(&s->band_texture);
    ngli_freep(sp);
}
