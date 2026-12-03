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
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "internal.h"
#include "math_utils.h"
#include "node_animated.h"
#include "node_text2deffect.h"
#include "libnopeutil/memory.h"
#include "utils/prng.h"
#include "libnopeutil/utils.h"

enum text2deffect_target {
    TARGET_CHAR,
    TARGET_WORD,
    TARGET_LINE,
    TARGET_TEXT,
};

enum text2deffect_shuffle {
    SHUFFLE_NONE,
    SHUFFLE_WORD,
    SHUFFLE_LINE,
    SHUFFLE_TEXT,
};

enum text2deffect_unit {
    UNIT_PIXEL,
    UNIT_PART,
};

static const struct param_choices target_choices = {
    .name = "text2d_effect_target",
    .consts = {
        {"char", TARGET_CHAR, .desc = NGLI_DOCSTRING("characters, white space excluded")},
        {"word", TARGET_WORD, .desc = NGLI_DOCSTRING("words, a word cut by a line wrap makes two")},
        {"line", TARGET_LINE, .desc = NGLI_DOCSTRING("lines")},
        {"text", TARGET_TEXT, .desc = NGLI_DOCSTRING("the whole text")},
        {NULL},
    },
};

static const struct param_choices shuffle_choices = {
    .name = "text2d_effect_shuffle",
    .consts = {
        {"none", SHUFFLE_NONE, .desc = NGLI_DOCSTRING("the parts start in the order of the text")},
        {"word", SHUFFLE_WORD, .desc = NGLI_DOCSTRING("the start times are shuffled within each word")},
        {"line", SHUFFLE_LINE, .desc = NGLI_DOCSTRING("the start times are shuffled within each line")},
        {"text", SHUFFLE_TEXT, .desc = NGLI_DOCSTRING("the start times are shuffled across the text")},
        {NULL},
    },
};

static const struct param_choices layer_choices = {
    .name = "text2d_effect_layer",
    .consts = {
        {"glyphs",     NGLI_TEXT2D_LAYER_GLYPHS,     .desc = NGLI_DOCSTRING("the letters")},
        {"background", NGLI_TEXT2D_LAYER_BACKGROUND, .desc = NGLI_DOCSTRING("the background boxes, each one with "
                                                                          "the part of its first letter")},
        {NULL},
    },
};

static const struct param_choices unit_choices = {
    .name = "text2d_effect_unit",
    .consts = {
        {"pixel", UNIT_PIXEL, .desc = NGLI_DOCSTRING("pixels")},
        {"part",  UNIT_PART,  .desc = NGLI_DOCSTRING("fractions of the part box size")},
        {NULL},
    },
};

struct text2deffect_opts {
    int32_t layer;
    int32_t target;
    struct ngli_u32_darray parts;
    double start;
    double end;
    double char_delay;
    double word_delay;
    double line_delay;
    struct ngli_f64_darray word_delays;
    struct ngli_f64_darray part_starts;
    int32_t shuffle;
    uint32_t shuffle_seed;
    struct ngl_node *opacity_node;
    float opacity;
    struct ngl_node *translate_node;
    float translate[2];
    int32_t translate_unit;
    struct ngl_node *gather_node;
    float gather[2];
    float gather_point[2];
    struct ngl_node *scale_node;
    float scale[2];
    struct ngl_node *rotation_node;
    float rotation;
    struct ngl_node *blur_node;
    float blur;
    float padding[4];
    float anchor[2];
    int32_t clip;
    struct ngl_node *clip_rect_node;
    float clip_rect[4];
    struct ngl_node *clip_feather_node;
    float clip_feather[4];
    struct ngl_node *fill_color_node;
    float fill_color[3];
    struct ngl_node *fill_color_mix_node;
    float fill_color_mix;
    struct ngl_node *fill_opacity_node;
    float fill_opacity;
    struct ngl_node *stroke_color_node;
    float stroke_color[3];
    struct ngl_node *stroke_color_mix_node;
    float stroke_color_mix;
    struct ngl_node *stroke_opacity_node;
    float stroke_opacity;
};

