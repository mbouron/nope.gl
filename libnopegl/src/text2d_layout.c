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
#include <string.h>

#include <fribidi.h>

#include "log.h"
#include "nopegl/nopegl.h"
#include "text2d_layout.h"
#include "unicode.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

#define ELLIPSIS 0x2026

/* A code point of the text, with its resolved properties */
struct cp_info {
    uint32_t cp;
    uint32_t offset;   /* bytes */
    uint8_t brk;       /* enum ngli_line_break, after the code point */
    uint8_t level;     /* bidi embedding level */
    uint8_t space;     /* white space */
    uint8_t grapheme_end;
    uint32_t grapheme;
    uint32_t word;
    const struct text2d_style *style;
    const struct text2d_font *font;
    hb_script_t script;
    float advance;     /* pixels, from the paragraph shaping */
};

/* Code points sharing their font, style, embedding level and script */
struct run {
    size_t start, end;
    uint8_t level;
};

NGLI_DECLARE_DARRAY_WITH_NAME(run_darray, struct run);

struct layout_ctx {
    const struct text2d_layout_params *params;
    struct text2d_layout *layout;
    struct cp_info *cps;
    uint32_t *codepoints;
    uint32_t *shaping_codepoints; /* controls replaced, see analyze_text() */
    size_t nb_cps;
    hb_buffer_t *buffer;
    struct run_darray runs;
};

void ngli_text2d_layout_init(struct text2d_layout *s)
{
    memset(s, 0, sizeof(*s));
}

void ngli_text2d_layout_reset(struct text2d_layout *s)
{
    ngli_darray_reset(&s->glyphs);
    ngli_darray_reset(&s->lines);
    ngli_text2d_layout_init(s);
}

static int is_space(uint32_t cp)
{
    switch (cp) {
    case 0x0009: case 0x000A: case 0x000B: case 0x000C: case 0x000D: case 0x0020: case 0x0085: case 0x00A0:
    case 0x1680: case 0x2028: case 0x2029: case 0x202F: case 0x205F: case 0x3000:
        return 1;
    default:
        return cp >= 0x2000 && cp <= 0x200A;
    }
}

int ngli_text2d_is_line_break(uint32_t cp)
{
    return cp == 0x000A || cp == 0x000B || cp == 0x000C || cp == 0x000D || cp == 0x0085 ||
           cp == 0x2028 || cp == 0x2029;
}

/* Word spacing applies to the word separators: spaces and no-break spaces */
static int is_word_separator(uint32_t cp)
{
    return cp == 0x0020 || cp == 0x00A0 || cp == 0x1361 || cp == 0x10100 || cp == 0x10101 || cp == 0x1039F;
}

static const struct text2d_style *get_style(const struct text2d_layout_params *params, size_t offset)
{
    for (size_t i = 0; i < params->nb_spans; i++) {
        const struct text2d_span *span = &params->spans[i];
        if (offset >= span->start && offset < span->end)
            return &span->style;
    }
    return &params->style;
}

/*
 * The first font of the style covering the code point among the fonts of its
 * presentation (UTS #51): the color fonts for the emojis, the others for the
 * text. The first font covering it otherwise, the first one at last (.notdef).
 */
static const struct text2d_font *find_font(const struct text2d_style *style, uint32_t cp, int emoji)
{
    for (size_t i = 0; i < style->nb_fonts; i++)
        if (!style->fonts[i]->color == !emoji && ngli_text2d_font_has_codepoint(style->fonts[i], cp))
            return style->fonts[i];
    for (size_t i = 0; i < style->nb_fonts; i++)
        if (ngli_text2d_font_has_codepoint(style->fonts[i], cp))
            return style->fonts[i];
    return style->fonts[0];
}

