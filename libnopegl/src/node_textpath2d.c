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

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "log.h"
#include "node_path2d.h"
#include "node_text2d.h"
#include "path2d.h"

/*
 * TextPath2D: the outlines of the glyphs of a text laid out as by Text2D, where
 * Text2D draws them
 */

struct textpath2d_opts {
    struct text2d_layout_opts layout;
};

static const struct node_param textpath2d_params[] = {
    NGLI_TEXT2D_LAYOUT_PARAMS(struct textpath2d_opts, layout,
                              "UTF-8 text, the outlines of its glyphs making the path in the order of the text, "
                              "line after line, the contours of each glyph in the order of its font; the color "
                              "glyphs add the outline of their base glyph, none for the bitmap ones (emoji)"),
    {NULL},
};

#if HAVE_TEXT_LIBRARIES

#include "text2d_font.h"
#include "text2d_layout.h"

/* Position of a glyph in the order of the text */
struct glyph_rank {
    uint32_t line;
    uint32_t grapheme;
    uint32_t rank; /* the glyphs of a grapheme in the direction of the line */
    uint32_t glyph;
};

NGLI_DECLARE_DARRAY_WITH_NAME(glyph_rank_darray, struct glyph_rank);

/* What the path is built with, kept between the builds */
struct path_builder {
    struct glyph_rank_darray ranks;
    struct path2d glyph;
};

static int compare_ranks(const void *a, const void *b)
{
    const struct glyph_rank *ra = a;
    const struct glyph_rank *rb = b;
    if (ra->line != rb->line)
        return ra->line < rb->line ? -1 : 1;
    if (ra->grapheme != rb->grapheme)
        return ra->grapheme < rb->grapheme ? -1 : 1;
    if (ra->rank != rb->rank)
        return ra->rank < rb->rank ? -1 : 1;
    return 0;
}

/*
 * The glyph outlines of the layout in the order of the text, placed as Text2D
 * places its glyph quads. The glyphs of a line are in visual order: sorted by
 * grapheme, the glyphs of a grapheme keep the direction of the line, and the
 * ellipsis, sharing the grapheme of the glyph it follows, ends the line.
 */
static int build_path(struct path_builder *s, const struct text2d_node_layout *text_layout, struct path2d *dst)
{
    const struct text2d_layout *layout = &text_layout->layout;
    const float *box = text_layout->key.box;
    const size_t nb_glyphs = layout->glyphs.count;

    ngli_darray_clear(&s->ranks);
    if (ngli_darray_try_reserve(&s->ranks, nb_glyphs) < 0)
        return NGL_ERROR_MEMORY;
    for (size_t i = 0; i < nb_glyphs; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[i];
        const int rtl = layout->lines.data[glyph->line].rtl;
        const struct glyph_rank rank = {
            .line     = glyph->line,
            .grapheme = glyph->grapheme,
            .rank     = (uint32_t)(rtl ? nb_glyphs - 1 - i : i),
            .glyph    = (uint32_t)i,
        };
        ngli_darray_push(&s->ranks, rank);
    }
    if (nb_glyphs)
        qsort(s->ranks.data, nb_glyphs, sizeof(*s->ranks.data), compare_ranks);

    ngli_path2d_clear(dst);
    for (size_t i = 0; i < nb_glyphs; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[s->ranks.data[i].glyph];
        ngli_path2d_clear(&s->glyph);
        int ret = ngli_text2d_font_get_glyph_path(glyph->font, glyph->id, &s->glyph);
        if (ret < 0)
            return ret;
        const float matrix[] = {
            glyph->size, 0.f,
            0.f, glyph->size,
            box[0] + glyph->x + glyph->dx, box[1] + glyph->y,
        };
        ngli_path2d_transform(&s->glyph, matrix);
        ret = ngli_path2d_append(dst, &s->glyph);
        if (ret < 0)
            return ret;
    }
    return 0;
}

static void path_builder_init(struct path_builder *s)
{
    memset(s, 0, sizeof(*s));
    ngli_path2d_init(&s->glyph);
}

static void path_builder_reset(struct path_builder *s)
{
    ngli_darray_reset(&s->ranks);
    ngli_path2d_reset(&s->glyph);
}

struct textpath2d_priv {
    struct path2d_info info;
    struct text2d_node_layout text_layout;
    int built;
    struct path_builder builder;
    struct path2d path; /* built, then swapped with the one of info */
};

NGLI_STATIC_ASSERT(offsetof(struct textpath2d_priv, info) == 0, "path2d_info must be first in textpath2d_priv");

static int textpath2d_init(struct ngl_node *node)
{
    struct textpath2d_priv *s = node->priv_data;
    const struct textpath2d_opts *o = node->opts;
    ngli_path2d_init(&s->info.path);
    ngli_path2d_init(&s->path);
    path_builder_init(&s->builder);
    return ngli_text2d_node_layout_init(&s->text_layout, &o->layout);
}

static int textpath2d_update(struct ngl_node *node, double t)
{
    struct textpath2d_priv *s = node->priv_data;
    const struct textpath2d_opts *o = node->opts;

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    ret = ngli_text2d_node_layout_update(&s->text_layout, &o->layout);
    if (ret < 0)
        return ret;
    if (!ret && s->built)
        return 0;

    s->built = 0;
    ret = build_path(&s->builder, &s->text_layout, &s->path);
    if (ret < 0)
        return ret;
    const struct path2d path = s->info.path;
    s->info.path = s->path;
    s->path = path;
    s->info.version++;
    s->built = 1;
    return 0;
}

static void textpath2d_uninit(struct ngl_node *node)
{
    struct textpath2d_priv *s = node->priv_data;
    ngli_path2d_reset(&s->info.path);
    ngli_path2d_reset(&s->path);
    path_builder_reset(&s->builder);
    ngli_text2d_node_layout_reset(&s->text_layout);
}

int ngli_textpath2d_build_at(struct ngl_node *node, double t, struct path2d *dst)
{
    const struct textpath2d_opts *o = node->opts;
    struct path_builder builder;
    path_builder_init(&builder);
    struct text2d_node_layout text_layout;
    int ret = ngli_text2d_node_layout_init_at(&text_layout, &o->layout, t);
    if (ret >= 0)
        ret = build_path(&builder, &text_layout, dst);
    ngli_text2d_node_layout_reset(&text_layout);
    path_builder_reset(&builder);
    return ret;
}

#else

static int textpath2d_init(struct ngl_node *node)
{
    LOG(ERROR, "nope.gl is not compiled with text libraries support");
    return NGL_ERROR_UNSUPPORTED;
}

int ngli_textpath2d_build_at(struct ngl_node *node, double t, struct path2d *dst)
{
    LOG(ERROR, "nope.gl is not compiled with text libraries support");
    return NGL_ERROR_UNSUPPORTED;
}

#endif

const struct node_class ngli_textpath2d_class = {
    .id        = NGL_NODE_TEXTPATH2D,
    .name      = "TextPath2D",
    .init      = textpath2d_init,
#if HAVE_TEXT_LIBRARIES
    .update    = textpath2d_update,
    .uninit    = textpath2d_uninit,
    .priv_size = sizeof(struct textpath2d_priv),
#endif
    .opts_size = sizeof(struct textpath2d_opts),
    .params    = textpath2d_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};
