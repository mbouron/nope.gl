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
#include <stdio.h>
#include <string.h>

#include "text2d_layout.h"

static int nb_failures;

#define CHECK(cond) do {                                                        \
    if (!(cond)) {                                                              \
        fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); \
        nb_failures++;                                                          \
    }                                                                           \
} while (0)

#define NEAR(a, b) (fabsf((a) - (b)) < 1e-3f)

static struct text2d_font latin, arabic, japanese, emoji, emoji_colr;

static struct text2d_layout_params params_for(const char *text, const struct text2d_font *const *fonts, size_t nb_fonts)
{
    return (struct text2d_layout_params) {
        .text        = text,
        .style       = {.fonts = fonts, .nb_fonts = nb_fonts, .size = 32.f},
        .align       = NGLI_TEXT2D_ALIGN_START,
        .valign      = NGLI_TEXT2D_VALIGN_TOP,
        .wrap        = NGLI_TEXT2D_WRAP_WORD,
        .line_height = 1.f,
    };
}

static void check_lines_fit(const struct text2d_layout *l, float box_width)
{
    for (size_t i = 0; i < l->lines.count; i++) {
        const struct text2d_line *line = &l->lines.data[i];
        CHECK(line->right - line->left <= box_width + 1e-3f);
        CHECK(line->left >= -1e-3f);
    }
}

static void test_single_line(void)
{
    const struct text2d_font *fonts[] = {&latin};
    struct text2d_layout l;
    ngli_text2d_layout_init(&l);
    const struct text2d_layout_params p = params_for("Hello world", fonts, 1);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 1);
    CHECK(l.glyphs.count == 11);
    CHECK(l.nb_words == 2 && l.nb_graphemes == 11);
    CHECK(l.width > 0.f && l.height > 0.f);
    for (size_t i = 1; i < l.glyphs.count; i++)
        CHECK(l.glyphs.data[i].x > l.glyphs.data[i - 1].x);
    const struct text2d_line *line = &l.lines.data[0];
    CHECK(NEAR(line->top, 0.f) && line->baseline > line->top && line->bottom > line->baseline);
    CHECK(NEAR(l.glyphs.data[0].y, line->baseline));
    CHECK(l.glyphs.data[6].word == 1 && l.glyphs.data[5].word == 0); /* the space belongs to "Hello" */
    CHECK(l.glyphs.data[5].space && !l.glyphs.data[4].space && !l.glyphs.data[6].space);
    CHECK(line->text_start == 0 && line->text_end == 11);

    /* Letter spacing after each grapheme */
    struct text2d_layout spaced;
    ngli_text2d_layout_init(&spaced);
    struct text2d_layout_params ps = p;
    ps.style.letter_spacing = 2.f;
    CHECK(ngli_text2d_layout_build(&spaced, &ps) == 0);
    CHECK(NEAR(spaced.width, l.width + 2.f * 11.f)); /* to each grapheme, the last one included */
    CHECK(NEAR(spaced.glyphs.data[0].x, l.glyphs.data[0].x) && NEAR(spaced.glyphs.data[0].dx, 1.f)); /* half before */

    /* Letter spacing after each grapheme: the same advances, drawn from their origin */
    ps.letter_spacing_mode = NGLI_TEXT2D_LETTER_SPACING_AFTER;
    CHECK(ngli_text2d_layout_build(&spaced, &ps) == 0);
    CHECK(NEAR(spaced.width, l.width + 2.f * 11.f));
    CHECK(NEAR(spaced.glyphs.data[0].x, l.glyphs.data[0].x) && NEAR(spaced.glyphs.data[0].dx, 0.f));
    ngli_text2d_layout_reset(&spaced);
    ngli_text2d_layout_reset(&l);
}

