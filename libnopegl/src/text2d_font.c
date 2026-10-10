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
    return 0;
}

void ngli_text2d_font_reset(struct text2d_font *s)
{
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

    dst->pixels = ngli_malloc((size_t)rect.width * rect.height * 4);
    if (!dst->pixels) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    /* Premultiplied BGRA rows from the bottom up to RGBA rows from the top down */
    const uint8_t *buffer = hb_raster_image_get_buffer(image);
    for (uint32_t y = 0; y < rect.height; y++) {
        const uint8_t *src = buffer + (size_t)(rect.height - 1 - y) * rect.stride;
        uint8_t *row = dst->pixels + (size_t)y * rect.width * 4;
        for (uint32_t x = 0; x < rect.width; x++) {
            row[4 * x + 0] = src[4 * x + 2];
            row[4 * x + 1] = src[4 * x + 1];
            row[4 * x + 2] = src[4 * x + 0];
            row[4 * x + 3] = src[4 * x + 3];
        }
    }
    dst->width = rect.width;
    dst->height = rect.height;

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

int ngli_text2d_font_get_glyph_bitmap(const struct text2d_font *s, uint32_t glyph, struct text2d_bitmap *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (s->bitmap_ppem)
        return get_strike_bitmap(s, glyph, dst);
    return 0;
}

void ngli_text2d_bitmap_reset(struct text2d_bitmap *s)
{
    ngli_freep(&s->pixels);
    memset(s, 0, sizeof(*s));
}
