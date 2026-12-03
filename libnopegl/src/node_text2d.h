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

#ifndef NODE_TEXT2D_H
#define NODE_TEXT2D_H

#include <stddef.h>
#include <stdint.h>

#include "internal.h"
#include "text2d_layout.h"

struct text2d_layout_opts {
    char *text;
    struct ngli_node_darray font_faces;
    struct ngl_node *font_size_node;
    float font_size;
    struct ngl_node *box_node;
    float box[4];
    int32_t halign;
    int32_t valign;
    int32_t wrap;
    int32_t direction;
    struct ngl_node *line_height_node;
    float line_height;
    struct ngl_node *letter_spacing_node;
    float letter_spacing;
    int32_t letter_spacing_mode;
    struct ngl_node *word_spacing_node;
    float word_spacing;
    int32_t max_lines;
    int32_t ellipsis;
};

extern const struct param_choices ngli_text2d_halign_choices;
extern const struct param_choices ngli_text2d_valign_choices;
extern const struct param_choices ngli_text2d_wrap_choices;
extern const struct param_choices ngli_text2d_direction_choices;
extern const struct param_choices ngli_text2d_letter_spacing_mode_choices;

/* The layout parameters, in the struct text2d_layout_opts field of the opts struct opts_type */
#define NGLI_TEXT2D_LAYOUT_PARAMS(opts_type, field, text_desc)                                            \
    {                                                                                                     \
        .key       = "text",                                                                              \
        .type      = NGLI_PARAM_TYPE_STR,                                                                 \
        .offset    = offsetof(opts_type, field.text),                                                     \
        .def_value = {.str = ""},                                                                         \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_NON_NULL,                        \
        .desc      = NGLI_DOCSTRING(text_desc),                                                           \
    }, {                                                                                                  \
        .key        = "font_faces",                                                                       \
        .type       = NGLI_PARAM_TYPE_NODELIST,                                                           \
        .offset     = offsetof(opts_type, field.font_faces),                                              \
        .node_types = (const uint32_t[]){NGL_NODE_FONTFACE, NGLI_NODE_NONE},                              \
        .desc       = NGLI_DOCSTRING("fonts, in fallback order for the characters the first ones miss"),  \
    }, {                                                                                                  \
        .key       = "font_size",                                                                         \
        .type      = NGLI_PARAM_TYPE_F32,                                                                 \
        .offset    = offsetof(opts_type, field.font_size_node),                                           \
        .def_value = {.f32 = 48.f},                                                                       \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,                      \
        .desc      = NGLI_DOCSTRING("em size in pixels"),                                                 \
    }, {                                                                                                  \
        .key    = "box",                                                                                  \
        .type   = NGLI_PARAM_TYPE_VEC4,                                                                   \
        .offset = offsetof(opts_type, field.box_node),                                                    \
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,                         \
        .desc   = NGLI_DOCSTRING("layout box (x, y, width, height): the lines wrap at its width and align "  \
                                 "in its height; a width of 0 disables the wrapping, a height of 0 aligns "  \
                                 "to the top"),                                                           \
    }, {                                                                                                  \
        .key       = "halign",                                                                            \
        .type      = NGLI_PARAM_TYPE_SELECT,                                                              \
        .offset    = offsetof(opts_type, field.halign),                                                   \
        .def_value = {.i32 = NGLI_TEXT2D_ALIGN_START},                                                    \
        .choices   = &ngli_text2d_halign_choices,                                                         \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                   \
        .desc      = NGLI_DOCSTRING("horizontal alignment of the lines in the box"),                      \
    }, {                                                                                                  \
        .key       = "valign",                                                                            \
        .type      = NGLI_PARAM_TYPE_SELECT,                                                              \
        .offset    = offsetof(opts_type, field.valign),                                                   \
        .def_value = {.i32 = NGLI_TEXT2D_VALIGN_TOP},                                                     \
        .choices   = &ngli_text2d_valign_choices,                                                         \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                   \
        .desc      = NGLI_DOCSTRING("vertical alignment of the lines in the box"),                        \
    }, {                                                                                                  \
        .key       = "wrap",                                                                              \
        .type      = NGLI_PARAM_TYPE_SELECT,                                                              \
        .offset    = offsetof(opts_type, field.wrap),                                                     \
        .def_value = {.i32 = NGLI_TEXT2D_WRAP_WORD},                                                      \
        .choices   = &ngli_text2d_wrap_choices,                                                           \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                   \
        .desc      = NGLI_DOCSTRING("where the lines wrap in the box width"),                             \
    }, {                                                                                                  \
        .key       = "direction",                                                                         \
        .type      = NGLI_PARAM_TYPE_SELECT,                                                              \
        .offset    = offsetof(opts_type, field.direction),                                                \
        .def_value = {.i32 = NGLI_TEXT2D_DIRECTION_AUTO},                                                 \
        .choices   = &ngli_text2d_direction_choices,                                                      \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                   \
        .desc      = NGLI_DOCSTRING("base direction of the paragraphs"),                                  \
    }, {                                                                                                  \
        .key       = "line_height",                                                                       \
        .type      = NGLI_PARAM_TYPE_F32,                                                                 \
        .offset    = offsetof(opts_type, field.line_height_node),                                         \
        .def_value = {.f32 = 1.f},                                                                        \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,                      \
        .desc      = NGLI_DOCSTRING("factor of the height of the lines, the ascent and descent of their "    \
                                    "fonts: the extra height goes below each line but the last, as on "   \
                                    "Android"),                                                           \
    }, {                                                                                                  \
        .key    = "letter_spacing",                                                                       \
        .type   = NGLI_PARAM_TYPE_F32,                                                                    \
        .offset = offsetof(opts_type, field.letter_spacing_node),                                         \
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,                         \
        .desc   = NGLI_DOCSTRING("pixels added to each letter, on the sides letter_spacing_mode gives, "     \
                                 "counting in the line extents and wrapping"),                            \
    }, {                                                                                                  \
        .key       = "letter_spacing_mode",                                                               \
        .type      = NGLI_PARAM_TYPE_SELECT,                                                              \
        .offset    = offsetof(opts_type, field.letter_spacing_mode),                                      \
        .def_value = {.i32 = NGLI_TEXT2D_LETTER_SPACING_SPLIT},                                           \
        .choices   = &ngli_text2d_letter_spacing_mode_choices,                                            \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                   \
        .desc      = NGLI_DOCSTRING("side of each letter its spacing goes"),                              \
    }, {                                                                                                  \
        .key    = "word_spacing",                                                                         \
        .type   = NGLI_PARAM_TYPE_F32,                                                                    \
        .offset = offsetof(opts_type, field.word_spacing_node),                                           \
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,                         \
        .desc   = NGLI_DOCSTRING("pixels added to each space between words"),                             \
    }, {                                                                                                  \
        .key    = "max_lines",                                                                            \
        .type   = NGLI_PARAM_TYPE_I32,                                                                    \
        .offset = offsetof(opts_type, field.max_lines),                                                   \
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                      \
        .desc   = NGLI_DOCSTRING("maximum number of lines, 0 for no limit"),                              \
    }, {                                                                                                  \
        .key    = "ellipsis",                                                                             \
        .type   = NGLI_PARAM_TYPE_BOOL,                                                                   \
        .offset = offsetof(opts_type, field.ellipsis),                                                    \
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                      \
        .desc   = NGLI_DOCSTRING("whether text cut by max_lines ends with an ellipsis"),                  \
    }

