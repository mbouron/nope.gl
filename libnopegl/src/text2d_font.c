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

#include <hb-ot.h>
#include <hb-raster.h>

#include "log.h"
#include "nopegl/nopegl.h"
#include "text2d_font.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

/* Pixels per em of the color glyphs painted from their layers, like the bitmaps of the emoji fonts */
#define PAINT_PPEM 128

static int face_has_outlines(hb_face_t *face)
{
    const hb_tag_t tags[] = {
        HB_TAG('g', 'l', 'y', 'f'),
        HB_TAG('C', 'F', 'F', ' '),
        HB_TAG('C', 'F', 'F', '2'),
    };
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(tags); i++) {
        hb_blob_t *table = hb_face_reference_table(face, tags[i]);
        const unsigned length = hb_blob_get_length(table);
        hb_blob_destroy(table);
        if (length)
            return 1;
    }
    return 0;
}

static uint32_t read_u16(const uint8_t *p) { return (uint32_t)p[0] << 8 | p[1]; }
static uint32_t read_u32(const uint8_t *p) { return read_u16(p) << 16 | read_u16(p + 2); }

/*
 * Pixels per em of the largest bitmap strike of a font, its sbix or its CBLC
 * table, 0 without: the strike HarfBuzz decodes when the font has no ppem.
 */
static uint32_t get_largest_strike_ppem(hb_face_t *face)
{
    uint32_t largest = 0;
    unsigned int size;

    hb_blob_t *sbix = hb_face_reference_table(face, HB_TAG('s', 'b', 'i', 'x'));
    const uint8_t *data = (const uint8_t *)hb_blob_get_data(sbix, &size);
    /* version, flags, number of strikes, offsets to the strikes (ppem, ppi) */
    const uint32_t nb_strikes = size >= 8 ? read_u32(data + 4) : 0;
    for (uint32_t i = 0; i < nb_strikes && 8 + 4 * (size_t)(i + 1) <= size; i++) {
        const uint32_t offset = read_u32(data + 8 + 4 * (size_t)i);
        if ((size_t)offset + 2 <= size)
            largest = NGLI_MAX(largest, read_u16(data + offset));
    }
    hb_blob_destroy(sbix);
    if (largest)
        return largest;

    hb_blob_t *cblc = hb_face_reference_table(face, HB_TAG('C', 'B', 'L', 'C'));
    data = (const uint8_t *)hb_blob_get_data(cblc, &size);
    /* version, number of sizes, sizes of 48 bytes with ppemX at 44 and ppemY at 45 */
    const uint32_t nb_sizes = size >= 8 ? read_u32(data + 4) : 0;
    for (uint32_t i = 0; i < nb_sizes && 8 + 48 * (size_t)(i + 1) <= size; i++)
        largest = NGLI_MAX(largest, (uint32_t)data[8 + 48 * (size_t)i + 45]);
    hb_blob_destroy(cblc);
    return largest;
}

/*
 * The glyph whose image a glyph of the sbix strike mirrors horizontally, with
 * the 'flip' graphic type of Apple Color Emoji: HarfBuzz does not resolve it
 */
static int get_flip_source(const struct text2d_font *s, uint32_t glyph, uint32_t *source)
{
    hb_face_t *face = hb_font_get_face(s->hb_font);
    hb_blob_t *sbix = hb_face_reference_table(face, HB_TAG('s', 'b', 'i', 'x'));
    unsigned int size;
    const uint8_t *data = (const uint8_t *)hb_blob_get_data(sbix, &size);
    int ret = 0;

    /* The first strike of the ppem, like HarfBuzz: its ppem, ppi, then the offsets of the glyph records */
    const uint32_t nb_strikes = size >= 8 ? read_u32(data + 4) : 0;
    for (uint32_t i = 0; i < nb_strikes && 8 + 4 * (size_t)(i + 1) <= size; i++) {
        const size_t strike = read_u32(data + 8 + 4 * (size_t)i);
        if (strike + 4 > size || read_u16(data + strike) != s->bitmap_ppem)
            continue;
        const size_t offsets = strike + 4 + 4 * (size_t)glyph;
        if (glyph < hb_face_get_glyph_count(face) && offsets + 8 <= size) {
            /* The record: origin offsets, graphic type, the source glyph */
            const size_t start = strike + read_u32(data + offsets);
            const size_t end = strike + read_u32(data + offsets + 4);
            if (start + 10 <= end && end <= size && read_u32(data + start + 4) == HB_TAG('f', 'l', 'i', 'p')) {
                *source = read_u16(data + start + 8);
                ret = 1;
            }
        }
        break;
    }
    hb_blob_destroy(sbix);
    return ret;
}