static int analyze_text(struct layout_ctx *s)
{
    const struct text2d_layout_params *params = s->params;
    const size_t len = strlen(params->text);
    const size_t n = ngli_utf8_decode(params->text, len, NULL, NULL);
    s->nb_cps = n;
    if (!n)
        return 0;

    s->codepoints = ngli_calloc(n, sizeof(*s->codepoints));
    size_t *offsets = ngli_calloc(n, sizeof(*offsets));
    uint8_t *breaks = ngli_calloc(n, sizeof(*breaks));
    uint8_t *graphemes = ngli_calloc(n, sizeof(*graphemes));
    s->cps = ngli_calloc(n, sizeof(*s->cps));
    int ret = 0;
    if (!s->codepoints || !offsets || !breaks || !graphemes || !s->cps) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    ngli_utf8_decode(params->text, len, s->codepoints, offsets);
    ngli_unicode_get_line_breaks(s->codepoints, n, breaks);

    /*
     * Fonts have no glyphs for the controls: the tabulation shapes as a space,
     * the line breaks and other controls as the zero width space, a default
     * ignorable HarfBuzz shapes invisible.
     */
    s->shaping_codepoints = ngli_calloc(n, sizeof(*s->shaping_codepoints));
    if (!s->shaping_codepoints) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    for (size_t i = 0; i < n; i++) {
        const uint32_t cp = s->codepoints[i];
        if (cp == 0x0009)
            s->shaping_codepoints[i] = 0x0020;
        else if (cp < 0x0020 || (cp >= 0x007F && cp < 0x00A0) || cp == 0x2028 || cp == 0x2029)
            s->shaping_codepoints[i] = 0x200B;
        else
            s->shaping_codepoints[i] = cp;
    }
    ngli_unicode_get_grapheme_breaks(s->codepoints, n, graphemes);

    /* Words are the runs of non white space characters, white space belongs to the word before */
    hb_unicode_funcs_t *ufuncs = hb_unicode_funcs_get_default();
    uint32_t nb_graphemes = 0, nb_words = 0;
    int in_word = 0;
    for (size_t i = 0; i < n; i++) {
        struct cp_info *c = &s->cps[i];
        c->cp = s->codepoints[i];
        c->offset = (uint32_t)offsets[i];
        c->brk = breaks[i];
        c->space = (uint8_t)is_space(c->cp);
        c->grapheme = nb_graphemes;
        c->grapheme_end = graphemes[i];
        nb_graphemes += graphemes[i];
        if (!c->space && !in_word)
            nb_words++;
        in_word = !c->space;
        c->word = nb_words ? nb_words - 1 : 0;
        c->style = get_style(params, c->offset);
        c->script = hb_unicode_script(ufuncs, c->cp);
    }
    s->layout->nb_graphemes = nb_graphemes;
    s->layout->nb_words = nb_words;

    /* Scripts: the characters common to several scripts take the script around them */
    hb_script_t script = HB_SCRIPT_COMMON;
    for (size_t i = 0; i < n; i++) {
        hb_script_t *sc = &s->cps[i].script;
        if (*sc == HB_SCRIPT_COMMON || *sc == HB_SCRIPT_INHERITED || *sc == HB_SCRIPT_UNKNOWN)
            *sc = script;
        else
            script = *sc;
    }
    script = HB_SCRIPT_COMMON;
    for (size_t i = n; i-- > 0;) {
        hb_script_t *sc = &s->cps[i].script;
        if (*sc == HB_SCRIPT_COMMON)
            *sc = script;
        else
            script = *sc;
    }

    /*
     * Fonts: a grapheme takes the font of its first code point and of its
     * presentation, white space and punctuation keep the text font of what
     * precedes them when it covers them.
     */
    for (size_t i = 0; i < n; i++) {
        struct cp_info *c = &s->cps[i];
        const int grapheme_start = i == 0 || s->cps[i - 1].grapheme != c->grapheme;
        if (!grapheme_start) {
            c->font = s->cps[i - 1].font;
            continue;
        }
        size_t end = i;
        while (!s->cps[end].grapheme_end)
            end++;
        const int emoji = ngli_unicode_is_emoji_presentation(&s->codepoints[i], end - i + 1);
        const int common = hb_unicode_script(ufuncs, c->cp) == HB_SCRIPT_COMMON;
        if (!emoji && common && i > 0 && s->cps[i - 1].style == c->style && !s->cps[i - 1].font->color &&
            ngli_text2d_font_has_codepoint(s->cps[i - 1].font, c->cp))
            c->font = s->cps[i - 1].font;
        else
            c->font = find_font(c->style, c->cp, emoji);
    }

end:
    ngli_free(offsets);
    ngli_free(breaks);
    ngli_free(graphemes);
    return ret;
}