#define OFFSET(x) offsetof(struct text2deffect_opts, x)
static const struct node_param text2deffect_params[] = {
    {
        .key       = "layer",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(layer),
        .def_value = {.i32 = NGLI_TEXT2D_LAYER_GLYPHS},
        .choices   = &layer_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("what the effect animates"),
    },
    {
        .key       = "target",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(target),
        .def_value = {.i32 = TARGET_TEXT},
        .choices   = &target_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("parts of the text the effect animates each on its own"),
    },
    {
        .key    = "parts",
        .type   = NGLI_PARAM_TYPE_U32LIST,
        .offset = OFFSET(parts),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("indices of the parts the effect applies to, in the order of the text, all "
                                 "of them when empty; the parts take their start times among all the parts, "
                                 "and the indices past the last part select nothing"),
    },
    {
        .key    = "start",
        .type   = NGLI_PARAM_TYPE_F64,
        .offset = OFFSET(start),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("time the effect starts applying, and the start time of the first part"),
    },
    {
        .key       = "end",
        .type      = NGLI_PARAM_TYPE_F64,
        .offset    = OFFSET(end),
        .def_value = {.f64 = -1.0},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("time the effect stops applying, negative for never"),
    },
    {
        .key    = "char_delay",
        .type   = NGLI_PARAM_TYPE_F64,
        .offset = OFFSET(char_delay),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("seconds the start time of the parts takes after each character, the white "
                                 "space ones included, the line breaks not"),
    },
    {
        .key    = "word_delay",
        .type   = NGLI_PARAM_TYPE_F64,
        .offset = OFFSET(word_delay),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("seconds the start time of the parts takes after each word"),
    },
    {
        .key    = "line_delay",
        .type   = NGLI_PARAM_TYPE_F64,
        .offset = OFFSET(line_delay),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("seconds the start time of the parts takes after each line"),
    },
    {
        .key    = "word_delays",
        .type   = NGLI_PARAM_TYPE_F64LIST,
        .offset = OFFSET(word_delays),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("seconds the start time of the parts takes after each word, "
                                 "word_delay past the end of the list"),
    },
    {
        .key    = "part_starts",
        .type   = NGLI_PARAM_TYPE_F64LIST,
        .offset = OFFSET(part_starts),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("start times of the parts in seconds after start, in the order of the text, in "
                                 "place of the times the delays give them; the parts past the end of the list "
                                 "take their delays"),
    },
    {
        .key       = "shuffle",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(shuffle),
        .def_value = {.i32 = SHUFFLE_NONE},
        .choices   = &shuffle_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("scope within which the parts exchange their start times"),
    },
    {
        .key    = "shuffle_seed",
        .type   = NGLI_PARAM_TYPE_U32,
        .offset = OFFSET(shuffle_seed),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("seed of the shuffle"),
    },
    {
        .key        = "opacity",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(opacity_node),
        .def_value  = {.f32 = 1.f},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("opacity of the parts; the animations of the effect run in the time "
                                     "elapsed since the start time of each part"),
    },
    {
        .key        = "translate",
        .type       = NGLI_PARAM_TYPE_VEC2,
        .offset     = OFFSET(translate_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC2, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("translation of the parts, in translate_unit"),
    },
    {
        .key       = "translate_unit",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(translate_unit),
        .def_value = {.i32 = UNIT_PIXEL},
        .choices   = &unit_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("unit of translate"),
    },
    {
        .key        = "gather",
        .type       = NGLI_PARAM_TYPE_VEC2,
        .offset     = OFFSET(gather_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC2, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("fractions (x, y) of the way from where they rest to gather_point the "
                                     "anchors of the parts move: 0 leaves them, 1 brings them all to the point"),
    },
    {
        .key    = "gather_point",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(gather_point),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("point the parts gather to, in pixels in the local space of the text"),
    },
    {
        .key        = "scale",
        .type       = NGLI_PARAM_TYPE_VEC2,
        .offset     = OFFSET(scale_node),
        .def_value  = {.vec = {1.f, 1.f}},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC2, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("scale factors of the parts around the anchor"),
    },
    {
        .key        = "rotation",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(rotation_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("rotation of the parts around the anchor, in degrees"),
    },
    {
        .key        = "blur",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(blur_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("standard deviation in pixels of the Gaussian blurring the coverage of the "
                                     "parts, as Skia's normal blur mask filter, before the transforms of the "
                                     "effects; the blurs of several effects add their variances"),
    },
    {
        .key    = "padding",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(padding),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("space (left, top, right, bottom) in pixels added around the boxes of the parts, "
                                 "which their part units, pivot and clipping window follow"),
    },
    {
        .key    = "anchor",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(anchor),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("pivot of the scale and rotation, and point gather moves, offset from the "
                                 "origin of the parts in fractions of their box size; the origin is the "
                                 "horizontal center of a part on its baseline, the center of the whole text"),
    },
    {
        .key    = "clip",
        .type   = NGLI_PARAM_TYPE_BOOL,
        .offset = OFFSET(clip),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("whether the parts are clipped by clip_rect"),
    },
    {
        .key        = "clip_rect",
        .type       = NGLI_PARAM_TYPE_VEC4,
        .offset     = OFFSET(clip_rect_node),
        .def_value  = {.vec = {0.f, 0.f, 1.f, 1.f}},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC4, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("clipping window (x, y, width, height) of the parts in fractions of their "
                                     "box grown by clip_feather, staying where the box is at rest while the "
                                     "parts move"),
    },
    {
        .key        = "clip_feather",
        .type       = NGLI_PARAM_TYPE_VEC4,
        .offset     = OFFSET(clip_feather_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC4, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("widths (left, top, right, bottom) in pixels of soft edges of the clipping "
                                     "window, inside it; the window spans the box grown by them, so that sweeping "
                                     "it across starts with the parts hidden and ends with them shown"),
    },
    {
        .key        = "fill_color",
        .type       = NGLI_PARAM_TYPE_VEC3,
        .offset     = OFFSET(fill_color_node),
        .def_value  = {.vec = {1.f, 1.f, 1.f}},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC3, NGL_NODE_ANIMATEDCOLOR, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("color replacing the fill_color_mix fraction of the fill color of the parts; "
                                     "an AnimatedVec3 interpolates its sRGB-encoded values, an AnimatedColor in "
                                     "linear light"),
    },
    {
        .key        = "fill_color_mix",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(fill_color_mix_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("fraction of the color of the fill paint of the parts replaced by fill_color, "
                                     "0 to 1, on the sRGB-encoded values the paints composite in: fill_color painted "
                                     "at this opacity over the fill, which keeps its alpha, each effect over the "
                                     "previous ones; the background paint on the background layer; the color glyphs "
                                     "keep their colors but the foreground one, the fill color"),
    },
    {
        .key        = "fill_opacity",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(fill_opacity_node),
        .def_value  = {.f32 = 1.f},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("opacity of the fill of the parts, multiplied by the ones of the other effects; "
                                     "the background paint on the background layer; the color glyphs keep their "
                                     "opacity but the one of their foreground color, the fill color"),
    },
    {
        .key        = "stroke_color",
        .type       = NGLI_PARAM_TYPE_VEC3,
        .offset     = OFFSET(stroke_color_node),
        .def_value  = {.vec = {1.f, 1.f, 1.f}},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDVEC3, NGL_NODE_ANIMATEDCOLOR, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("color replacing the stroke_color_mix fraction of the stroke color of the "
                                     "parts, as fill_color"),
    },
    {
        .key        = "stroke_color_mix",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(stroke_color_mix_node),
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("fraction of the color of the stroke paint of the parts replaced by "
                                     "stroke_color, as fill_color_mix; nothing on the background layer"),
    },
    {
        .key        = "stroke_opacity",
        .type       = NGLI_PARAM_TYPE_F32,
        .offset     = OFFSET(stroke_opacity_node),
        .def_value  = {.f32 = 1.f},
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .node_types = (const uint32_t[]){NGL_NODE_ANIMATEDFLOAT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("opacity of the stroke of the parts, multiplied by the ones of the other "
                                     "effects; nothing on the background layer"),
    },
    {NULL},
};
#undef OFFSET

void ngli_text2d_parts_reset(struct text2d_parts *s)
{
    ngli_darray_reset(&s->parts);
    ngli_darray_reset(&s->glyph_parts);
}

void ngli_text2d_part_state_init(struct text2d_part_state *s)
{
    *s = (struct text2d_part_state){
        .matrix  = {1.f, 0.f, 0.f, 1.f},
        .opacity = 1.f,
        .clip    = {-NGLI_TEXT2D_UNBOUNDED, -NGLI_TEXT2D_UNBOUNDED, NGLI_TEXT2D_UNBOUNDED, NGLI_TEXT2D_UNBOUNDED},
        .fill_opacity   = 1.f,
        .stroke_opacity = 1.f,
    };
}

/* A premultiplied color over another: source-over */
static void color_over(float *dst, const float *src)
{
    for (size_t i = 0; i < 4; i++)
        dst[i] = dst[i] * (1.f - src[3]) + src[i];
}

/*
 * The transform of an effect applies to the positions the previous effects
 * gave, the clip windows all apply to the final positions: each edge of
 * their intersection keeps the soft edge of the window it comes from. The
 * colors of an effect go over the ones of the previous effects.
 */
void ngli_text2d_part_state_apply(struct text2d_part_state *s, const struct text2d_part_state *effect)
{
    const float *a = effect->matrix;
    const float *b = s->matrix;
    const float matrix[4] = {
        a[0] * b[0] + a[2] * b[1],
        a[1] * b[0] + a[3] * b[1],
        a[0] * b[2] + a[2] * b[3],
        a[1] * b[2] + a[3] * b[3],
    };
    const float offset[2] = {
        a[0] * s->offset[0] + a[2] * s->offset[1] + effect->offset[0],
        a[1] * s->offset[0] + a[3] * s->offset[1] + effect->offset[1],
    };
    memcpy(s->matrix, matrix, sizeof(matrix));
    memcpy(s->offset, offset, sizeof(offset));
    s->opacity *= effect->opacity;
    s->blur = sqrtf(s->blur * s->blur + effect->blur * effect->blur);
    for (size_t i = 0; i < 4; i++) {
        const float edge = effect->clip[i];
        const int inside = i < 2 ? edge > s->clip[i] : edge < s->clip[i];
        if (inside)
            s->feather[i] = effect->feather[i];
        else if (edge == s->clip[i])
            s->feather[i] = NGLI_MAX(s->feather[i], effect->feather[i]);
        if (inside)
            s->clip[i] = edge;
    }
    color_over(s->fill_color, effect->fill_color);
    color_over(s->stroke_color, effect->stroke_color);
    s->fill_opacity *= effect->fill_opacity;
    s->stroke_opacity *= effect->stroke_opacity;
}

enum text2d_layer ngli_text2deffect_get_layer(const struct ngl_node *node)
{
    const struct text2deffect_opts *o = node->opts;
    return (enum text2d_layer)o->layer;
}

/* Whether the effect can blur its parts */
int ngli_text2deffect_has_blur(const struct ngl_node *node)
{
    const struct text2deffect_opts *o = node->opts;
    return o->blur_node || o->blur > 0.f;
}

int ngli_text2deffect_is_active(const struct ngl_node *node, double t)
{
    const struct text2deffect_opts *o = node->opts;
    return t >= o->start && (o->end < 0.0 || t < o->end);
}

/* Keys of the parts a glyph belongs to, ordered as the text reads */
typedef uint64_t (*key_func)(const struct text2d_glyph *glyph);

static uint64_t char_key(const struct text2d_glyph *glyph)
{
    return glyph->grapheme;
}

static uint64_t word_key(const struct text2d_glyph *glyph)
{
    return (uint64_t)glyph->line << 32 | glyph->word;
}

static uint64_t line_key(const struct text2d_glyph *glyph)
{
    return glyph->line;
}

static uint64_t text_key(const struct text2d_glyph *glyph)
{
    return 0;
}

static key_func get_part_key_func(int32_t target)
{
    switch (target) {
    case TARGET_CHAR: return char_key;
    case TARGET_WORD: return word_key;
    case TARGET_LINE: return line_key;
    default:          return text_key;
    }
}

static int cmp_u64(const void *a, const void *b)
{
    const uint64_t x = *(const uint64_t *)a;
    const uint64_t y = *(const uint64_t *)b;
    return (x > y) - (x < y);
}

NGLI_DECLARE_DARRAY_WITH_NAME(u64_darray, uint64_t);

/* Sorted distinct keys of the glyphs drawing something */
/* Keys of the glyphs, the white space ones too with spaces, but the line breaks */
static int get_keys(const struct text2d_layout *layout, key_func get_key, int spaces, struct u64_darray *keys)
{
    for (size_t i = 0; i < layout->glyphs.count; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[i];
        if (glyph->space && (!spaces || ngli_text2d_is_line_break(glyph->codepoint)))
            continue;
        if (ngli_darray_try_push(keys, get_key(glyph)) < 0)
            return NGL_ERROR_MEMORY;
    }
    if (!keys->count)
        return 0;
    qsort(keys->data, keys->count, sizeof(*keys->data), cmp_u64);
    size_t count = 1;
    for (size_t i = 1; i < keys->count; i++)
        if (keys->data[i] != keys->data[count - 1])
            keys->data[count++] = keys->data[i];
    keys->count = count;
    return 0;
}

/* Number of keys below key */
static size_t get_rank(const struct u64_darray *keys, uint64_t key)
{
    size_t lo = 0, hi = keys->count;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (keys->data[mid] < key)
            lo = mid + 1;
        else
            hi = mid;
    }
    return lo;
}

int ngli_text2d_count_parts(const struct text2d_layout *layout, size_t *nb_chars, size_t *nb_words)
{
    struct u64_darray chars = {0}, words = {0};
    int ret;
    if ((ret = get_keys(layout, char_key, 1, &chars)) >= 0 &&
        (ret = get_keys(layout, word_key, 0, &words)) >= 0) {
        *nb_chars = chars.count;
        *nb_words = words.count;
    }
    ngli_darray_reset(&chars);
    ngli_darray_reset(&words);
    return ret;
}

void ngli_text2d_parts_set_boxes(struct text2d_parts *s, const struct text2d_box *boxes, size_t nb_boxes)
{
    for (size_t i = 0; i < s->parts.count; i++) {
        float *box = s->parts.data[i].box;
        box[0] = box[1] = FLT_MAX;
        box[2] = box[3] = -FLT_MAX;
    }
    for (size_t i = 0; i < nb_boxes; i++) {
        const uint32_t part = s->glyph_parts.data[boxes[i].glyph];
        if (part == NGLI_TEXT2D_NO_PART)
            continue;
        float *box = s->parts.data[part].box;
        const float *rect = boxes[i].rect;
        box[0] = NGLI_MIN(box[0], rect[0]);
        box[1] = NGLI_MIN(box[1], rect[1]);
        box[2] = NGLI_MAX(box[2], rect[2]);
        box[3] = NGLI_MAX(box[3], rect[3]);
    }
    for (size_t i = 0; i < s->parts.count; i++) {
        struct text2d_part *part = &s->parts.data[i];
        if (part->box[0] > part->box[2])
            memset(part->box, 0, sizeof(part->box));
        part->origin[0] = (part->box[0] + part->box[2]) / 2.f;
        part->origin[1] = (part->box[1] + part->box[3]) / 2.f;
    }
}

struct part_info {
    uint64_t first_char; /* key of its first character */
    uint64_t first_word; /* key of the word of its first character */
    uint32_t line;       /* line of its first character */
};

NGLI_DECLARE_DARRAY_WITH_NAME(part_info_darray, struct part_info);

/* Group of a part in the shuffle scope */
static uint64_t get_shuffle_group(int32_t shuffle, const struct part_info *info)
{
    switch (shuffle) {
    case SHUFFLE_WORD: return info->first_word;
    case SHUFFLE_LINE: return info->line;
    default:           return 0;
    }
}

/* Exchange the start times of the parts of each group, the groups in the order of the text */
static int shuffle_starts(const struct text2deffect_opts *o, const struct part_info_darray *infos,
                          struct text2d_parts *dst)
{
    NGLI_DARRAY(double) starts = {0};
    uint64_t state = o->shuffle_seed;
    size_t first = 0;
    while (first < dst->parts.count) {
        const uint64_t group = get_shuffle_group(o->shuffle, &infos->data[first]);
        size_t last = first + 1;
        while (last < dst->parts.count && get_shuffle_group(o->shuffle, &infos->data[last]) == group)
            last++;
        ngli_darray_clear(&starts);
        for (size_t i = first; i < last; i++) {
            if (ngli_darray_try_push(&starts, dst->parts.data[i].start) < 0) {
                ngli_darray_reset(&starts);
                return NGL_ERROR_MEMORY;
            }
        }
        NGLI_PRNG_SHUFFLE(&state, starts.data, starts.count);
        for (size_t i = first; i < last; i++)
            dst->parts.data[i].start = starts.data[i - first];
        first = last;
    }
    ngli_darray_reset(&starts);
    return 0;
}

/*
 * Parts of the layout of a text at box (x, y, width, height). Each part
 * starts at its time in part_starts, or once the parts before it take their
 * delays: a character delay for each character, a word delay for each word,
 * and a line delay for each line before its first character. The glyphs of
 * the parts out of the selection are in none.
 */
int ngli_text2deffect_get_parts(const struct ngl_node *node, const struct text2d_layout *layout,
                                const float *box, struct text2d_parts *dst)
{
    const struct text2deffect_opts *o = node->opts;
    const key_func part_key = get_part_key_func(o->target);
    struct u64_darray chars = {0}, words = {0}, parts = {0};
    struct part_info_darray infos = {0};
    uint8_t *selected = NULL;
    int ret;

    ngli_darray_clear(&dst->parts);
    ngli_darray_clear(&dst->glyph_parts);

    /* The characters take their delay, the white space ones too, as Mojo's */
    if ((ret = get_keys(layout, char_key, 1, &chars)) < 0 ||
        (ret = get_keys(layout, word_key, 0, &words)) < 0 ||
        (ret = get_keys(layout, part_key, 0, &parts)) < 0)
        goto end;

    for (size_t i = 0; i < parts.count; i++) {
        const struct text2d_part part = {.box = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX}};
        const struct part_info info = {.first_char = UINT64_MAX};
        if (ngli_darray_try_push(&dst->parts, part) < 0 || ngli_darray_try_push(&infos, info) < 0) {
            ret = NGL_ERROR_MEMORY;
            goto end;
        }
    }

    /* Extent of each part: its glyphs, from the ascent to the descent of their fonts */
    for (size_t i = 0; i < layout->glyphs.count; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[i];
        uint32_t index = NGLI_TEXT2D_NO_PART;
        if (!glyph->space) {
            index = (uint32_t)get_rank(&parts, part_key(glyph));
            struct text2d_part *part = &dst->parts.data[index];
            const struct text2d_line *line = &layout->lines.data[glyph->line];
            const float x0 = box[0] + glyph->x;
            const float x1 = x0 + glyph->advance;
            part->box[0] = NGLI_MIN(part->box[0], x0);
            part->box[1] = NGLI_MIN(part->box[1], box[1] + line->baseline - glyph->font->ascender * glyph->size);
            part->box[2] = NGLI_MAX(part->box[2], x1);
            part->box[3] = NGLI_MAX(part->box[3], box[1] + line->baseline + glyph->font->descender * glyph->size);
            part->origin[1] = box[1] + line->baseline;

            struct part_info *info = &infos.data[index];
            if (char_key(glyph) < info->first_char) {
                info->first_char = char_key(glyph);
                info->first_word = word_key(glyph);
                info->line = glyph->line;
            }
        }
        if (ngli_darray_try_push(&dst->glyph_parts, index) < 0) {
            ret = NGL_ERROR_MEMORY;
            goto end;
        }
    }

    double word_delays = 0.0; /* delays of the words before the current part */
    size_t nb_words = 0;
    for (size_t i = 0; i < dst->parts.count; i++) {
        struct text2d_part *part = &dst->parts.data[i];
        const struct part_info *info = &infos.data[i];

        part->box[0] -= o->padding[0];
        part->box[1] -= o->padding[1];
        part->box[2] += o->padding[2];
        part->box[3] += o->padding[3];
        part->origin[0] = (part->box[0] + part->box[2]) / 2.f;
        if (o->target == TARGET_TEXT)
            part->origin[1] = (part->box[1] + part->box[3]) / 2.f;

        const size_t words_before = get_rank(&words, info->first_word);
        for (; nb_words < words_before; nb_words++)
            word_delays += nb_words < o->word_delays.count ? o->word_delays.data[nb_words] : o->word_delay;
        const double delays = (double)get_rank(&chars, info->first_char) * o->char_delay
                            + word_delays
                            + (double)info->line * o->line_delay;
        part->start = o->start + (i < o->part_starts.count ? o->part_starts.data[i] : delays);
    }

    if (o->shuffle != SHUFFLE_NONE && (ret = shuffle_starts(o, &infos, dst)) < 0)
        goto end;

    if (o->parts.count && dst->parts.count) {
        selected = ngli_calloc(dst->parts.count, sizeof(*selected));
        if (!selected) {
            ret = NGL_ERROR_MEMORY;
            goto end;
        }
        for (size_t i = 0; i < o->parts.count; i++) {
            if (o->parts.data[i] < dst->parts.count)
                selected[o->parts.data[i]] = 1;
        }
        for (size_t i = 0; i < dst->glyph_parts.count; i++) {
            const uint32_t part = dst->glyph_parts.data[i];
            if (part != NGLI_TEXT2D_NO_PART && !selected[part])
                dst->glyph_parts.data[i] = NGLI_TEXT2D_NO_PART;
        }
    }

end:
    ngli_free(selected);
    ngli_darray_reset(&chars);
    ngli_darray_reset(&words);
    ngli_darray_reset(&parts);
    ngli_darray_reset(&infos);
    return ret;
}

static int evaluate(struct ngl_node *node, const float *value, size_t size, double t, float *dst)
{
    if (!node) {
        memcpy(dst, value, size);
        return 0;
    }
    return ngli_animated_evaluate(node, dst, t);
}

/* A color over a paint: premultiplied by its mix, the fraction of the paint color it replaces */
static int get_paint_color(struct ngl_node *color_node, const float *color, struct ngl_node *mix_node,
                           const float *mix, double t, float *dst)
{
    float value;
    int ret = evaluate(mix_node, mix, sizeof(value), t, &value);
    if (ret < 0)
        return ret;
    const float alpha = NGLI_CLAMP(value, 0.f, 1.f);
    if (alpha == 0.f)
        return 0;
    ret = evaluate(color_node, color, 3 * sizeof(*dst), t, dst);
    if (ret < 0)
        return ret;
    for (size_t i = 0; i < 3; i++)
        dst[i] *= alpha;
    dst[3] = alpha;
    return 0;
}

int ngli_text2deffect_get_state(struct ngl_node *node, const struct text2d_part *part, double t,
                                struct text2d_part_state *dst)
{
    const struct text2deffect_opts *o = node->opts;
    const double part_time = t - part->start;

    float opacity, translate[2], gather[2], scale[2], rotation, blur, clip_rect[4], feather[4];
    int ret;
    if ((ret = evaluate(o->opacity_node, &o->opacity, sizeof(opacity), part_time, &opacity)) < 0 ||
        (ret = evaluate(o->translate_node, o->translate, sizeof(translate), part_time, translate)) < 0 ||
        (ret = evaluate(o->gather_node, o->gather, sizeof(gather), part_time, gather)) < 0 ||
        (ret = evaluate(o->scale_node, o->scale, sizeof(scale), part_time, scale)) < 0 ||
        (ret = evaluate(o->rotation_node, &o->rotation, sizeof(rotation), part_time, &rotation)) < 0 ||
        (ret = evaluate(o->blur_node, &o->blur, sizeof(blur), part_time, &blur)) < 0 ||
        (ret = evaluate(o->clip_rect_node, o->clip_rect, sizeof(clip_rect), part_time, clip_rect)) < 0 ||
        (ret = evaluate(o->clip_feather_node, o->clip_feather, sizeof(feather), part_time, feather)) < 0)
        return ret;

    const float *box = part->box;
    const float size[2] = {box[2] - box[0], box[3] - box[1]};
    if (o->translate_unit == UNIT_PART) {
        translate[0] *= size[0];
        translate[1] *= size[1];
    }

    /* Rotation and scale around the pivot, then translation, the pivot moving toward the gather point */
    const float pivot[2] = {
        part->origin[0] + o->anchor[0] * size[0],
        part->origin[1] + o->anchor[1] * size[1],
    };
    translate[0] += gather[0] * (o->gather_point[0] - pivot[0]);
    translate[1] += gather[1] * (o->gather_point[1] - pivot[1]);
    const float angle = NGLI_DEG2RAD(rotation);
    const float c = cosf(angle);
    const float s = sinf(angle);
    ngli_text2d_part_state_init(dst);
    dst->matrix[0] =  c * scale[0];
    dst->matrix[1] =  s * scale[0];
    dst->matrix[2] = -s * scale[1];
    dst->matrix[3] =  c * scale[1];
    dst->offset[0] = pivot[0] + translate[0] - (dst->matrix[0] * pivot[0] + dst->matrix[2] * pivot[1]);
    dst->offset[1] = pivot[1] + translate[1] - (dst->matrix[1] * pivot[0] + dst->matrix[3] * pivot[1]);
    dst->opacity = NGLI_CLAMP(opacity, 0.f, 1.f);
    dst->blur = NGLI_MAX(blur, 0.f);

    float fill_opacity, stroke_opacity;
    ret = get_paint_color(o->fill_color_node, o->fill_color, o->fill_color_mix_node, &o->fill_color_mix,
                          part_time, dst->fill_color);
    if (ret < 0)
        return ret;
    ret = get_paint_color(o->stroke_color_node, o->stroke_color, o->stroke_color_mix_node, &o->stroke_color_mix,
                          part_time, dst->stroke_color);
    if (ret < 0)
        return ret;
    ret = evaluate(o->fill_opacity_node, &o->fill_opacity, sizeof(fill_opacity), part_time, &fill_opacity);
    if (ret < 0)
        return ret;
    ret = evaluate(o->stroke_opacity_node, &o->stroke_opacity, sizeof(stroke_opacity), part_time, &stroke_opacity);
    if (ret < 0)
        return ret;
    dst->fill_opacity = NGLI_CLAMP(fill_opacity, 0.f, 1.f);
    dst->stroke_opacity = NGLI_CLAMP(stroke_opacity, 0.f, 1.f);

    if (o->clip) {
        for (size_t i = 0; i < 4; i++)
            dst->feather[i] = NGLI_MAX(feather[i], 0.f);
        const float *f = dst->feather;
        const float grown[2] = {size[0] + f[0] + f[2], size[1] + f[1] + f[3]};
        dst->clip[0] = box[0] - f[0] + clip_rect[0] * grown[0];
        dst->clip[1] = box[1] - f[1] + clip_rect[1] * grown[1];
        dst->clip[2] = dst->clip[0] + NGLI_MAX(clip_rect[2], 0.f) * grown[0];
        dst->clip[3] = dst->clip[1] + NGLI_MAX(clip_rect[3], 0.f) * grown[1];
    }
    return 0;
}

const struct node_class ngli_text2deffect_class = {
    .id        = NGL_NODE_TEXT2DEFFECT,
    .name      = "Text2DEffect",
    .opts_size = sizeof(struct text2deffect_opts),
    .params    = text2deffect_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};