static void mirror_pixels(struct text2d_bitmap *s)
{
    for (uint32_t y = 0; y < s->height; y++) {
        uint8_t *row = s->pixels + (size_t)y * s->width * 4;
        for (uint32_t x = 0; x < s->width / 2; x++) {
            uint8_t *left = row + 4 * (size_t)x;
            uint8_t *right = row + 4 * (size_t)(s->width - 1 - x);
            for (size_t c = 0; c < 4; c++)
                NGLI_SWAP(left[c], right[c]);
        }
    }
}

static int16_t read_s16(const uint8_t *p) { return (int16_t)read_u16(p); }

/*
 * Ascender and descender of a face in font units, as FreeType reads them for
 * Android: from its hhea table, else the typographic ones of its OS/2 table,
 * else the Windows ones, whatever the USE_TYPO_METRICS flag HarfBuzz follows
 */
static int get_vertical_metrics(hb_face_t *face, int *ascender, int *descender)
{
    unsigned int size;
    hb_blob_t *blob = hb_face_reference_table(face, HB_TAG('h', 'h', 'e', 'a'));
    const uint8_t *data = (const uint8_t *)hb_blob_get_data(blob, &size);
    *ascender = size >= 8 ? read_s16(data + 4) : 0;
    *descender = size >= 8 ? read_s16(data + 6) : 0;
    hb_blob_destroy(blob);
    if (*ascender || *descender)
        return 1;

    blob = hb_face_reference_table(face, HB_TAG('O', 'S', '/', '2'));
    data = (const uint8_t *)hb_blob_get_data(blob, &size);
    if (size >= 78) {
        *ascender = read_s16(data + 68);
        *descender = read_s16(data + 70);
        if (!*ascender && !*descender) {
            *ascender = (int)read_u16(data + 74);
            *descender = -(int)read_u16(data + 76);
        }
    }
    hb_blob_destroy(blob);
    return *ascender || *descender;
}

/* Cap height in font units: from the OS/2 table, the top of the H otherwise, the ascender at last */
static float get_cap_height(hb_font_t *font, float ascender)
{
    hb_position_t cap_height;
    if (hb_ot_metrics_get_position(font, HB_OT_METRICS_TAG_CAP_HEIGHT, &cap_height) && cap_height > 0)
        return (float)cap_height;
    hb_codepoint_t glyph;
    hb_glyph_extents_t extents;
    if (hb_font_get_nominal_glyph(font, 'H', &glyph) && hb_font_get_glyph_extents(font, glyph, &extents) &&
        extents.y_bearing > 0)
        return (float)extents.y_bearing;
    return ascender;
}

struct outline_ctx {
    struct path2d *path;
    float scale; /* font units to em */
    int ret;
};

static void move_to(hb_draw_funcs_t *funcs, void *user, hb_draw_state_t *state, float x, float y, void *user_data)
{
    struct outline_ctx *s = user;
    if (s->ret >= 0)
        s->ret = ngli_path2d_move_to(s->path, x * s->scale, -y * s->scale);
}

static void line_to(hb_draw_funcs_t *funcs, void *user, hb_draw_state_t *state, float x, float y, void *user_data)
{
    struct outline_ctx *s = user;
    if (s->ret >= 0)
        s->ret = ngli_path2d_line_to(s->path, x * s->scale, -y * s->scale);
}

static void quadratic_to(hb_draw_funcs_t *funcs, void *user, hb_draw_state_t *state,
                         float cx, float cy, float x, float y, void *user_data)
{
    struct outline_ctx *s = user;
    if (s->ret >= 0)
        s->ret = ngli_path2d_quad_to(s->path, cx * s->scale, -cy * s->scale, x * s->scale, -y * s->scale);
}

static void cubic_to(hb_draw_funcs_t *funcs, void *user, hb_draw_state_t *state,
                     float cx1, float cy1, float cx2, float cy2, float x, float y, void *user_data)
{
    struct outline_ctx *s = user;
    if (s->ret >= 0)
        s->ret = ngli_path2d_cubic_to(s->path, cx1 * s->scale, -cy1 * s->scale, cx2 * s->scale, -cy2 * s->scale,
                                      x * s->scale, -y * s->scale);
}

static void close_path(hb_draw_funcs_t *funcs, void *user, hb_draw_state_t *state, void *user_data)
{
    struct outline_ctx *s = user;
    if (s->ret >= 0)
        s->ret = ngli_path2d_close(s->path);
}