static void test_wrapping(void)
{
    const struct text2d_font *fonts[] = {&latin};
    struct text2d_layout l;
    ngli_text2d_layout_init(&l);
    struct text2d_layout_params p = params_for("The quick brown fox jumps over the lazy dog", fonts, 1);
    p.box_width = 200.f;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count > 2);
    check_lines_fit(&l, p.box_width);
    for (size_t i = 1; i < l.lines.count; i++) {
        CHECK(l.lines.data[i].text_start == l.lines.data[i - 1].text_end);
        CHECK(NEAR(l.lines.data[i].top, l.lines.data[i - 1].bottom));
        CHECK(p.text[l.lines.data[i].text_start] != ' ');
    }

    /* Right and center alignment */
    p.align = NGLI_TEXT2D_ALIGN_RIGHT;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    for (size_t i = 0; i < l.lines.count; i++)
        CHECK(NEAR(l.lines.data[i].right, p.box_width));
    p.align = NGLI_TEXT2D_ALIGN_CENTER;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    for (size_t i = 0; i < l.lines.count; i++)
        CHECK(NEAR(l.lines.data[i].left, p.box_width - l.lines.data[i].right));

    /* Justify: every line but the last fills the box */
    p.align = NGLI_TEXT2D_ALIGN_JUSTIFY;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    for (size_t i = 0; i + 1 < l.lines.count; i++)
        CHECK(NEAR(l.lines.data[i].left, 0.f) && NEAR(l.lines.data[i].right, p.box_width));
    CHECK(l.lines.data[l.lines.count - 1].right < p.box_width);

    /* Line height doubles the distance between the baselines, the extra height below each line but the last */
    p.align = NGLI_TEXT2D_ALIGN_START;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    const float distance = l.lines.data[1].baseline - l.lines.data[0].baseline;
    const float height = l.height;
    p.line_height = 2.f;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(NEAR(l.lines.data[1].baseline - l.lines.data[0].baseline, 2.f * distance));
    CHECK(NEAR(l.lines.data[0].baseline - l.lines.data[0].top, l.lines.data[1].baseline - l.lines.data[1].top));
    CHECK(NEAR(l.height, 2.f * height - distance));

    /* A word wider than the box overflows, unless breaking anywhere */
    p.line_height = 1.f;
    p.text = "incomprehensibilities";
    p.box_width = 100.f;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 1 && l.width > p.box_width);
    p.wrap = NGLI_TEXT2D_WRAP_ANYWHERE;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count > 2);
    check_lines_fit(&l, p.box_width);

    /* Vertical alignment */
    p.text = "Hello";
    p.box_height = 300.f;
    p.valign = NGLI_TEXT2D_VALIGN_BOTTOM;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(NEAR(l.lines.data[0].bottom, 300.f));
    p.valign = NGLI_TEXT2D_VALIGN_CENTER;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(NEAR(l.lines.data[0].top, 300.f - l.lines.data[0].bottom));
    ngli_text2d_layout_reset(&l);
}

static void test_breaks_and_truncation(void)
{
    const struct text2d_font *fonts[] = {&latin};
    struct text2d_layout l;
    ngli_text2d_layout_init(&l);
    struct text2d_layout_params p = params_for("one\ntwo", fonts, 1);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 2 && l.lines.data[0].paragraph_end && l.lines.data[1].paragraph_end);
    p.text = "one\n";
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 2 && l.lines.data[1].nb_glyphs == 0 && l.lines.data[1].bottom > l.lines.data[0].bottom);
    p.text = "";
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 0 && l.glyphs.count == 0 && l.height == 0.f);

    /* Maximum lines with an ellipsis fitting the box */
    p.text = "The quick brown fox jumps over the lazy dog";
    p.box_width = 200.f;
    p.max_lines = 2;
    p.ellipsis = 1;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 2 && l.truncated);
    check_lines_fit(&l, p.box_width);
    const struct text2d_line *last = &l.lines.data[1];
    const struct text2d_glyph *end = &l.glyphs.data[last->glyph_start + last->nb_glyphs - 1];
    CHECK(end->codepoint == 0x2026 || end->codepoint == '.');
    CHECK(l.glyphs.count == last->glyph_start + last->nb_glyphs);

    /* Combining marks join their base in a grapheme */
    p = params_for("e\xcc\x81t\xc3\xa9", fonts, 1);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.nb_graphemes == 3);
    ngli_text2d_layout_reset(&l);
}