static int resolve_bidi(struct layout_ctx *s, size_t start, size_t end, FriBidiParType *base_dir)
{
    const size_t len = end - start;
    FriBidiCharType *types = ngli_calloc(len, sizeof(*types));
    FriBidiBracketType *brackets = ngli_calloc(len, sizeof(*brackets));
    FriBidiLevel *levels = ngli_calloc(len, sizeof(*levels));
    int ret = 0;
    if (!types || !brackets || !levels) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    const FriBidiChar *str = (const FriBidiChar *)&s->codepoints[start];
    fribidi_get_bidi_types(str, (FriBidiStrIndex)len, types);
    fribidi_get_bracket_types(str, (FriBidiStrIndex)len, types, brackets);
    const enum text2d_direction direction = s->params->direction;
    *base_dir = direction == NGLI_TEXT2D_DIRECTION_LTR ? FRIBIDI_PAR_LTR
              : direction == NGLI_TEXT2D_DIRECTION_RTL ? FRIBIDI_PAR_RTL
              : FRIBIDI_PAR_ON;
    if (!fribidi_get_par_embedding_levels_ex(types, brackets, (FriBidiStrIndex)len, base_dir, levels)) {
        ret = NGL_ERROR_EXTERNAL;
        goto end;
    }
    for (size_t i = 0; i < len; i++)
        s->cps[start + i].level = (uint8_t)NGLI_MAX(levels[i], 0);
end:
    ngli_free(types);
    ngli_free(brackets);
    ngli_free(levels);
    return ret;
}

static int same_run(const struct cp_info *a, const struct cp_info *b)
{
    return a->font == b->font && a->style == b->style && a->level == b->level && a->script == b->script;
}

/* Runs of the code points [start, end) */
static int split_runs(struct layout_ctx *s, size_t start, size_t end)
{
    ngli_darray_clear(&s->runs);
    size_t run_start = start;
    for (size_t i = start + 1; i <= end; i++) {
        if (i < end && same_run(&s->cps[i - 1], &s->cps[i]))
            continue;
        const struct run run = {.start = run_start, .end = i, .level = s->cps[run_start].level};
        if (ngli_darray_try_push(&s->runs, run) < 0)
            return NGL_ERROR_MEMORY;
        run_start = i;
    }
    return 0;
}

/*
 * Shape the code points [start, end) of a run, in the context of the
 * paragraph [para_start, para_end). Return the glyphs in visual order.
 */