/* Paint functions only telling whether a glyph paints with the foreground color */
static void probe_color_line(hb_color_line_t *color_line, int *foreground)
{
    hb_color_stop_t stops[16];
    unsigned int start = 0;
    unsigned int count;
    do {
        count = NGLI_ARRAY_SIZE(stops);
        const unsigned int nb_stops = hb_color_line_get_color_stops(color_line, start, &count, stops);
        for (unsigned int i = 0; i < count; i++)
            *foreground |= stops[i].is_foreground;
        start += count;
        if (start >= nb_stops)
            break;
    } while (count);
}

static void probe_color(hb_paint_funcs_t *funcs, void *paint_data, hb_bool_t is_foreground, hb_color_t color,
                        void *user_data)
{
    int *foreground = paint_data;
    *foreground |= is_foreground;
}

static void probe_linear_gradient(hb_paint_funcs_t *funcs, void *paint_data, hb_color_line_t *color_line,
                                  float x0, float y0, float x1, float y1, float x2, float y2, void *user_data)
{
    probe_color_line(color_line, paint_data);
}

static void probe_radial_gradient(hb_paint_funcs_t *funcs, void *paint_data, hb_color_line_t *color_line,
                                  float x0, float y0, float r0, float x1, float y1, float r1, void *user_data)
{
    probe_color_line(color_line, paint_data);
}

static void probe_sweep_gradient(hb_paint_funcs_t *funcs, void *paint_data, hb_color_line_t *color_line,
                                 float x0, float y0, float start_angle, float end_angle, void *user_data)
{
    probe_color_line(color_line, paint_data);
}

int ngli_text2d_font_init(struct text2d_font *s, const char *path, int32_t index)
{
    memset(s, 0, sizeof(*s));

    hb_face_t *face = hb_face_create_from_file_or_fail(path, (unsigned)index);
    if (!face) {
        LOG(ERROR, "could not load face %d of the font %s", index, path);
        return NGL_ERROR_EXTERNAL;
    }
    s->color = hb_ot_color_has_png(face) || hb_ot_color_has_layers(face) || hb_ot_color_has_paint(face);
    if (hb_ot_color_has_png(face))
        s->bitmap_ppem = get_largest_strike_ppem(face);
    /* The bitmaps of a font prevail over its layers */
    s->paint = !s->bitmap_ppem && (hb_ot_color_has_paint(face) || hb_ot_color_has_layers(face));
    if (!hb_face_get_glyph_count(face) || (!face_has_outlines(face) && !s->bitmap_ppem)) {
        LOG(ERROR, "the font %s is not scalable", path);
        hb_face_destroy(face);
        return NGL_ERROR_UNSUPPORTED;
    }

    /* OpenType functions at the default scale, the units per em: unhinted, in font units */
    s->hb_font = hb_font_create(face);
    hb_face_destroy(face);
    if (s->hb_font == hb_font_get_empty()) {
        s->hb_font = NULL;
        return NGL_ERROR_MEMORY;
    }

    s->units_per_em = (float)hb_face_get_upem(hb_font_get_face(s->hb_font));
    int ascender, descender;
    if (!get_vertical_metrics(hb_font_get_face(s->hb_font), &ascender, &descender)) {
        hb_font_extents_t extents;
        hb_font_get_extents_for_direction(s->hb_font, HB_DIRECTION_LTR, &extents);
        ascender = extents.ascender;
        descender = extents.descender;
    }
    s->ascender = (float)ascender / s->units_per_em;
    s->descender = -(float)descender / s->units_per_em;
    s->cap_height = get_cap_height(s->hb_font, (float)ascender) / s->units_per_em;

    s->draw_funcs = hb_draw_funcs_create();
    if (s->draw_funcs == hb_draw_funcs_get_empty()) {
        s->draw_funcs = NULL;
        return NGL_ERROR_MEMORY;
    }
    hb_draw_funcs_set_move_to_func(s->draw_funcs, move_to, NULL, NULL);
    hb_draw_funcs_set_line_to_func(s->draw_funcs, line_to, NULL, NULL);
    hb_draw_funcs_set_quadratic_to_func(s->draw_funcs, quadratic_to, NULL, NULL);
    hb_draw_funcs_set_cubic_to_func(s->draw_funcs, cubic_to, NULL, NULL);
    hb_draw_funcs_set_close_path_func(s->draw_funcs, close_path, NULL, NULL);
    hb_draw_funcs_make_immutable(s->draw_funcs);

    if (!s->paint)
        return 0;
    s->foreground_funcs = hb_paint_funcs_create();
    if (s->foreground_funcs == hb_paint_funcs_get_empty()) {
        s->foreground_funcs = NULL;
        return NGL_ERROR_MEMORY;
    }
    hb_paint_funcs_set_color_func(s->foreground_funcs, probe_color, NULL, NULL);
    hb_paint_funcs_set_linear_gradient_func(s->foreground_funcs, probe_linear_gradient, NULL, NULL);
    hb_paint_funcs_set_radial_gradient_func(s->foreground_funcs, probe_radial_gradient, NULL, NULL);
    hb_paint_funcs_set_sweep_gradient_func(s->foreground_funcs, probe_sweep_gradient, NULL, NULL);
    hb_paint_funcs_make_immutable(s->foreground_funcs);
    return 0;
}