static void test_bidi_and_fallback(void)
{
    /* Arabic: right-to-left paragraph, aligned to the right at the start */
    const struct text2d_font *arabic_fonts[] = {&arabic};
    struct text2d_layout l;
    ngli_text2d_layout_init(&l);
    struct text2d_layout_params p = params_for("\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 \xd8\xa8\xd9\x83", arabic_fonts, 1);
    p.box_width = 400.f;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 1 && l.lines.data[0].rtl);
    CHECK(NEAR(l.lines.data[0].right, p.box_width));
    /* Visual order: the first word is on the right */
    CHECK(l.glyphs.data[0].word == 1 && l.glyphs.data[l.glyphs.count - 1].word == 0);

    /* Mixed: left-to-right paragraph with an Arabic word */
    const struct text2d_font *mixed_fonts[] = {&latin, &arabic};
    p = params_for("abc \xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 def", mixed_fonts, 2);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 1 && !l.lines.data[0].rtl);
    CHECK(l.glyphs.data[0].font == &latin && l.glyphs.data[l.glyphs.count - 1].font == &latin);
    int has_arabic = 0;
    for (size_t i = 0; i < l.glyphs.count; i++)
        has_arabic |= l.glyphs.data[i].font == &arabic;
    CHECK(has_arabic);

    /* Fallback to the font covering the characters */
    const struct text2d_font *fonts[] = {&latin, &japanese};
    p = params_for("Hi \xe3\x81\x93\xe3\x82\x93\xe3\x81\xab\xe3\x81\xa1\xe3\x81\xaf", fonts, 2);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.glyphs.data[0].font == &latin && l.glyphs.data[l.glyphs.count - 1].font == &japanese);
    CHECK(l.glyphs.data[l.glyphs.count - 1].id != 0);

    /* A right-to-left line cut narrower than its ellipsis keeps the ellipsis alone */
    p = params_for("\xd9\x85\xd8\xb1\xd8\xad\xd8\xa8\xd8\xa7 \xd8\xa8\xd9\x83", arabic_fonts, 1);
    p.box_width = 1.f;
    p.max_lines = 1;
    p.ellipsis = 1;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.lines.count == 1 && l.truncated && l.lines.data[0].rtl);
    const struct text2d_line *cut = &l.lines.data[0];
    CHECK(cut->nb_glyphs > 0 && l.glyphs.count == cut->nb_glyphs);
    float ellipsis_width = 0.f;
    for (size_t i = 0; i < l.glyphs.count; i++) {
        CHECK(l.glyphs.data[i].codepoint == 0x2026 || l.glyphs.data[i].codepoint == '.');
        ellipsis_width += l.glyphs.data[i].advance;
    }
    CHECK(NEAR(cut->right - cut->left, ellipsis_width));
    ngli_text2d_layout_reset(&l);
}

static uint32_t get_glyph(const struct text2d_font *font, uint32_t codepoint)
{
    hb_codepoint_t glyph = 0;
    hb_font_get_nominal_glyph(font->hb_font, codepoint, &glyph);
    return glyph;
}

/* The font of the glyph of the cluster at a byte offset */
static const struct text2d_font *font_at(const struct text2d_layout *l, uint32_t cluster)
{
    for (size_t i = 0; i < l->glyphs.count; i++)
        if (l->glyphs.data[i].cluster == cluster)
            return l->glyphs.data[i].font;
    return NULL;
}