NGLI_DECLARE_DARRAY_WITH_NAME(text2d_font_darray, const struct text2d_font *);

/* What a layout is built from */
struct text2d_layout_key {
    float font_size;
    float box[4];
    float line_height;
    float letter_spacing;
    float word_spacing;
    int32_t halign;
    int32_t valign;
    int32_t wrap;
    int32_t direction;
    int32_t letter_spacing_mode;
    int32_t max_lines;
    int32_t ellipsis;
};

/* The layout of the layout parameters, with the fonts, key and text it is built from */
struct text2d_node_layout {
    struct text2d_font_darray fonts;
    struct text2d_font *loaded_fonts; /* without context */
    size_t nb_loaded_fonts;
    char *text;
    struct text2d_layout_key key;
    int built;
    struct text2d_layout layout;
};

/* The fonts of the font faces nodes, initialized */
int ngli_text2d_node_layout_init(struct text2d_node_layout *s, const struct text2d_layout_opts *o);

/* Lay out the parameters as updated if they changed: return 1 if so, 0 otherwise */
int ngli_text2d_node_layout_update(struct text2d_node_layout *s, const struct text2d_layout_opts *o);

/* The parameters values or animations at time t, the fonts loaded from the font faces parameters */
int ngli_text2d_node_layout_init_at(struct text2d_node_layout *s, const struct text2d_layout_opts *o, double t);

void ngli_text2d_node_layout_reset(struct text2d_node_layout *s);

#endif
