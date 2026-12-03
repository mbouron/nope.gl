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

#ifndef TEXT2D_LAYOUT_H
#define TEXT2D_LAYOUT_H

#include <stddef.h>
#include <stdint.h>

#include "text2d_font.h"
#include "libnopeutil/darray.h"

/*
 * Paragraph layout: shaping (HarfBuzz), bidirectional text (FriBiDi), line
 * breaking (UAX #14), alignment. Positions are in pixels, y down, relative
 * to the top-left corner of the layout box.
 */

enum text2d_align {
    NGLI_TEXT2D_ALIGN_START, /* left in left-to-right paragraphs, right otherwise */
    NGLI_TEXT2D_ALIGN_END,
    NGLI_TEXT2D_ALIGN_LEFT,
    NGLI_TEXT2D_ALIGN_CENTER,
    NGLI_TEXT2D_ALIGN_RIGHT,
    NGLI_TEXT2D_ALIGN_JUSTIFY, /* the last line of a paragraph aligns to the start */
};

enum text2d_valign {
    NGLI_TEXT2D_VALIGN_TOP,
    NGLI_TEXT2D_VALIGN_CENTER,
    NGLI_TEXT2D_VALIGN_BOTTOM,
};

enum text2d_direction {
    NGLI_TEXT2D_DIRECTION_AUTO, /* from the first strong character of each paragraph */
    NGLI_TEXT2D_DIRECTION_LTR,
    NGLI_TEXT2D_DIRECTION_RTL,
};

enum text2d_wrap {
    NGLI_TEXT2D_WRAP_NONE,     /* lines only end at mandatory breaks */
    NGLI_TEXT2D_WRAP_WORD,     /* at line break opportunities, words longer than the box overflow */
    NGLI_TEXT2D_WRAP_ANYWHERE, /* at line break opportunities, then between graphemes */
};

/* Side of the graphemes their letter spacing goes, in their advance either way */
enum text2d_letter_spacing_mode {
    NGLI_TEXT2D_LETTER_SPACING_SPLIT, /* half before and half after, as Android */
    NGLI_TEXT2D_LETTER_SPACING_AFTER, /* after in reading order, as Core Text and CSS */
};

struct text2d_style {
    const struct text2d_font *const *fonts; /* fallback order */
    size_t nb_fonts;
    float size;           /* em size in pixels */
    float letter_spacing; /* pixels added to each grapheme */
    float word_spacing;   /* pixels added to each space */
    uint32_t user;        /* opaque, carried to the glyphs */
};

/* Style of a byte range of the text */
struct text2d_span {
    size_t start;
    size_t end;
    struct text2d_style style;
};

struct text2d_layout_params {
    const char *text; /* UTF-8 */
    struct text2d_style style; /* outside the spans */
    const struct text2d_span *spans; /* sorted, not overlapping */
    size_t nb_spans;
    float box_width;  /* wrapping width, 0 for none */
    float box_height; /* height the lines are vertically aligned in, 0 for the content height */
    enum text2d_align align;
    enum text2d_valign valign;
    enum text2d_direction direction;
    enum text2d_wrap wrap;
    enum text2d_letter_spacing_mode letter_spacing_mode;
    float line_height; /* factor of the ascender and descender: the extra height goes below each line but the last */
    size_t max_lines;  /* 0 for no limit */
    int ellipsis;      /* text cut by max_lines ends with an ellipsis */
};

struct text2d_glyph {
    const struct text2d_font *font;
    uint32_t id;       /* glyph index in the font */
    float x, y;        /* origin, on the baseline */
    float dx;          /* offset of its drawing from its origin: the letter spacing before it */
    float size;        /* em size in pixels */
    float advance;     /* pixels, letter and word spacing included */
    uint32_t cluster;  /* byte offset of its cluster in the text */
    uint32_t codepoint; /* first code point of its cluster */
    int space;         /* white space */
    uint32_t user;     /* style user value */
    uint32_t grapheme; /* part indexes */
    uint32_t word;
    uint32_t line;
};

struct text2d_line {
    float top, baseline, bottom; /* line box */
    float left, right;           /* content extent: its white space, but at a wrap */
    size_t glyph_start;
    size_t nb_glyphs;
    size_t text_start; /* bytes */
    size_t text_end;
    int rtl;           /* direction of its paragraph */
    int paragraph_end; /* the line ends its paragraph */
};

NGLI_DECLARE_DARRAY_WITH_NAME(text2d_glyph_darray, struct text2d_glyph);
NGLI_DECLARE_DARRAY_WITH_NAME(text2d_line_darray, struct text2d_line);

struct text2d_layout {
    struct text2d_glyph_darray glyphs; /* in visual order on each line */
    struct text2d_line_darray lines;
    float width;  /* content width: the widest line */
    float height; /* content height: the line boxes */
    size_t nb_graphemes;
    size_t nb_words;  /* runs of non white space characters */
    int truncated;    /* lines were cut by max_lines */
};

int ngli_text2d_is_line_break(uint32_t cp);

void ngli_text2d_layout_init(struct text2d_layout *s);
int ngli_text2d_layout_build(struct text2d_layout *s, const struct text2d_layout_params *params);
void ngli_text2d_layout_reset(struct text2d_layout *s);

#endif