static void test_emoji(void)
{
    /* A color bitmap font: the metrics from its tables, the largest bitmaps placed in em */
    CHECK(emoji.color && emoji.bitmap_ppem == 109 && emoji.units_per_em == 2048.f);
    CHECK(NEAR(emoji.ascender, 1900.f / 2048.f) && NEAR(emoji.descender, 500.f / 2048.f));
    struct text2d_bitmap bitmap;
    CHECK(ngli_text2d_font_get_glyph_bitmap(&emoji, get_glyph(&emoji, 0x1F600), &bitmap) == 0);
    CHECK(bitmap.width == 136 && bitmap.height == 128);
    CHECK(NEAR(bitmap.rect[2] - bitmap.rect[0], 136.f / 109.f) && NEAR(bitmap.rect[3] - bitmap.rect[1], 128.f / 109.f));
    ngli_text2d_bitmap_reset(&bitmap);
    /* No bitmap for the white space */
    CHECK(ngli_text2d_font_get_glyph_bitmap(&emoji, get_glyph(&emoji, ' '), &bitmap) == 0);
    CHECK(!bitmap.width && !bitmap.pixels);
    /* Text fonts have no bitmap */
    CHECK(ngli_text2d_font_get_glyph_bitmap(&latin, get_glyph(&latin, 'a'), &bitmap) == 0);
    CHECK(!bitmap.width);

    /* A color font of layers (COLRv1): its glyphs painted at 128 pixels per em, the image extents placed in em */
    CHECK(emoji_colr.color && emoji_colr.paint && !emoji_colr.bitmap_ppem);
    CHECK(ngli_text2d_font_get_glyph_bitmap(&emoji_colr, get_glyph(&emoji_colr, 0x1F600), &bitmap) == 0);
    CHECK(bitmap.width == 140 && bitmap.height == 136);
    CHECK(NEAR(bitmap.rect[0], 8.f / 128.f) && NEAR(bitmap.rect[1], -112.f / 128.f));
    CHECK(NEAR(bitmap.rect[2], 148.f / 128.f) && NEAR(bitmap.rect[3], 24.f / 128.f));
    /* From the top down: the forehead above the mouth */
    if (bitmap.pixels) {
        const uint8_t *forehead = bitmap.pixels + ((size_t)(bitmap.height * 3 / 10) * bitmap.width + bitmap.width / 2) * 4;
        const uint8_t *mouth = bitmap.pixels + ((size_t)(bitmap.height * 7 / 10) * bitmap.width + bitmap.width / 2) * 4;
        CHECK(forehead[0] > 200 && forehead[3] == 255 && mouth[0] < 128 && mouth[3] == 255);
    }
    ngli_text2d_bitmap_reset(&bitmap);
    CHECK(ngli_text2d_font_get_glyph_bitmap(&emoji_colr, get_glyph(&emoji_colr, ' '), &bitmap) == 0);
    CHECK(!bitmap.width && !bitmap.pixels);

    /*
     * The emojis take the color font, the text around them, the white space
     * and the digits after them included, the text font
     */
    const struct text2d_font *fonts[] = {&latin, &emoji};
    struct text2d_layout l;
    ngli_text2d_layout_init(&l);
    struct text2d_layout_params p = params_for("a \xf0\x9f\x98\x80 1", fonts, 2);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(font_at(&l, 0) == &latin && font_at(&l, 1) == &latin && font_at(&l, 2) == &emoji);
    CHECK(font_at(&l, 6) == &latin && font_at(&l, 7) == &latin);

    /* A keycap: the digit presents as an emoji, the sequence in one glyph */
    p = params_for("1\xef\xb8\x8f\xe2\x83\xa3", fonts, 2);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.glyphs.count == 1 && l.glyphs.data[0].font == &emoji && l.glyphs.data[0].id != 0);

    /* A flag: two regional indicators in one glyph */
    p = params_for("\xf0\x9f\x87\xab\xf0\x9f\x87\xb7", fonts, 2);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.glyphs.count == 1 && l.glyphs.data[0].font == &emoji && l.glyphs.data[0].id != 0);

    /* The text presentation prefers the text fonts, wherever they are listed */
    const struct text2d_font *emoji_first[] = {&emoji, &latin};
    p = params_for("1", emoji_first, 2);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(font_at(&l, 0) == &latin);

    /* Without text font, the color font covering it */
    const struct text2d_font *emoji_only[] = {&emoji};
    p = params_for("1", emoji_only, 1);
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(font_at(&l, 0) == &emoji && l.glyphs.data[0].id != 0);
    ngli_text2d_layout_reset(&l);
}