void ngli_text2d_font_reset(struct text2d_font *s)
{
    hb_paint_funcs_destroy(s->foreground_funcs);
    hb_draw_funcs_destroy(s->draw_funcs);
    hb_font_destroy(s->hb_font);
    memset(s, 0, sizeof(*s));
}

int ngli_text2d_font_has_codepoint(const struct text2d_font *s, uint32_t codepoint)
{
    hb_codepoint_t glyph;
    return hb_font_get_nominal_glyph(s->hb_font, codepoint, &glyph);
}

int ngli_text2d_font_get_glyph_path(const struct text2d_font *s, uint32_t glyph, struct path2d *dst)
{
    struct outline_ctx ctx = {.path = dst, .scale = 1.f / s->units_per_em};
    hb_font_draw_glyph(s->hb_font, glyph, s->draw_funcs, &ctx);
    if (ctx.ret < 0)
        return ctx.ret;
    return dst->contour_open ? ngli_path2d_close(dst) : 0;
}

/*
 * The pixels of the layers of a bitmap, images of the same extents: premultiplied
 * BGRA rows from the bottom up to RGBA rows from the top down
 */
static int copy_images(hb_raster_image_t *const *images, uint32_t nb_images, const hb_raster_extents_t *rect,
                       struct text2d_bitmap *dst)
{
    const size_t size = (size_t)rect->width * rect->height * 4;
    dst->pixels = ngli_calloc(nb_images, size);
    if (!dst->pixels)
        return NGL_ERROR_MEMORY;
    for (uint32_t i = 0; i < nb_images; i++) {
        const uint8_t *buffer = hb_raster_image_get_buffer(images[i]);
        uint8_t *pixels = dst->pixels + size * i;
        for (uint32_t y = 0; y < rect->height; y++) {
            const uint8_t *src = buffer + (size_t)(rect->height - 1 - y) * rect->stride;
            uint8_t *row = pixels + (size_t)y * rect->width * 4;
            for (uint32_t x = 0; x < rect->width; x++) {
                row[4 * x + 0] = src[4 * x + 2];
                row[4 * x + 1] = src[4 * x + 1];
                row[4 * x + 2] = src[4 * x + 0];
                row[4 * x + 3] = src[4 * x + 3];
            }
        }
    }
    dst->width = rect->width;
    dst->height = rect->height;
    dst->nb_layers = nb_images;
    return 0;
}

/*
 * A glyph of the bitmap strike, decoded from its PNG and placed with the strike
 * metrics, in pixels. A 'flip' glyph is the image of its source mirrored in
 * place, like FreeType does.
 */
static int get_strike_bitmap(const struct text2d_font *s, uint32_t glyph, struct text2d_bitmap *dst)
{
    uint32_t source = glyph;
    const int flip = get_flip_source(s, glyph, &source);
    hb_blob_t *png = hb_ot_color_glyph_reference_png(s->hb_font, source);
    if (!hb_blob_get_length(png)) {
        hb_blob_destroy(png);
        return 0;
    }

    int ret = 0;
    hb_raster_image_t *image = hb_raster_image_create_or_fail();
    if (!image) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    if (!hb_raster_image_deserialize_from_png_or_fail(image, png) ||
        hb_raster_image_get_format(image) != HB_RASTER_FORMAT_BGRA32) {
        LOG(ERROR, "could not decode the bitmap of glyph %u", glyph);
        ret = NGL_ERROR_EXTERNAL;
        goto end;
    }
    hb_raster_extents_t rect;
    hb_raster_image_get_extents(image, &rect);
    hb_glyph_extents_t extents;
    if (!rect.width || !rect.height || !hb_font_get_glyph_extents(s->hb_font, source, &extents))
        goto end;

    ret = copy_images(&image, 1, &rect, dst);
    if (ret < 0)
        goto end;

    /* The glyph extents are the strike bearings in font units: back to whole pixels */
    const float px_per_unit = (float)s->bitmap_ppem / s->units_per_em;
    const float left = roundf((float)extents.x_bearing * px_per_unit);
    const float top = roundf((float)extents.y_bearing * px_per_unit);
    const float scale = 1.f / (float)s->bitmap_ppem;
    dst->rect[0] = left * scale;
    dst->rect[1] = -top * scale;
    dst->rect[2] = dst->rect[0] + (float)rect.width * scale;
    dst->rect[3] = dst->rect[1] + (float)rect.height * scale;
    if (flip)
        mirror_pixels(dst);

end:
    hb_raster_image_destroy(image);
    hb_blob_destroy(png);
    return ret;
}

