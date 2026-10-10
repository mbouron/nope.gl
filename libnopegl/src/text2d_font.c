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

#include <string.h>

#include <hb-ot.h>

#include "log.h"
#include "nopegl/nopegl.h"
#include "text2d_font.h"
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
    if (!hb_face_get_glyph_count(face) || !face_has_outlines(face)) {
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