/* Letter spacing modes: the same advances, extents and line breaks, the glyphs of a grapheme together */
static void test_letter_spacing(void)
{
    struct text2d_layout split, after;
    ngli_text2d_layout_init(&split);
    ngli_text2d_layout_init(&after);

    const struct text2d_font *fonts[] = {&latin};
    struct text2d_layout_params p = params_for("The quick brown fox jumps over the lazy dog", fonts, 1);
    p.box_width = 200.f;
    p.align = NGLI_TEXT2D_ALIGN_CENTER;
    p.style.letter_spacing = 6.f;
    CHECK(ngli_text2d_layout_build(&split, &p) == 0);
    p.letter_spacing_mode = NGLI_TEXT2D_LETTER_SPACING_AFTER;
    CHECK(ngli_text2d_layout_build(&after, &p) == 0);
    CHECK(split.lines.count > 2 && split.lines.count == after.lines.count && split.glyphs.count == after.glyphs.count);
    for (size_t i = 0; i < split.lines.count && i < after.lines.count; i++) {
        const struct text2d_line *a = &split.lines.data[i], *b = &after.lines.data[i];
        CHECK(a->text_start == b->text_start && a->text_end == b->text_end);
        CHECK(NEAR(a->left, b->left) && NEAR(a->right, b->right));
    }
    /* The spacing after the last letter counts in the centered extent: the letters sit half a spacing left */
    for (size_t i = 0; i < split.glyphs.count && i < after.glyphs.count; i++) {
        const struct text2d_glyph *a = &split.glyphs.data[i], *b = &after.glyphs.data[i];
        CHECK(NEAR(a->x, b->x) && NEAR(a->advance, b->advance) && NEAR(a->dx - b->dx, 3.f));
    }

    /* Right-to-left: the marks stay on their letters, the spacing after them is on their left */
    const struct text2d_font *arabic_fonts[] = {&arabic};
    struct text2d_layout plain;
    ngli_text2d_layout_init(&plain);
    p = params_for("\xd8\xa8\xd9\x8e\xd8\xaa\xd9\x8e", arabic_fonts, 1); /* beh fatha teh fatha */
    CHECK(ngli_text2d_layout_build(&plain, &p) == 0);
    p.style.letter_spacing = 10.f;
    CHECK(ngli_text2d_layout_build(&split, &p) == 0);
    p.letter_spacing_mode = NGLI_TEXT2D_LETTER_SPACING_AFTER;
    CHECK(ngli_text2d_layout_build(&after, &p) == 0);
    CHECK(plain.nb_graphemes == 2 && plain.glyphs.count == 4);
    CHECK(split.glyphs.count == plain.glyphs.count && after.glyphs.count == plain.glyphs.count);
    for (size_t i = 0; i + 1 < plain.glyphs.count && plain.glyphs.count == split.glyphs.count &&
                       plain.glyphs.count == after.glyphs.count; i++) {
        const struct text2d_glyph *g = &plain.glyphs.data[i];
        if (g->grapheme != plain.glyphs.data[i + 1].grapheme)
            continue;
        const float distance = plain.glyphs.data[i + 1].x - g->x;
        CHECK(NEAR(split.glyphs.data[i + 1].x - split.glyphs.data[i].x, distance));
        CHECK(NEAR(after.glyphs.data[i + 1].x - after.glyphs.data[i].x, distance));
    }
    for (size_t i = 0; i < split.glyphs.count && i < after.glyphs.count; i++)
        CHECK(NEAR(split.glyphs.data[i].dx, 5.f) && NEAR(after.glyphs.data[i].dx, 10.f));

    ngli_text2d_layout_reset(&plain);
    ngli_text2d_layout_reset(&split);
    ngli_text2d_layout_reset(&after);
}

static void test_spans(void)
{
    const struct text2d_font *fonts[] = {&latin};
    const struct text2d_span spans[] = {
        {.start = 6, .end = 11, .style = {.fonts = fonts, .nb_fonts = 1, .size = 64.f, .user = 7}},
    };
    struct text2d_layout l;
    ngli_text2d_layout_init(&l);
    struct text2d_layout_params p = params_for("Hello world", fonts, 1);
    p.spans = spans;
    p.nb_spans = 1;
    CHECK(ngli_text2d_layout_build(&l, &p) == 0);
    CHECK(l.glyphs.data[0].size == 32.f && l.glyphs.data[0].user == 0);
    CHECK(l.glyphs.data[10].size == 64.f && l.glyphs.data[10].user == 7);
    /* The line box takes the largest size */
    CHECK(l.lines.data[0].baseline > latin.ascender * 64.f - 1e-3f);
    ngli_text2d_layout_reset(&l);
}

int main(int ac, char **av)
{
    if (ac != 6) {
        fprintf(stderr, "usage: %s <latin font> <arabic font> <japanese font> <emoji font> <emoji colr font>\n", av[0]);
        return 1;
    }
    if (ngli_text2d_font_init(&latin, av[1], 0) < 0 ||
        ngli_text2d_font_init(&arabic, av[2], 0) < 0 ||
        ngli_text2d_font_init(&japanese, av[3], 0) < 0 ||
        ngli_text2d_font_init(&emoji, av[4], 0) < 0 ||
        ngli_text2d_font_init(&emoji_colr, av[5], 0) < 0)
        return 1;

    /* The capital letters stand between the baseline and the ascender */
    CHECK(latin.cap_height > 0.5f && latin.cap_height < latin.ascender);

    test_single_line();
    test_wrapping();
    test_breaks_and_truncation();
    test_bidi_and_fallback();
    test_emoji();
    test_letter_spacing();
    test_spans();

    ngli_text2d_font_reset(&latin);
    ngli_text2d_font_reset(&arabic);
    ngli_text2d_font_reset(&japanese);
    ngli_text2d_font_reset(&emoji);
    ngli_text2d_font_reset(&emoji_colr);
    if (nb_failures)
        fprintf(stderr, "%d failure(s)\n", nb_failures);
    return nb_failures != 0;
}