/* The foregrounds of the layers of the glyphs painted with the foreground color */
static const hb_color_t layer_foregrounds[] = {
    HB_COLOR(0, 0, 0, 0),
    HB_COLOR(0, 0, 0, 255),
    HB_COLOR(255, 255, 255, 255),
};

/*
 * A glyph painted by HarfBuzz from its layers of outlines (COLR), without paint
 * without bitmap. A glyph painted with the foreground color is painted with
 * each foreground of the layers.
 */
static int paint_bitmap(const struct text2d_font *s, uint32_t glyph, struct text2d_bitmap *dst)
{
    hb_raster_paint_t *paint = hb_raster_paint_create_or_fail();
    if (!paint)
        return NGL_ERROR_MEMORY;
    /* Glyph space in pixels */
    hb_font_t *font = hb_font_create_sub_font(s->hb_font);
    hb_font_set_scale(font, PAINT_PPEM, PAINT_PPEM);

    /* Whether the glyph paints with the foreground color: a glyph without paint fails below */
    int foreground = 0;
    hb_font_paint_glyph_or_fail(font, glyph, s->foreground_funcs, &foreground, 0, HB_COLOR(0, 0, 0, 255));
    const uint32_t nb_layers = foreground ? NGLI_ARRAY_SIZE(layer_foregrounds) : 1;

    int ret = 0;
    hb_raster_image_t *images[NGLI_ARRAY_SIZE(layer_foregrounds)] = {NULL};
    hb_glyph_extents_t extents;
    hb_bool_t painted = hb_font_get_glyph_extents(font, glyph, &extents);
    if (!painted)
        goto end;
    for (uint32_t i = 0; i < nb_layers; i++) {
        if (foreground)
            hb_raster_paint_set_foreground(paint, layer_foregrounds[i]);
        painted = hb_raster_paint_set_glyph_extents(paint, &extents);
        if (!painted)
            goto end;
        painted = hb_raster_paint_glyph_or_fail(paint, font, glyph);
        if (!painted)
            goto end;
        images[i] = hb_raster_paint_render(paint);
        if (!images[i]) {
            ret = NGL_ERROR_MEMORY;
            goto end;
        }
    }

    hb_raster_extents_t rect;
    hb_raster_image_get_extents(images[0], &rect);
    if (!rect.width || !rect.height)
        goto end;
    for (uint32_t i = 1; i < nb_layers; i++) {
        hb_raster_extents_t layer_rect;
        hb_raster_image_get_extents(images[i], &layer_rect);
        const int same_rect = !memcmp(&layer_rect, &rect, sizeof(rect));
        if (!same_rect) {
            LOG(ERROR, "the layers of glyph %u differ in size", glyph);
            ret = NGL_ERROR_BUG;
            goto end;
        }
    }
    ret = copy_images(images, nb_layers, &rect, dst);
    if (ret < 0)
        goto end;
    /* The origin of the image is its bottom left corner, y up */
    const float scale = 1.f / PAINT_PPEM;
    dst->rect[0] = (float)rect.x_origin * scale;
    dst->rect[1] = -(float)(rect.y_origin + (int)rect.height) * scale;
    dst->rect[2] = (float)(rect.x_origin + (int)rect.width) * scale;
    dst->rect[3] = -(float)rect.y_origin * scale;

end:
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(images); i++)
        hb_raster_image_destroy(images[i]);
    hb_font_destroy(font);
    hb_raster_paint_destroy(paint);
    return ret;
}

int ngli_text2d_font_get_glyph_bitmap(const struct text2d_font *s, uint32_t glyph, struct text2d_bitmap *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (s->bitmap_ppem)
        return get_strike_bitmap(s, glyph, dst);
    if (s->paint)
        return paint_bitmap(s, glyph, dst);
    return 0;
}

void ngli_text2d_bitmap_reset(struct text2d_bitmap *s)
{
    ngli_freep(&s->pixels);
    memset(s, 0, sizeof(*s));
}
