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

#ifndef TEXT2D_FONT_H
#define TEXT2D_FONT_H

#include <stdint.h>

#include <hb.h>

#include "path2d.h"

/*
 * A scalable font face, for resolution independent layout and rendering:
 * HarfBuzz shapes in font units and the outlines are unhinted, so that
 * positions and outlines scale linearly with the font size.
 *
 * Color bitmap fonts (CBDT, sbix: emojis) have no outlines but bitmaps at a
 * few sizes: the largest one is used, scaled to the font size. The glyphs of
 * the color fonts made of layers of outlines (COLR) are painted into bitmaps.
 */
struct text2d_font {
    hb_font_t *hb_font; /* scale: the units per em */
    hb_draw_funcs_t *draw_funcs;
    hb_paint_funcs_t *foreground_funcs; /* whether a glyph paints with the foreground color */
    float units_per_em;
    /* Line metrics in em: the ascender above the baseline, the descender below */
    float ascender;
    float descender;
    float cap_height; /* height of the capital letters above the baseline, in em */
    int color;        /* color glyphs (emojis) */
    uint32_t bitmap_ppem; /* pixels per em of the color bitmaps, 0 without */
    int paint;        /* color glyphs painted from layers of outlines (COLR) */
};

/*
 * A color glyph: its premultiplied RGBA pixels, placed in em, y down. A glyph
 * painted with the foreground color (COLR) has 3 layers one after the other,
 * painted with a transparent, an opaque black and an opaque white foreground:
 * with a premultiplied foreground f of alpha a, the glyph is, per channel,
 * layer0 * (1 - a) + layer1 * (a - f) + layer2 * f.
 */
struct text2d_bitmap {
    uint8_t *pixels;
    uint32_t width;
    uint32_t height;
    uint32_t nb_layers;
    float rect[4]; /* x0, y0, x1, y1 */
};

int ngli_text2d_font_init(struct text2d_font *s, const char *path, int32_t index);
void ngli_text2d_font_reset(struct text2d_font *s);

int ngli_text2d_font_has_codepoint(const struct text2d_font *s, uint32_t codepoint);

/* Append the outline of a glyph, in em units, y down */
int ngli_text2d_font_get_glyph_path(const struct text2d_font *s, uint32_t glyph, struct path2d *dst);

/* The color bitmap of a glyph, its width 0 without one; to reset */
int ngli_text2d_font_get_glyph_bitmap(const struct text2d_font *s, uint32_t glyph, struct text2d_bitmap *dst);
void ngli_text2d_bitmap_reset(struct text2d_bitmap *s);

#endif
