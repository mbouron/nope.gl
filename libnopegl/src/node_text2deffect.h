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

#ifndef NODE_TEXT2DEFFECT_H
#define NODE_TEXT2DEFFECT_H

#include <stdint.h>

#include "text2d_layout.h"
#include "libnopeutil/darray.h"

struct ngl_node;

#define NGLI_TEXT2D_NO_PART UINT32_MAX

/* Coordinate of the unbounded clip window sides */
#define NGLI_TEXT2D_UNBOUNDED 1e30f

/* A character, a word, a line or the whole text, as an effect animates it */
struct text2d_part {
    float box[4];    /* x0, y0, x1, y1 at rest, in the local space of the text */
    float origin[2]; /* pivot of the transforms before the anchor offset */
    double start;    /* time its animation starts */
};

/* Transform, opacity, clip window, paints and blur of a part, or of a glyph under several effects */
struct text2d_part_state {
    float matrix[4]; /* column-major: position = matrix * position at rest + offset */
    float offset[2];
    float opacity;
    float clip[4];   /* x0, y0, x1, y1 */
    float feather[4]; /* widths of the soft edges inside the clip window: left, top, right, bottom */
    float fill_color[4];   /* over the fill paint color, premultiplied by the fraction it replaces (alpha) */
    float stroke_color[4]; /* over the stroke paint color, likewise */
    float fill_opacity;
    float stroke_opacity;
    float blur;      /* standard deviation of the Gaussian blur at rest, in pixels */
};

NGLI_DECLARE_DARRAY_WITH_NAME(text2d_part_darray, struct text2d_part);
NGLI_DECLARE_DARRAY_WITH_NAME(text2d_glyph_part_darray, uint32_t);

struct text2d_parts {
    struct text2d_part_darray parts; /* in logical order */
    struct text2d_glyph_part_darray glyph_parts; /* part of each layout glyph, NGLI_TEXT2D_NO_PART for none */
};

/* What an effect animates */
enum text2d_layer {
    NGLI_TEXT2D_LAYER_GLYPHS,
    NGLI_TEXT2D_LAYER_BACKGROUND,
};

/* A background box of a text, with the layout glyph it starts at */
struct text2d_box {
    float rect[4]; /* x0, y0, x1, y1 */
    uint32_t glyph;
};

void ngli_text2d_parts_reset(struct text2d_parts *s);

/* Characters, white space excluded, and words of a layout, as the effects count them */
int ngli_text2d_count_parts(const struct text2d_layout *layout, size_t *nb_chars, size_t *nb_words);

/*
 * The parts as boxes: each part box becomes the extent of the boxes starting
 * at its glyphs, its origin their center
 */
void ngli_text2d_parts_set_boxes(struct text2d_parts *s, const struct text2d_box *boxes, size_t nb_boxes);

void ngli_text2d_part_state_init(struct text2d_part_state *s);
void ngli_text2d_part_state_apply(struct text2d_part_state *s, const struct text2d_part_state *effect);

int ngli_text2deffect_is_active(const struct ngl_node *node, double t);
enum text2d_layer ngli_text2deffect_get_layer(const struct ngl_node *node);
int ngli_text2deffect_has_blur(const struct ngl_node *node);
int ngli_text2deffect_get_parts(const struct ngl_node *node, const struct text2d_layout *layout,
                                const float *box, struct text2d_parts *dst);
int ngli_text2deffect_get_state(struct ngl_node *node, const struct text2d_part *part, double t,
                                struct text2d_part_state *dst);

#endif