static int shape(struct layout_ctx *s, size_t para_start, size_t para_end, size_t start, size_t end,
                 hb_glyph_info_t **infos, hb_glyph_position_t **positions, unsigned int *nb_glyphs)
{
    const struct cp_info *first = &s->cps[start];
    hb_buffer_t *buf = s->buffer;
    hb_buffer_clear_contents(buf);
    hb_buffer_add_codepoints(buf, &s->shaping_codepoints[para_start], (int)(para_end - para_start),
                             (unsigned int)(start - para_start), (int)(end - start));
    hb_buffer_set_direction(buf, first->level & 1 ? HB_DIRECTION_RTL : HB_DIRECTION_LTR);
    hb_buffer_set_script(buf, first->script);
    hb_buffer_set_language(buf, hb_language_get_default());
    hb_buffer_set_cluster_level(buf, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_GRAPHEMES);

    /* Optional ligatures would join letters spaced apart */
    static const hb_feature_t no_ligatures[] = {
        {HB_TAG('l', 'i', 'g', 'a'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
        {HB_TAG('c', 'l', 'i', 'g'), 0, HB_FEATURE_GLOBAL_START, HB_FEATURE_GLOBAL_END},
    };
    const int spaced = first->style->letter_spacing != 0.f;
    hb_shape((hb_font_t *)first->font->hb_font, buf, spaced ? no_ligatures : NULL, spaced ? 2 : 0);

    *infos = hb_buffer_get_glyph_infos(buf, nb_glyphs);
    *positions = hb_buffer_get_glyph_positions(buf, NULL);
    if (hb_buffer_get_content_type(buf) != HB_BUFFER_CONTENT_TYPE_GLYPHS)
        return NGL_ERROR_MEMORY;
    return 0;
}

/* Advance of a glyph in pixels, letter and word spacing included */
static float glyph_advance(const struct layout_ctx *s, size_t para_start, const hb_glyph_info_t *infos,
                           const hb_glyph_position_t *positions, unsigned int i, unsigned int n)
{
    const struct cp_info *c = &s->cps[para_start + infos[i].cluster];
    const struct text2d_style *style = c->style;
    float advance = (float)positions[i].x_advance * style->size / c->font->units_per_em;
    /* Letter spacing after the last glyph of each grapheme in visual order: its glyphs stay together */
    if (i == n - 1 || s->cps[para_start + infos[i + 1].cluster].grapheme != c->grapheme)
        advance += style->letter_spacing;
    if (is_word_separator(c->cp))
        advance += style->word_spacing;
    return advance;
}

/* Advances of the code points from the shaping of whole runs, to break the lines */
static int measure_paragraph(struct layout_ctx *s, size_t start, size_t end)
{
    int ret = split_runs(s, start, end);
    if (ret < 0)
        return ret;
    for (size_t r = 0; r < s->runs.count; r++) {
        const struct run *run = &s->runs.data[r];
        hb_glyph_info_t *infos;
        hb_glyph_position_t *positions;
        unsigned int n;
        if ((ret = shape(s, start, end, run->start, run->end, &infos, &positions, &n)) < 0)
            return ret;
        for (unsigned int i = 0; i < n; i++)
            s->cps[start + infos[i].cluster].advance += glyph_advance(s, start, infos, positions, i, n);
    }
    return 0;
}

static size_t grapheme_start(const struct layout_ctx *s, size_t i)
{
    while (i > 0 && s->cps[i - 1].grapheme == s->cps[i].grapheme)
        i--;
    return i;
}

static size_t grapheme_end(const struct layout_ctx *s, size_t i)
{
    while (!s->cps[i].grapheme_end)
        i++;
    return i + 1;
}

/* End of the line starting at start in the paragraph [start, end) */
static size_t find_line_end(const struct layout_ctx *s, size_t start, size_t end)
{
    const float box_width = s->params->box_width;
    const int wrap = box_width > 0.f && s->params->wrap != NGLI_TEXT2D_WRAP_NONE;
    float width = 0.f, visible = 0.f;
    size_t best = 0;
    for (size_t i = start; i < end; i++) {
        const struct cp_info *c = &s->cps[i];
        width += c->advance;
        if (!c->space)
            visible = width;
        const int overflow = wrap && visible > box_width;
        if (overflow) {
            if (best)
                return best;
            if (s->params->wrap == NGLI_TEXT2D_WRAP_ANYWHERE) {
                /* Emergency break before the grapheme, the first one stays even when too wide */
                const size_t g = grapheme_start(s, i);
                return g > start ? g : grapheme_end(s, i);
            }
        }
        if (c->brk == NGLI_LINE_BREAK_MANDATORY)
            return i + 1;
        if (c->brk == NGLI_LINE_BREAK_ALLOWED) {
            if (overflow)
                return i + 1; /* a word wider than the box: ends at its first opportunity */
            best = i + 1;
        }
    }
    return end;
}

/*
 * Glyphs of the code points [start, end) of a line, appended in visual order
 * from x = 0, and the extent of its content, on the left after the
 * reordering of right-to-left lines. As on Android, the white space counts
 * in it, but the line breaks and the white space ending a line the box wraps
 * or a line separator ends.
 */
static int lay_line(struct layout_ctx *s, size_t para_start, size_t para_end, uint8_t para_level,
                    size_t start, size_t end, uint32_t line_index, float *left, float *right)
{
    struct text2d_layout *layout = s->layout;

    /* L1: trailing white space takes the paragraph level */
    size_t content_end = end;
    while (content_end > start && s->cps[content_end - 1].space)
        content_end--;
    for (size_t i = content_end; i < end; i++)
        s->cps[i].level = para_level;
    const size_t extent_end = end < para_end ? content_end : end;

    int ret = split_runs(s, start, end);
    if (ret < 0)
        return ret;

    /* L2: reverse the sequences of runs at each level, from the highest to the lowest odd level */
    struct run *runs = s->runs.data;
    const size_t nb_runs = s->runs.count;
    uint8_t max_level = 0, min_odd_level = 0xff;
    for (size_t r = 0; r < nb_runs; r++) {
        max_level = NGLI_MAX(max_level, runs[r].level);
        if (runs[r].level & 1)
            min_odd_level = NGLI_MIN(min_odd_level, runs[r].level);
    }
    for (int level = max_level; level >= min_odd_level && level > 0; level--) {
        for (size_t r = 0; r < nb_runs;) {
            if (runs[r].level < level) {
                r++;
                continue;
            }
            size_t r_end = r;
            while (r_end < nb_runs && runs[r_end].level >= level)
                r_end++;
            for (size_t a = r, b = r_end - 1; a < b; a++, b--) {
                const struct run tmp = runs[a];
                runs[a] = runs[b];
                runs[b] = tmp;
            }
            r = r_end;
        }
    }

    float x = 0.f;
    *left = FLT_MAX;
    *right = 0.f;
    for (size_t r = 0; r < nb_runs; r++) {
        const struct run *run = &runs[r];
        const int rtl = run->level & 1;
        hb_glyph_info_t *infos;
        hb_glyph_position_t *positions;
        unsigned int n;
        if ((ret = shape(s, para_start, para_end, run->start, run->end, &infos, &positions, &n)) < 0)
            return ret;
        for (unsigned int i = 0; i < n; i++) {
            const struct cp_info *c = &s->cps[para_start + infos[i].cluster];
            const float scale = c->style->size / c->font->units_per_em;
            const float spacing = c->style->letter_spacing;
            const float dx = s->params->letter_spacing_mode == NGLI_TEXT2D_LETTER_SPACING_SPLIT ? spacing / 2.f
                           : rtl ? spacing : 0.f;
            const struct text2d_glyph glyph = {
                .font      = c->font,
                .id        = infos[i].codepoint,
                .x         = x + (float)positions[i].x_offset * scale,
                .dx        = dx,
                .y         = -(float)positions[i].y_offset * scale,
                .size      = c->style->size,
                .advance   = glyph_advance(s, para_start, infos, positions, i, n),
                .cluster   = c->offset,
                .codepoint = c->cp,
                .space     = c->space,
                .user      = c->style->user,
                .grapheme  = c->grapheme,
                .word      = c->word,
                .line      = line_index,
            };
            if (ngli_darray_try_push(&layout->glyphs, glyph) < 0)
                return NGL_ERROR_MEMORY;
            const size_t index = para_start + infos[i].cluster;
            if (index < extent_end && !ngli_text2d_is_line_break(c->cp)) {
                *left = NGLI_MIN(*left, x);
                *right = NGLI_MAX(*right, x + glyph.advance);
            }
            x += glyph.advance;
        }
    }
    if (*left > *right)
        *left = *right = 0.f; /* nothing counting */
    return 0;
}

/* Ascent and descent of a line from the fonts and sizes of its glyphs, or of the style at its position */
static void get_line_metrics(const struct layout_ctx *s, const struct text2d_line *line, size_t text_pos,
                             float *ascent, float *descent)
{
    *ascent = *descent = 0.f;
    const struct text2d_glyph *glyphs = s->layout->glyphs.data;
    for (size_t i = line->glyph_start; i < line->glyph_start + line->nb_glyphs; i++) {
        const struct text2d_font *font = glyphs[i].font;
        *ascent = NGLI_MAX(*ascent, font->ascender * glyphs[i].size);
        *descent = NGLI_MAX(*descent, font->descender * glyphs[i].size);
    }
    if (!line->nb_glyphs) {
        const struct text2d_style *style = get_style(s->params, text_pos);
        const struct text2d_font *font = style->fonts[0];
        *ascent = font->ascender * style->size;
        *descent = font->descender * style->size;
    }
}

static int push_line(struct layout_ctx *s, size_t start, size_t end, float left, float right,
                     size_t glyph_start, int rtl, int paragraph_end)
{
    struct text2d_layout *layout = s->layout;
    const size_t text_len = strlen(s->params->text);
    const struct text2d_line line = {
        .left          = left,
        .right         = right,
        .glyph_start   = glyph_start,
        .nb_glyphs     = layout->glyphs.count - glyph_start,
        .text_start    = start < s->nb_cps ? s->cps[start].offset : text_len,
        .text_end      = end < s->nb_cps ? s->cps[end].offset : text_len,
        .rtl           = rtl,
        .paragraph_end = paragraph_end,
    };
    if (ngli_darray_try_push(&layout->lines, line) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static void reverse_glyphs(struct text2d_glyph *glyphs, size_t count)
{
    for (size_t a = 0, b = count; a + 1 < b; a++, b--) {
        const struct text2d_glyph tmp = glyphs[a];
        glyphs[a] = glyphs[b - 1];
        glyphs[b - 1] = tmp;
    }
}

/*
 * End of the last line replaced by an ellipsis, shaped with the font of the
 * glyph at that end: the right of left-to-right lines, the left otherwise.
 * Glyphs at that end are dropped until the content fits max_width.
 */
static int add_ellipsis(struct layout_ctx *s, struct text2d_line *line, float max_width)
{
    struct text2d_layout *layout = s->layout;
    if (!line->nb_glyphs)
        return 0;

    struct text2d_glyph *glyphs = &layout->glyphs.data[line->glyph_start];
    const struct text2d_glyph end = line->rtl ? glyphs[0] : glyphs[line->nb_glyphs - 1];
    const struct text2d_font *font = end.font;
    const uint32_t ellipsis = ngli_text2d_font_has_codepoint(font, ELLIPSIS) ? ELLIPSIS : '.';
    const unsigned int count = ellipsis == ELLIPSIS ? 1 : 3;
    const uint32_t cps[3] = {ellipsis, ellipsis, ellipsis};

    hb_buffer_t *buf = s->buffer;
    hb_buffer_clear_contents(buf);
    hb_buffer_add_codepoints(buf, cps, (int)count, 0, (int)count);
    hb_buffer_set_direction(buf, HB_DIRECTION_LTR);
    hb_buffer_set_script(buf, HB_SCRIPT_COMMON);
    hb_shape((hb_font_t *)font->hb_font, buf, NULL, 0);
    unsigned int n;
    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(buf, &n);
    const hb_glyph_position_t *positions = hb_buffer_get_glyph_positions(buf, NULL);
    const float scale = end.size / font->units_per_em;
    float width = 0.f;
    for (unsigned int i = 0; i < n; i++)
        width += (float)positions[i].x_advance * scale;

    /* Kept glyphs: [first, last), the dropped ones at the logical end */
    size_t first = 0, last = line->nb_glyphs;
    float left = line->left, right = line->right;
    while (last > first && max_width > 0.f && right - left + width > max_width) {
        if (line->rtl) {
            first++;
            left = first < last ? glyphs[first].x : right;
        } else {
            right = glyphs[--last].x;
        }
    }

    const size_t nb_kept = last - first;
    memmove(glyphs, glyphs + first, nb_kept * sizeof(*glyphs));
    layout->glyphs.count = line->glyph_start + nb_kept;

    /* Right-to-left: the kept glyphs move right to make room on the left */
    if (line->rtl) {
        for (size_t i = 0; i < nb_kept; i++)
            layout->glyphs.data[line->glyph_start + i].x += width;
        right += width;
    }
    float x = line->rtl ? left : right;
    for (unsigned int i = 0; i < n; i++) {
        const struct text2d_glyph glyph = {
            .font      = font,
            .id        = infos[i].codepoint,
            .x         = x + (float)positions[i].x_offset * scale,
            .y         = -(float)positions[i].y_offset * scale,
            .size      = end.size,
            .advance   = (float)positions[i].x_advance * scale,
            .cluster   = end.cluster,
            .codepoint = ellipsis,
            .user      = end.user,
            .grapheme  = end.grapheme,
            .word      = end.word,
            .line      = end.line,
        };
        if (ngli_darray_try_push(&layout->glyphs, glyph) < 0)
            return NGL_ERROR_MEMORY;
        x += glyph.advance;
    }
    /* Right-to-left: the ellipsis glyphs, appended, go first */
    if (line->rtl) {
        struct text2d_glyph *data = &layout->glyphs.data[line->glyph_start];
        reverse_glyphs(data, nb_kept + n);
        reverse_glyphs(data, n);
        reverse_glyphs(data + n, nb_kept);
    }
    line->nb_glyphs = nb_kept + n;
    line->left = left;
    line->right = line->rtl ? right : x;
    return 0;
}

static int lay_out(struct layout_ctx *s)
{
    const struct text2d_layout_params *params = s->params;
    struct text2d_layout *layout = s->layout;
    const size_t n = s->nb_cps;
    int ret;

    size_t para_start = 0;
    while (para_start < n) {
        /*
         * Paragraphs end with a mandatory break, the end of the text being
         * one, but a line separator, which only ends a line
         */
        size_t para_end = para_start;
        while (para_end + 1 < n &&
               (s->cps[para_end].brk != NGLI_LINE_BREAK_MANDATORY || s->cps[para_end].cp == 0x2028))
            para_end++;
        para_end++;

        FriBidiParType base_dir;
        if ((ret = resolve_bidi(s, para_start, para_end, &base_dir)) < 0)
            return ret;
        const uint8_t para_level = (uint8_t)FRIBIDI_DIR_TO_LEVEL(base_dir);
        if ((ret = measure_paragraph(s, para_start, para_end)) < 0)
            return ret;

        size_t line_start = para_start;
        while (line_start < para_end) {
            const size_t line_end = find_line_end(s, line_start, para_end);
            const size_t glyph_start = layout->glyphs.count;
            float left, right;
            ret = lay_line(s, para_start, para_end, para_level, line_start, line_end,
                           (uint32_t)layout->lines.count, &left, &right);
            if (ret < 0 || (ret = push_line(s, line_start, line_end, left, right, glyph_start,
                                            para_level & 1, line_end == para_end)) < 0)
                return ret;
            line_start = line_end;
        }
        para_start = para_end;
    }

    /* A text ending with a line break ends with an empty line */
    if (n && ngli_text2d_is_line_break(s->cps[n - 1].cp)) {
        const int rtl = params->direction == NGLI_TEXT2D_DIRECTION_RTL;
        if ((ret = push_line(s, n, n, 0.f, 0.f, layout->glyphs.count, rtl, 1)) < 0)
            return ret;
    }

    /* Lines beyond the maximum are cut */
    if (params->max_lines && layout->lines.count > params->max_lines) {
        struct text2d_line *last = &layout->lines.data[params->max_lines - 1];
        layout->glyphs.count = last->glyph_start + last->nb_glyphs;
        layout->lines.count = params->max_lines;
        layout->truncated = 1;
        if (params->ellipsis && (ret = add_ellipsis(s, last, params->box_width)) < 0)
            return ret;
    }

    /*
     * Line boxes, stacked as Android lays them out: the ascent and descent of
     * their fonts, the extra height of the line height below each line but the
     * last
     */
    float y = 0.f;
    for (size_t i = 0; i < layout->lines.count; i++) {
        struct text2d_line *line = &layout->lines.data[i];
        float ascent, descent;
        get_line_metrics(s, line, line->text_start, &ascent, &descent);
        const float natural = ascent + descent;
        const float extra = i + 1 < layout->lines.count ? natural * (params->line_height - 1.f) : 0.f;
        line->top = y;
        line->baseline = y + ascent;
        line->bottom = y + natural + extra;
        y = line->bottom;
        layout->width = NGLI_MAX(layout->width, line->right - line->left);
    }
    layout->height = y;

    /* Alignment in the box, or in the widest line */
    const float box_width = params->box_width > 0.f ? params->box_width : layout->width;
    const float dy = params->box_height <= 0.f ? 0.f
                   : params->valign == NGLI_TEXT2D_VALIGN_CENTER ? (params->box_height - layout->height) / 2.f
                   : params->valign == NGLI_TEXT2D_VALIGN_BOTTOM ? params->box_height - layout->height
                   : 0.f;
    for (size_t i = 0; i < layout->lines.count; i++) {
        struct text2d_line *line = &layout->lines.data[i];
        const float content = line->right - line->left;

        enum text2d_align align = params->align;
        if (align == NGLI_TEXT2D_ALIGN_JUSTIFY && line->paragraph_end)
            align = NGLI_TEXT2D_ALIGN_START;
        if (align == NGLI_TEXT2D_ALIGN_START)
            align = line->rtl ? NGLI_TEXT2D_ALIGN_RIGHT : NGLI_TEXT2D_ALIGN_LEFT;
        else if (align == NGLI_TEXT2D_ALIGN_END)
            align = line->rtl ? NGLI_TEXT2D_ALIGN_LEFT : NGLI_TEXT2D_ALIGN_RIGHT;

        /* Justification: the free space shared by the word separators inside the content */
        size_t nb_separators = 0;
        float extra = 0.f;
        if (align == NGLI_TEXT2D_ALIGN_JUSTIFY) {
            for (size_t g = line->glyph_start; g < line->glyph_start + line->nb_glyphs; g++) {
                const struct text2d_glyph *glyph = &layout->glyphs.data[g];
                nb_separators += is_word_separator(glyph->codepoint) &&
                                 glyph->x >= line->left && glyph->x + glyph->advance <= line->right;
            }
            if (nb_separators)
                extra = (box_width - content) / (float)nb_separators;
            else
                align = line->rtl ? NGLI_TEXT2D_ALIGN_RIGHT : NGLI_TEXT2D_ALIGN_LEFT;
        }

        const float target = align == NGLI_TEXT2D_ALIGN_CENTER ? (box_width - content) / 2.f
                           : align == NGLI_TEXT2D_ALIGN_RIGHT ? box_width - content
                           : 0.f;
        float shift = target - line->left;
        for (size_t g = line->glyph_start; g < line->glyph_start + line->nb_glyphs; g++) {
            struct text2d_glyph *glyph = &layout->glyphs.data[g];
            const int separator = extra != 0.f && is_word_separator(glyph->codepoint) &&
                                  glyph->x >= line->left && glyph->x + glyph->advance <= line->right;
            glyph->x += shift;
            glyph->y += line->baseline + dy;
            if (separator) {
                glyph->advance += extra;
                shift += extra;
            }
        }
        line->left = target;
        line->right = target + content + extra * (float)nb_separators;
        line->top += dy;
        line->baseline += dy;
        line->bottom += dy;
    }
    return 0;
}

int ngli_text2d_layout_build(struct text2d_layout *s, const struct text2d_layout_params *params)
{
    ngli_text2d_layout_reset(s);
    if (!params->style.nb_fonts) {
        LOG(ERROR, "text layout requires a font");
        return NGL_ERROR_INVALID_ARG;
    }
    for (size_t i = 0; i < params->nb_spans; i++) {
        if (!params->spans[i].style.nb_fonts) {
            LOG(ERROR, "text span %zu has no font", i);
            return NGL_ERROR_INVALID_ARG;
        }
    }

    struct layout_ctx ctx = {.params = params, .layout = s};
    ctx.buffer = hb_buffer_create();
    int ret = hb_buffer_allocation_successful(ctx.buffer) ? 0 : NGL_ERROR_MEMORY;
    if (ret >= 0)
        ret = analyze_text(&ctx);
    if (ret >= 0)
        ret = lay_out(&ctx);
    hb_buffer_destroy(ctx.buffer);
    ngli_darray_reset(&ctx.runs);
    ngli_free(ctx.codepoints);
    ngli_free(ctx.shaping_codepoints);
    ngli_free(ctx.cps);
    if (ret < 0)
        ngli_text2d_layout_reset(s);
    return ret;
}
