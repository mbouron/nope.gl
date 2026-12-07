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
#include <string.h>

#include "blend_mode.h"
#include "internal.h"
#include "log.h"
#include "node2d.h"
#include "node_paint.h"
#include "node_path2d.h"
#include "node_stroke2d.h"
#include "node_text.h"
#include "node_text2d.h"
#include "node_text2deffect.h"
#include "node_uniform.h"
#include "libnopeutil/memory.h"

#if HAVE_TEXT_LIBRARIES
#include "aabb.h"
#include "draw2d.h"
#include "image_atlas.h"
#include "math_utils.h"
#include "path2d.h"
#include "path2d_boundary.h"
#include "path2d_measure.h"
#include "path2d_stroke.h"
#include "resource.h"
#include "slug.h"
#include "text2d_band.h"
#include "text2d_font.h"
#include "text2d_layout.h"
#include "libnopeutil/hmap.h"
#include "libnopeutil/string.h"
#include "libnopeutil/utils.h"

/* GLSL shaders as strings */
#include "text2d_background_frag.h"
#include "text2d_background_path_vert.h"
#include "text2d_background_vert.h"
#include "text2d_frag.h"
#include "text2d_vert.h"
#endif

/* Maximum distance between cubics and their quadratic approximations, in em */
#define CURVE_TOLERANCE 1e-4f

const struct param_choices ngli_text2d_halign_choices = {
    .name = "text2d_halign",
    .consts = {
        {"start",   NGLI_TEXT2D_ALIGN_START,   .desc = NGLI_DOCSTRING("left in left-to-right paragraphs, right otherwise")},
        {"end",     NGLI_TEXT2D_ALIGN_END,     .desc = NGLI_DOCSTRING("right in left-to-right paragraphs, left otherwise")},
        {"left",    NGLI_TEXT2D_ALIGN_LEFT,    .desc = NGLI_DOCSTRING("left")},
        {"center",  NGLI_TEXT2D_ALIGN_CENTER,  .desc = NGLI_DOCSTRING("center")},
        {"right",   NGLI_TEXT2D_ALIGN_RIGHT,   .desc = NGLI_DOCSTRING("right")},
        {"justify", NGLI_TEXT2D_ALIGN_JUSTIFY, .desc = NGLI_DOCSTRING("both sides, the last line of the paragraphs at the start")},
        {NULL},
    },
};

const struct param_choices ngli_text2d_valign_choices = {
    .name = "text2d_valign",
    .consts = {
        {"top",    NGLI_TEXT2D_VALIGN_TOP,    .desc = NGLI_DOCSTRING("top")},
        {"center", NGLI_TEXT2D_VALIGN_CENTER, .desc = NGLI_DOCSTRING("center")},
        {"bottom", NGLI_TEXT2D_VALIGN_BOTTOM, .desc = NGLI_DOCSTRING("bottom")},
        {NULL},
    },
};

const struct param_choices ngli_text2d_wrap_choices = {
    .name = "text2d_wrap",
    .consts = {
        {"none",     NGLI_TEXT2D_WRAP_NONE,     .desc = NGLI_DOCSTRING("lines only end at line breaks")},
        {"word",     NGLI_TEXT2D_WRAP_WORD,     .desc = NGLI_DOCSTRING("between words, words wider than the box overflow")},
        {"anywhere", NGLI_TEXT2D_WRAP_ANYWHERE, .desc = NGLI_DOCSTRING("between words, and between letters for the words wider than the box")},
        {NULL},
    },
};

const struct param_choices ngli_text2d_direction_choices = {
    .name = "text2d_direction",
    .consts = {
        {"auto", NGLI_TEXT2D_DIRECTION_AUTO, .desc = NGLI_DOCSTRING("from the first letter with a direction in each paragraph")},
        {"ltr",  NGLI_TEXT2D_DIRECTION_LTR,  .desc = NGLI_DOCSTRING("left to right")},
        {"rtl",  NGLI_TEXT2D_DIRECTION_RTL,  .desc = NGLI_DOCSTRING("right to left")},
        {NULL},
    },
};

const struct param_choices ngli_text2d_letter_spacing_mode_choices = {
    .name = "text2d_letter_spacing_mode",
    .consts = {
        {"split", NGLI_TEXT2D_LETTER_SPACING_SPLIT, .desc = NGLI_DOCSTRING("half before and half after each letter, "
                                                                           "as on Android")},
        {"after", NGLI_TEXT2D_LETTER_SPACING_AFTER, .desc = NGLI_DOCSTRING("after each letter in reading order, as "
                                                                           "Core Text (iOS) and CSS: the spacing "
                                                                           "after the last letter of a line counts "
                                                                           "in its extent, a centered line sits half "
                                                                           "a spacing toward its start")},
        {NULL},
    },
};

enum background_target {
    BACKGROUND_LINE,
    BACKGROUND_WORD,
    BACKGROUND_TEXT,
};

static const struct param_choices background_target_choices = {
    .name = "text2d_background_target",
    .consts = {
        {"line", BACKGROUND_LINE, .desc = NGLI_DOCSTRING("a box for each line")},
        {"word", BACKGROUND_WORD, .desc = NGLI_DOCSTRING("a box for each word, a word cut by a line wrap having two")},
        {"text", BACKGROUND_TEXT, .desc = NGLI_DOCSTRING("a box around the whole text")},
        {NULL},
    },
};

struct text2d_opts {
    struct text2d_layout_opts layout;
    struct ngl_node *path_node;
    struct ngl_node *path_spacing_node;
    float path_spacing;
    struct ngl_node *fill_node;
    struct ngl_node *stroke_node;
    int32_t supersample;
    struct ngl_node *paint_rect_node;
    float paint_rect[4];
    struct ngl_node *background_node;
    int32_t background_target;
    struct ngl_node *background_padding_node;
    float background_padding[4];
    struct ngl_node *background_corner_radius_node;
    float background_corner_radius;
    struct ngli_node_darray effects;
    struct ngli_node2d_opts node2d;
    struct ngl_node *clip_rect_node;
    float clip_rect[4];
    struct ngl_node *clip_corner_radius_node;
    float clip_corner_radius[2];
};

#define OFFSET(x) offsetof(struct text2d_opts, x)
static const struct node_param text2d_params[] = {
    NGLI_TEXT2D_LAYOUT_PARAMS(struct text2d_opts, layout, "UTF-8 text"), {
        .key        = "path",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(path_node),
        .node_types = ngli_path2d_node_types,
        .desc       = NGLI_DOCSTRING("path the text follows, in its local space, as SVG lays text on a path: the "
                                     "first baseline runs along it, whatever the box y and the vertical alignment; "
                                     "the x of the middle of the advance of each character becomes its distance "
                                     "along the path, scaled by path_spacing, the contours one after the other, and "
                                     "its offset below the first baseline an offset along the tangent turned a "
                                     "quarter clockwise; each character keeps its shape, turned along the path. The "
                                     "characters past the ends of an open path, where the effects move them, are "
                                     "hidden; around a single closed contour, the distances wrap and the characters "
                                     "of one turn from the box x show. The effects, their clipping windows and the "
                                     "paints apply to the text laid out straight, the background boxes bend along "
                                     "the path"),
    },
    {
        .key       = "path_spacing",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(path_spacing_node),
        .def_value = {.f32 = 1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("factor of the distances along the path from the point of each line its "
                                    "horizontal alignment holds: the start, middle or end of the box, of the widest "
                                    "line without box width, the start for the justified lines; the characters keep "
                                    "their size, gathering toward that point below 1, spreading away from it above. "
                                    "It applies after the effects, which move the letters in the text laid out "
                                    "straight"),
    },
    {
        .key        = "fill",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(fill_node),
        .node_types = ngli_paint_node_types,
        .desc       = NGLI_DOCSTRING("paint filling the letters"),
    },
    {
        .key        = "stroke",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(stroke_node),
        .node_types = (const uint32_t[]){NGL_NODE_STROKE2D, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("stroke of the letters outlines, drawn over the fill"),
    },
    {
        .key    = "supersample",
        .type   = NGLI_PARAM_TYPE_BOOL,
        .offset = OFFSET(supersample),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc   = NGLI_DOCSTRING("anti-alias the fill with four samples in the pixels near two of its edges, "
                                 "for small text, at a higher rendering cost"),
    },
    {
        .key    = "paint_rect",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(paint_rect_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("rectangle (x, y, width, height) the paints are mapped onto; the box, or the "
                                 "lines bounds without box, when width or height is 0"),
    },
    {
        .key        = "background",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(background_node),
        .node_types = ngli_paint_node_types,
        .desc       = NGLI_DOCSTRING("paint of boxes under the letters, spanning the ascent and descent of their "
                                     "fonts. On a path, a box bends into a band: its ends stay as far from the "
                                     "middle of its first and last characters as at rest, whatever the path spacing, "
                                     "its height runs along the normal; it goes round the corners of the path on "
                                     "their outer side and stops at their bisector on the inner one, overlapping "
                                     "itself there where the path turns again or the band ends within reach, and "
                                     "folds past the centres of curvature. A band stops across the path at the ends "
                                     "of its contour; around a single closed contour, a box covers the letters of "
                                     "the turn that shows, and one turn long or more, it becomes a ring. The "
                                     "effects move and blur the boxes laid out straight, the blur bending with "
                                     "them"),
    },
    {
        .key       = "background_target",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(background_target),
        .def_value = {.i32 = BACKGROUND_LINE},
        .choices   = &background_target_choices,
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("letters each background box covers"),
    },
    {
        .key    = "background_padding",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(background_padding_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("space (left, top, right, bottom) in pixels between the letters and the edges "
                                 "of their background box, negative to shrink it"),
    },
    {
        .key    = "background_corner_radius",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(background_corner_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("corner radius of the background boxes in pixels, at most half their smaller "
                                 "side"),
    },
    {
        .key        = "effects",
        .type       = NGLI_PARAM_TYPE_NODELIST,
        .offset     = OFFSET(effects),
        .node_types = (const uint32_t[]){NGL_NODE_TEXT2DEFFECT, NGLI_NODE_NONE},
        .desc       = NGLI_DOCSTRING("animations of the characters, words and lines, each one moving the "
                                     "letters where the previous ones left them"),
    },
    {
        .key    = "translate",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(node2d.translate_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("translation in pixels"),
    },
    {
        .key    = "rotation",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(node2d.rotation_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("rotation angle in degrees"),
    },
    {
        .key       = "scale",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(node2d.scale_node),
        .def_value = {.vec={1.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("scale factors"),
    },
    {
        .key       = "anchor",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(node2d.anchor_node),
        .def_value = {.vec={NAN, NAN}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("anchor/pivot point in pixels (default: center of the bounds)"),
    },
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(node2d.opacity_node),
        .def_value = {.f32 = 1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("opacity of the text (0 for fully transparent, 1 for fully opaque)"),
    },
    {
        .key       = "visible",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(node2d.visible),
        .def_value = {.i32=1},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("whether the text is visible"),
    },
    {
        .key       = "blend_mode",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(node2d.blend_mode),
        .def_value = {.i32 = NGLI_BLEND_MODE_SRC_OVER},
        .choices   = &ngli_blend_mode_choices,
        .desc      = NGLI_DOCSTRING("define how this node is composited with the current framebuffer"),
    },
    {
        .key    = "clip_rect",
        .type   = NGLI_PARAM_TYPE_VEC4,
        .offset = OFFSET(clip_rect_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("clipping rectangle (x, y, width, height) in pixel coordinates "
                                 "(follows the node's transform); when width or height is 0 "
                                 "clipping is disabled. The clip edge is anti-aliased"),
    },
    {
        .key    = "clip_corner_radius",
        .type   = NGLI_PARAM_TYPE_VEC2,
        .offset = OFFSET(clip_corner_radius_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("corner radii (x, y) of clip_rect in pixels, for rounded clipping; "
                                 "(0, 0) gives sharp corners. Each radius is clamped to half the "
                                 "corresponding clip_rect side"),
    },
    {NULL},
};
#undef OFFSET

#if HAVE_TEXT_LIBRARIES

#define VERTEX_USAGE_FLAGS (NGPU_BUFFER_USAGE_TRANSFER_DST_BIT | NGPU_BUFFER_USAGE_VERTEX_BUFFER_BIT | \
                            NGPU_BUFFER_USAGE_DYNAMIC_BIT)

/* One quad per visible glyph */
struct glyph_instance {
    float rect[4];        /* glyph quad in em: x0, y0, x1, y1 */
    float origin[4];      /* x, y, em size in pixels, stroke half width in em */
    float fill_band[4];   /* slug glyph data */
    float stroke_band[4];
    int32_t fill_glyph[4];
    int32_t stroke_glyph[4];
    float part_matrix[4]; /* effects transform: position = matrix * position at rest + offset */
    float part_offset[4]; /* offset, opacity, unused */
    float part_clip[4];   /* effects clip window: x0, y0, x1, y1 */
    float part_feather[4]; /* widths of its soft edges: left, top, right, bottom */
    float path[4];        /* placement on the path: position = rotation (cos, sin) * position + offset */
    float image_rect[4];  /* color glyph image in the atlas: u0, v0, u1, v1, negative without */
    /* Scalars, read as one vec4 */
    float image_layer_offset; /* u distance between the layers of a color glyph of the foreground, 0 without */
    float part_paint_opacity[2]; /* effects fill and stroke opacities */
    float part_blur;      /* effects blur: standard deviation at rest, in pixels */
    uint32_t part_tints[4]; /* effects colors over the fill and stroke paints, premultiplied, as half floats */
};

NGLI_STATIC_ASSERT(offsetof(struct glyph_instance, part_blur) ==
                   offsetof(struct glyph_instance, image_layer_offset) + 3 * sizeof(float), "glyph_instance_scalars");

#define INSTANCE_ATTRIBUTE(attr_name, attr_type, attr_format, field) { \
    .name   = attr_name,                                               \
    .type   = attr_type,                                               \
    .format = attr_format,                                             \
    .offset = offsetof(struct glyph_instance, field),                  \
}

static const struct ngpu_pgcraft_attribute attributes[] = {
    INSTANCE_ATTRIBUTE("ngli_glyph_rect",         NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, rect),
    INSTANCE_ATTRIBUTE("ngli_glyph_origin",       NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, origin),
    INSTANCE_ATTRIBUTE("ngli_glyph_fill_band",    NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, fill_band),
    INSTANCE_ATTRIBUTE("ngli_glyph_stroke_band",  NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, stroke_band),
    INSTANCE_ATTRIBUTE("ngli_glyph_fill_glyph",   NGPU_TYPE_IVEC4, NGPU_FORMAT_R32G32B32A32_SINT,   fill_glyph),
    INSTANCE_ATTRIBUTE("ngli_glyph_stroke_glyph", NGPU_TYPE_IVEC4, NGPU_FORMAT_R32G32B32A32_SINT,   stroke_glyph),
    INSTANCE_ATTRIBUTE("ngli_glyph_part_matrix",  NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, part_matrix),
    INSTANCE_ATTRIBUTE("ngli_glyph_part_offset",  NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, part_offset),
    INSTANCE_ATTRIBUTE("ngli_glyph_part_clip",    NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, part_clip),
    INSTANCE_ATTRIBUTE("ngli_glyph_part_feather", NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, part_feather),
    INSTANCE_ATTRIBUTE("ngli_glyph_path",         NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, path),
    INSTANCE_ATTRIBUTE("ngli_glyph_image_rect",   NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, image_rect),
    INSTANCE_ATTRIBUTE("ngli_glyph_scalars",      NGPU_TYPE_VEC4,  NGPU_FORMAT_R32G32B32A32_SFLOAT, image_layer_offset),
    INSTANCE_ATTRIBUTE("ngli_glyph_part_tints",   NGPU_TYPE_UVEC4, NGPU_FORMAT_R32G32B32A32_UINT,   part_tints),
};

/* The glyph instances, interleaved in a single buffer */
static const struct ngpu_pgcraft_vertex_buffer_layout vertex_buffer_layouts[] = {
    {
        .attributes    = attributes,
        .nb_attributes = NGLI_ARRAY_SIZE(attributes),
        .stride        = sizeof(struct glyph_instance),
        .rate          = 1,
    },
};

static const struct ngpu_pgcraft_iovar varyings[] = {
    {.name = "ngli_v_em",           .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_hw",           .type = NGPU_TYPE_F32},
    {.name = "ngli_v_fill_band",    .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_stroke_band",  .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_fill_glyph",   .type = NGPU_TYPE_IVEC4},
    {.name = "ngli_v_stroke_glyph", .type = NGPU_TYPE_IVEC4},
    {.name = "ngli_v_part_pos",     .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_part_opacities", .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_part_clip",    .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_part_feather", .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_image_uv",     .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_image_rect",   .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_image_layer_offset", .type = NGPU_TYPE_F32},
    {.name = "ngli_v_part_fill",    .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_part_stroke",  .type = NGPU_TYPE_VEC4},
};

static const struct ngpu_pgcraft_texture textures[] = {
    {
        .name        = "curve_tex",
        .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
        .stage       = NGPU_PROGRAM_STAGE_FRAG,
        .precision   = NGPU_PRECISION_HIGH,
        .no_metadata = true,
    },
    {
        .name        = "band_tex",
        .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
        .stage       = NGPU_PROGRAM_STAGE_FRAG,
        .precision   = NGPU_PRECISION_HIGH,
        .no_metadata = true,
    },
    {
        .name        = "image_tex",
        .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
        .stage       = NGPU_PROGRAM_STAGE_FRAG,
        .no_metadata = true,
    },
};

/* One quad per background box */
struct background_instance {
    float rect[4];        /* x0, y0, x1, y1 at rest */
    float part_matrix[4]; /* effects transform: position = matrix * position at rest + offset */
    float part_offset[4]; /* offset, opacity, unused */
    float part_clip[4];   /* effects clip window: x0, y0, x1, y1 */
    float part_feather[4]; /* widths of its soft edges: left, top, right, bottom */
    float part_fill[4];   /* effects color over the paint, premultiplied */
    float part_blur;      /* effects blur: standard deviation at rest, in pixels */
};

#define BACKGROUND_ATTRIBUTE(attr_name, attr_type, attr_format, field) { \
    .name   = attr_name,                                               \
    .type   = attr_type,                                               \
    .format = attr_format,                                             \
    .offset = offsetof(struct background_instance, field),             \
}

static const struct ngpu_pgcraft_attribute background_attributes[] = {
    BACKGROUND_ATTRIBUTE("ngli_box_rect",         NGPU_TYPE_VEC4, NGPU_FORMAT_R32G32B32A32_SFLOAT, rect),
    BACKGROUND_ATTRIBUTE("ngli_box_part_matrix",  NGPU_TYPE_VEC4, NGPU_FORMAT_R32G32B32A32_SFLOAT, part_matrix),
    BACKGROUND_ATTRIBUTE("ngli_box_part_offset",  NGPU_TYPE_VEC4, NGPU_FORMAT_R32G32B32A32_SFLOAT, part_offset),
    BACKGROUND_ATTRIBUTE("ngli_box_part_clip",    NGPU_TYPE_VEC4, NGPU_FORMAT_R32G32B32A32_SFLOAT, part_clip),
    BACKGROUND_ATTRIBUTE("ngli_box_part_feather", NGPU_TYPE_VEC4, NGPU_FORMAT_R32G32B32A32_SFLOAT, part_feather),
    BACKGROUND_ATTRIBUTE("ngli_box_part_fill",    NGPU_TYPE_VEC4, NGPU_FORMAT_R32G32B32A32_SFLOAT, part_fill),
    BACKGROUND_ATTRIBUTE("ngli_box_part_blur",    NGPU_TYPE_F32,  NGPU_FORMAT_R32_SFLOAT,          part_blur),
};

/* The boxes, interleaved in a single buffer */
static const struct ngpu_pgcraft_vertex_buffer_layout background_vertex_buffer_layouts[] = {
    {
        .attributes    = background_attributes,
        .nb_attributes = NGLI_ARRAY_SIZE(background_attributes),
        .stride        = sizeof(struct background_instance),
        .rate          = 1,
    },
};

/* One vertex of the background boxes bent along a path, in triangle strips */
struct band_vertex {
    float pos[4];          /* local x, y, then x, y at rest */
    float part[4];         /* x, y moved by the effects in the text laid out straight, distance along the path, blur */
    float range[4];        /* distances of the ends of its contour, opacity, unused */
    float rect[4];         /* box at rest: x0, y0, x1, y1 */
    float part_clip[4];
    float part_feather[4];
    float part_fill[4];
};

#define BAND_ATTRIBUTE(attr_name, field) { \
    .name   = attr_name,                   \
    .type   = NGPU_TYPE_VEC4,              \
    .format = NGPU_FORMAT_R32G32B32A32_SFLOAT, \
    .offset = offsetof(struct band_vertex, field), \
}

static const struct ngpu_pgcraft_attribute band_attributes[] = {
    BAND_ATTRIBUTE("ngli_band_pos",          pos),
    BAND_ATTRIBUTE("ngli_band_part",         part),
    BAND_ATTRIBUTE("ngli_band_range",        range),
    BAND_ATTRIBUTE("ngli_band_rect",         rect),
    BAND_ATTRIBUTE("ngli_band_part_clip",    part_clip),
    BAND_ATTRIBUTE("ngli_band_part_feather", part_feather),
    BAND_ATTRIBUTE("ngli_band_part_fill",    part_fill),
};

static const struct ngpu_pgcraft_vertex_buffer_layout band_vertex_buffer_layouts[] = {
    {
        .attributes    = band_attributes,
        .nb_attributes = NGLI_ARRAY_SIZE(band_attributes),
        .stride        = sizeof(struct band_vertex),
        .rate          = 0,
    },
};

static const struct ngpu_pgcraft_iovar background_varyings[] = {
    {.name = "ngli_v_box_pos",      .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_box_rect",     .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_part_blur",    .type = NGPU_TYPE_F32},
    {.name = "ngli_v_part_pos",     .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_part_opacity", .type = NGPU_TYPE_F32},
    {.name = "ngli_v_part_clip",    .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_part_feather", .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_part_fill",    .type = NGPU_TYPE_VEC4},
    {.name = "ngli_v_path_distance", .type = NGPU_TYPE_F32},
    {.name = "ngli_v_path_range",   .type = NGPU_TYPE_VEC2},
};

struct text2d_background_frag_data {
    float corner_radius;
    float _pad[3];
};

static const struct ngpu_block_field background_frag_fields[] = {
    {.name = "ngli_corner_radius", .type = NGPU_TYPE_F32},
};

struct text2d_frag_data {
    int32_t fill_visible;
    int32_t has_stroke;
    int32_t stroke_alignment;
    int32_t supersample;
};

static const struct ngpu_block_field frag_fields[] = {
    {.name = "ngli_fill_visible",     .type = NGPU_TYPE_I32},
    {.name = "ngli_has_stroke",       .type = NGPU_TYPE_I32},
    {.name = "ngli_stroke_alignment", .type = NGPU_TYPE_I32},
    {.name = "ngli_supersample",      .type = NGPU_TYPE_I32},
};

/* A glyph of the atlas: its fill and stroke in the slug data, or its color image */
struct atlas_glyph {
    int32_t fill;   /* slug glyph index, -1 without outline */
    int32_t stroke; /* -1 without stroke */
    int32_t blur_fill;   /* boundary of the fill, blurred, -1 without */
    int32_t blur_stroke; /* boundary of the stroke, aligned, blurred, -1 without */
    float bounds[4]; /* em, fill and stroke reach */
    int32_t image;  /* a color glyph, in the image atlas */
    uint32_t image_texels[4];
    uint32_t image_layers;
};

/* The color image of a glyph, whatever its size and stroke */
struct color_glyph {
    int32_t image; /* 0 without */
    uint32_t texels[4];
    uint32_t nb_layers; /* 3 for a glyph painted with the foreground color */
    float bounds[4]; /* em */
    uint64_t layout_id; /* of the last layout drawing it */
};

NGLI_DECLARE_DARRAY_WITH_NAME(atlas_glyph_darray, struct atlas_glyph);
NGLI_DECLARE_DARRAY_WITH_NAME(color_glyph_darray, struct color_glyph);

/* The slug glyphs of a glyph instance, blurred */
struct blur_glyph {
    float fill_band[4];
    int32_t fill_glyph[4];
    float stroke_band[4];
    int32_t stroke_glyph[4];
};

NGLI_DECLARE_DARRAY_WITH_NAME(blur_glyph_darray, struct blur_glyph);
NGLI_DECLARE_DARRAY_WITH_NAME(u32_darray, uint32_t);
NGLI_DECLARE_DARRAY_WITH_NAME(glyph_instance_darray, struct glyph_instance);
NGLI_DECLARE_DARRAY_WITH_NAME(part_state_darray, struct text2d_part_state);
NGLI_DECLARE_DARRAY_WITH_NAME(box_darray, struct text2d_box);
NGLI_DECLARE_DARRAY_WITH_NAME(u64_darray, uint64_t);
NGLI_DECLARE_DARRAY_WITH_NAME(background_instance_darray, struct background_instance);

/*
 * Point of a glyph the path places: the middle of the advance of its character,
 * on its baseline, and the x of its line the path spacing scales the distances from
 */
struct path_ref {
    float pos[2];
    float anchor;
};

NGLI_DECLARE_DARRAY_WITH_NAME(path_ref_darray, struct path_ref);

/* Points on the path of the first and last characters of a background box, as their path_ref */
struct box_ref {
    float first;
    float last;
    float anchor;
};

/* Map of the x of a background box moved by the effects to its distance along the path */
struct box_band {
    float x;
    float distance;
    float spacing;
};

/* What the margins of the bands depend on, besides the boxes */
struct band_key {
    struct ngli_mat4 modelview;
    struct ngli_mat4 projection;
    struct ngpu_viewport viewport;
};

NGLI_DECLARE_DARRAY_WITH_NAME(box_ref_darray, struct box_ref);
NGLI_DECLARE_DARRAY_WITH_NAME(box_band_darray, struct box_band);
NGLI_DECLARE_DARRAY_WITH_NAME(band_vertex_darray, struct band_vertex);

struct text2d_priv {
    struct ngli_node2d_info node2d_info;
    const struct stroke2d_info *stroke;

    struct text2d_node_layout text_layout;
    float stroke_width;
    int has_blur; /* the effects can blur the glyphs */
    int built;
    float bounds[4]; /* glyph quads, without margin */

    struct path2d_measure path_measure;
    uint64_t path_version;
    int path_measured;
    int path_closed; /* the distances wrap around it */
    float path_spacing;
    struct path_ref_darray path_refs; /* of each layout glyph */
    float path_bounds[4]; /* glyph quads placed on the path, without margin */

    struct slug *slug;
    struct texture_resource *curve_texture;
    struct texture_resource *band_texture;
    struct image_atlas images; /* color glyphs, kept across the layouts */
    struct texture_resource *image_texture;
    struct hmap *color_index; /* font and glyph -> index + 1 in color_glyphs, NULL without images */
    struct color_glyph_darray color_glyphs;
    size_t nb_images; /* in the atlas */
    int images_full;
    int atlas_full_logged;
    uint64_t layout_id; /* of the glyphs in the atlases */
    struct image_atlas_packer layout_images; /* the images of the layout alone, packed */
    int layout_images_full; /* even alone in the atlas */
    uint32_t oversized_updates; /* in a row, the images of the layout in a quarter of the texture */
    struct hmap *glyph_index; /* glyph key -> index + 1 in atlas_glyphs */
    struct atlas_glyph_darray atlas_glyphs;
    struct u32_darray glyph_entries; /* atlas_glyphs index of each layout glyph */
    struct path2d path;
    struct path2d_quad_darray quads;
    struct path2d_stroke_element_darray stroke_elements;
    struct path2d_boundary regions;
    struct path2d_quad_darray boundary;

    struct glyph_instance_darray glyph_instances; /* at rest */
    struct blur_glyph_darray blur_glyphs;         /* of each glyph instance */
    struct u32_darray instance_glyphs;            /* layout glyph of each glyph instance */
    struct text2d_parts parts;
    struct part_state_darray part_states;
    struct part_state_darray glyph_states;        /* of each layout glyph */

    struct glyph_instance_darray instances; /* drawn */
    struct buffer_resource *instance_buffer;
    size_t instance_capacity;
    int instances_changed;

    struct box_darray boxes;          /* background, at rest */
    struct u64_darray box_keys;       /* letters each box covers */
    struct part_state_darray box_states;
    struct background_instance_darray background_instances; /* drawn */
    struct buffer_resource *background_buffer;
    size_t background_capacity;
    int background_changed;

    /* Background boxes along the path */
    struct text2d_band_path band_path;
    struct box_ref_darray box_refs;            /* of each box */
    struct box_band_darray box_bands;          /* of each background instance */
    struct text2d_band_vertex_darray band_strip;
    struct band_vertex_darray band_vertices;   /* drawn */
    struct background_instance_darray band_instances; /* the bands are built from */
    struct box_band_darray band_box_bands;
    struct band_key band_key;
    int bands_changed;                         /* the path or the layout */

    struct draw2d draw;
    struct draw2d background_draw;
};

static float get_f32(const struct ngl_node *node, const float *value)
{
    return *(const float *)ngli_node_get_data_ptr(node, value);
}

static int text2d_init(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct text2d_priv *s = node->priv_data;
    const struct text2d_opts *o = node->opts;

    ngli_draw2d_init(&s->draw);
    ngli_draw2d_init(&s->background_draw);
    ngli_path2d_init(&s->path);

    int ret = ngli_text2d_node_layout_init(&s->text_layout, &o->layout);
    if (ret < 0)
        return ret;
    s->stroke = o->stroke_node ? ngli_stroke2d_get_info(o->stroke_node) : NULL;

    s->slug = ngli_slug_create(ctx);
    s->curve_texture = ngli_texture_resource_create();
    s->band_texture = ngli_texture_resource_create();
    s->image_texture = ngli_texture_resource_create();
    ngli_image_atlas_init(&s->images, ctx);
    s->instance_buffer = ngli_buffer_resource_create();
    s->background_buffer = ngli_buffer_resource_create();
    s->glyph_index = ngli_hmap_try_create(NGLI_HMAP_TYPE_U64);
    if (!s->slug || !s->curve_texture || !s->band_texture || !s->image_texture || !s->instance_buffer ||
        !s->background_buffer || !s->glyph_index)
        return NGL_ERROR_MEMORY;
    ret = ngli_slug_init(s->slug);
    if (ret < 0)
        return ret;

    const struct draw2d_params params = {
        .label                    = "nopegl/text2d",
        .topology                 = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .vert_base                = text2d_vert,
        .frag_base                = text2d_frag,
        .frag_fields              = frag_fields,
        .nb_frag_fields           = NGLI_ARRAY_SIZE(frag_fields),
        .frag_data_size           = sizeof(struct text2d_frag_data),
        .textures                 = textures,
        .nb_textures              = NGLI_ARRAY_SIZE(textures),
        .varyings                 = varyings,
        .nb_varyings              = NGLI_ARRAY_SIZE(varyings),
        .vertex_buffer_layouts    = vertex_buffer_layouts,
        .nb_vertex_buffer_layouts = NGLI_ARRAY_SIZE(vertex_buffer_layouts),
        .image_layer              = 1,
        .paint_tint               = 1,
    };
    if ((ret = ngli_draw2d_craft(&s->draw, node, o->fill_node, o->stroke_node, &params)) < 0)
        return ret;

    if (!o->background_node)
        return 0;
    /* One quad instance per box, or the strips of the boxes bent along the path */
    const struct draw2d_params background_params = {
        .label                    = "nopegl/text2d-background",
        .topology                 = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP,
        .vert_base                = o->path_node ? text2d_background_path_vert : text2d_background_vert,
        .frag_base                = text2d_background_frag,
        .frag_fields              = background_frag_fields,
        .nb_frag_fields           = NGLI_ARRAY_SIZE(background_frag_fields),
        .frag_data_size           = sizeof(struct text2d_background_frag_data),
        .varyings                 = background_varyings,
        .nb_varyings              = NGLI_ARRAY_SIZE(background_varyings),
        .vertex_buffer_layouts    = o->path_node ? band_vertex_buffer_layouts : background_vertex_buffer_layouts,
        .nb_vertex_buffer_layouts = 1,
        .paint_tint               = 1,
    };
    return ngli_draw2d_craft(&s->background_draw, node, o->background_node, NULL, &background_params);
}

static int text2d_prepare(struct ngl_node *node, const struct ngpu_rendertarget_layout *layout)
{
    struct text2d_priv *s = node->priv_data;
    const struct text2d_opts *o = node->opts;

    int ret = ngli_draw2d_prepare(&s->draw, layout, o->node2d.blend_mode);
    if (ret < 0)
        return ret;
    if ((ret = ngli_draw2d_set_texture_resource(&s->draw, "curve_tex", s->curve_texture)) < 0 ||
        (ret = ngli_draw2d_set_texture_resource(&s->draw, "band_tex", s->band_texture)) < 0 ||
        (ret = ngli_draw2d_set_texture_resource(&s->draw, "image_tex", s->image_texture)) < 0)
        return ret;
    ret = ngli_draw2d_set_vertex_resource(&s->draw, attributes[0].name, s->instance_buffer);
    if (ret < 0)
        return ret;

    if (!o->background_node)
        return 0;
    if ((ret = ngli_draw2d_prepare(&s->background_draw, layout, o->node2d.blend_mode)) < 0)
        return ret;
    const char *name = o->path_node ? band_attributes[0].name : background_attributes[0].name;
    return ngli_draw2d_set_vertex_resource(&s->background_draw, name, s->background_buffer);
}

/* Stroke width in pixels, doubled for the inside and outside alignments which keep half of it */
static float get_stroke_width(const struct stroke2d_info *stroke)
{
    if (!stroke)
        return 0.f;
    const float width = ngli_stroke2d_get_width(stroke);
    return stroke->alignment == NGLI_STROKE2D_ALIGNMENT_CENTER ? width : 2.f * width;
}

static uint64_t glyph_key(uint32_t font_index, uint32_t glyph, uint32_t size_index)
{
    return (uint64_t)font_index << 56 | (uint64_t)size_index << 32 | glyph;
}

static uint32_t get_font_index(const struct text2d_priv *s, const struct text2d_font *font)
{
    const struct text2d_font_darray *fonts = &s->text_layout.fonts;
    for (size_t i = 0; i < fonts->count; i++)
        if (fonts->data[i] == font)
            return (uint32_t)i;
    ngli_assert(0);
    return 0;
}

/*
 * The blur integrates the outlines of the shapes (SlugBlur() in slug.glsl):
 * where the contours of the fill overlap, the boundary of their union
 */
static int add_blur_fill(struct text2d_priv *s, struct atlas_glyph *entry)
{
    ngli_path2d_boundary_clear(&s->regions);
    ngli_darray_clear(&s->boundary);
    int ret = ngli_path2d_boundary_add_region(&s->regions, s->quads.data, s->quads.count, 0);
    if (ret < 0)
        return ret;
    ret = ngli_path2d_boundary_get(&s->regions, NGLI_PATH2D_BOUNDARY_OP_UNION, &s->boundary);
    if (ret < 0)
        return ret;
    const size_t size = s->quads.count * sizeof(*s->quads.data);
    if (s->boundary.count == s->quads.count && !memcmp(s->boundary.data, s->quads.data, size)) {
        entry->blur_fill = entry->fill;
        return 0;
    }
    if (!s->boundary.count)
        return 0;
    entry->blur_fill = ngli_slug_add_curves(s->slug, s->boundary.data, s->boundary.count);
    if (entry->blur_fill < 0)
        return entry->blur_fill;
    return 0;
}

/* The boundary of the union of the stroke elements, within or outside the fill as the alignment wants */
static int add_blur_stroke(struct text2d_priv *s, float half_width, struct atlas_glyph *entry)
{
    ngli_path2d_boundary_clear(&s->regions);
    ngli_darray_clear(&s->boundary);
    int ret = ngli_path2d_stroke_add_regions(s->stroke_elements.data, s->stroke_elements.count, half_width,
                                             CURVE_TOLERANCE, &s->regions);
    if (ret < 0)
        return ret;
    enum path2d_boundary_op op = NGLI_PATH2D_BOUNDARY_OP_UNION;
    if (s->stroke->alignment != NGLI_STROKE2D_ALIGNMENT_CENTER) {
        ret = ngli_path2d_boundary_add_region(&s->regions, s->quads.data, s->quads.count, 1);
        if (ret < 0)
            return ret;
        op = s->stroke->alignment == NGLI_STROKE2D_ALIGNMENT_INSIDE ? NGLI_PATH2D_BOUNDARY_OP_INTERSECT
                                                                    : NGLI_PATH2D_BOUNDARY_OP_SUBTRACT;
    }
    ret = ngli_path2d_boundary_get(&s->regions, op, &s->boundary);
    if (ret < 0)
        return ret;
    if (!s->boundary.count)
        return 0;
    entry->blur_stroke = ngli_slug_add_curves(s->slug, s->boundary.data, s->boundary.count);
    if (entry->blur_stroke < 0)
        return entry->blur_stroke;
    return 0;
}

/* The fill and the stroke of the outline of a glyph, in the slug data */
static int add_outline(struct text2d_priv *s, const struct text2d_glyph *glyph, float stroke_width,
                       struct atlas_glyph *entry)
{
    ngli_path2d_clear(&s->path);
    int ret = ngli_text2d_font_get_glyph_path(glyph->font, glyph->id, &s->path);
    if (ret < 0 || !ngli_path2d_get_bounds(&s->path, entry->bounds))
        return ret;

    ngli_darray_clear(&s->quads);
    if ((ret = ngli_path2d_get_fill_quads(&s->path, CURVE_TOLERANCE, &s->quads)) < 0)
        return ret;
    if (s->quads.count && (entry->fill = ngli_slug_add_curves(s->slug, s->quads.data, s->quads.count)) < 0)
        return entry->fill;
    if (s->has_blur && s->quads.count) {
        ret = add_blur_fill(s, entry);
        if (ret < 0)
            return ret;
    }
    if (stroke_width <= 0.f)
        return 0;

    const struct stroke2d_info *stroke = s->stroke;
    const struct path2d_stroke_params params = {
        .width       = stroke_width / glyph->size,
        .cap         = stroke->cap,
        .join        = stroke->join,
        .miter_limit = ngli_stroke2d_get_miter_limit(stroke),
    };
    ngli_darray_clear(&s->stroke_elements);
    if ((ret = ngli_path2d_stroke(&s->path, &params, CURVE_TOLERANCE, &s->stroke_elements)) < 0)
        return ret;
    if (s->stroke_elements.count) {
        entry->stroke = ngli_slug_add_stroke(s->slug, s->stroke_elements.data, s->stroke_elements.count,
                                             params.width / 2.f);
        if (entry->stroke < 0)
            return entry->stroke;
        if (s->has_blur) {
            ret = add_blur_stroke(s, params.width / 2.f, entry);
            if (ret < 0)
                return ret;
        }
    }
    return 0;
}

/* Forget the color images */
static int clear_color_glyphs(struct text2d_priv *s)
{
    ngli_image_atlas_clear(&s->images);
    ngli_darray_clear(&s->color_glyphs);
    s->nb_images = 0;
    ngli_hmap_freep(&s->color_index);
    s->color_index = ngli_hmap_try_create(NGLI_HMAP_TYPE_U64);
    return s->color_index ? 0 : NGL_ERROR_MEMORY;
}

/* Free the color images and their atlas, the next build starting over */
static void reset_color_glyphs(struct ngl_node *node)
{
    struct text2d_priv *s = node->priv_data;
    ngli_image_atlas_reset(&s->images);
    ngli_image_atlas_init(&s->images, node->ctx);
    ngli_darray_clear(&s->color_glyphs);
    s->nb_images = 0;
    ngli_hmap_freep(&s->color_index);
}

/*
 * Updates before the texture of the color glyphs shrinks: the frames WebRender
 * keeps the unused images of its extra atlas textures under budget
 * (TextureCache::should_continue_evicting()). Skia waits 32 flushes
 * (kPlotRecentlyUsedCount) but re-adds its glyphs from memory, while the images
 * here are decoded again.
 */
#define COLOR_GLYPHS_SHRINK_UPDATES 400

/*
 * The texture of the color glyphs keeps the images of the previous layouts. It
 * starts over with the images of the layout alone when they fit in a quarter
 * of it for COLOR_GLYPHS_SHRINK_UPDATES updates in a row, like the Skia glyph
 * atlases empty and free their last page when at most a quarter of it was used
 * recently (GrDrawOpAtlas::compact()): it shrinks at most once per so many
 * updates, by at least 4.
 */
static void shrink_color_glyphs(struct ngl_node *node)
{
    struct text2d_priv *s = node->priv_data;
    const uint32_t height = ngli_image_atlas_packer_get_texture_height(&s->layout_images);
    const int oversized = !s->layout_images_full && height * 4 <= s->images.texture_height;
    s->oversized_updates = oversized ? s->oversized_updates + 1 : 0;
    if (s->oversized_updates < COLOR_GLYPHS_SHRINK_UPDATES)
        return;
    s->oversized_updates = 0;
    s->built = 0;
    reset_color_glyphs(node);
}

/*
 * The color image of a glyph of a color font, decoded into the image atlas the
 * first time. NGL_ERROR_LIMIT_EXCEEDED when the atlas is full, or when its
 * texture would have to grow and grow is false.
 */
static int get_color_glyph(struct text2d_priv *s, const struct text2d_glyph *glyph, int grow,
                           const struct color_glyph **dst)
{
    const uint64_t key = (uint64_t)get_font_index(s, glyph->font) << 32 | glyph->id;
    uintptr_t index = (uintptr_t)ngli_hmap_get_u64(s->color_index, key);
    if (!index) {
        struct text2d_bitmap bitmap;
        int ret = ngli_text2d_font_get_glyph_bitmap(glyph->font, glyph->id, &bitmap);
        if (ret < 0)
            return ret;
        struct color_glyph entry = {.image = bitmap.width > 0, .nb_layers = bitmap.nb_layers};
        if (entry.image) {
            memcpy(entry.bounds, bitmap.rect, sizeof(entry.bounds));
            ret = NGL_ERROR_LIMIT_EXCEEDED;
            if (grow || ngli_image_atlas_fits(&s->images, bitmap.width, bitmap.height, bitmap.nb_layers))
                ret = ngli_image_atlas_add(&s->images, bitmap.pixels, bitmap.width, bitmap.height, bitmap.nb_layers,
                                           entry.texels);
        }
        ngli_text2d_bitmap_reset(&bitmap);
        if (ret < 0)
            return ret;
        if (entry.image)
            s->nb_images++;
        if (ngli_darray_try_push(&s->color_glyphs, entry) < 0)
            return NGL_ERROR_MEMORY;
        index = s->color_glyphs.count;
        ret = ngli_hmap_try_set_u64(s->color_index, key, (void *)index);
        if (ret < 0)
            return ret;
    }
    struct color_glyph *entry = &s->color_glyphs.data[index - 1];
    if (entry->image && entry->layout_id != s->layout_id) {
        entry->layout_id = s->layout_id;
        const uint32_t *texels = entry->texels;
        int ret = ngli_image_atlas_packer_add(&s->layout_images, texels[2] - texels[0], texels[3] - texels[1],
                                              entry->nb_layers);
        if (ret < 0)
            s->layout_images_full = 1;
    }
    *dst = entry;
    return 0;
}

/* The image of a color glyph */
static int add_image(struct text2d_priv *s, const struct text2d_glyph *glyph, int grow, struct atlas_glyph *entry)
{
    if (!glyph->font->color)
        return 0;
    const struct color_glyph *color_glyph;
    int ret = get_color_glyph(s, glyph, grow, &color_glyph);
    if (ret == NGL_ERROR_LIMIT_EXCEEDED) {
        s->images_full = 1;
        return 0;
    }
    if (ret < 0 || !color_glyph->image)
        return ret;
    entry->image = 1;
    memcpy(entry->image_texels, color_glyph->texels, sizeof(entry->image_texels));
    entry->image_layers = color_glyph->nb_layers;
    memcpy(entry->bounds, color_glyph->bounds, sizeof(entry->bounds));
    return 0;
}

/*
 * Glyphs of the layout in the slug data: the fill in em, and the stroke whose
 * half width in em depends on the size, one per size. The color glyphs refer
 * to their images in the atlas.
 */
static int add_glyphs(struct text2d_priv *s, float stroke_width, int grow_images)
{
    const struct text2d_layout *layout = &s->text_layout.layout;
    int ret;

    ngli_slug_clear(s->slug);
    s->images_full = 0;
    s->layout_id++;
    s->layout_images = (struct image_atlas_packer){0};
    s->layout_images_full = 0;
    ngli_darray_clear(&s->atlas_glyphs);
    ngli_darray_clear(&s->glyph_entries);
    ngli_hmap_freep(&s->glyph_index);
    s->glyph_index = ngli_hmap_try_create(NGLI_HMAP_TYPE_U64);
    if (!s->glyph_index)
        return NGL_ERROR_MEMORY;

    /* Distinct sizes, for the stroke half width in em */
    float sizes[256];
    size_t nb_sizes = 0;

    for (size_t i = 0; i < layout->glyphs.count; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[i];
        size_t size_index = 0;
        if (stroke_width > 0.f) {
            while (size_index < nb_sizes && sizes[size_index] != glyph->size)
                size_index++;
            if (size_index == nb_sizes) {
                if (nb_sizes == NGLI_ARRAY_SIZE(sizes)) {
                    LOG(ERROR, "too many distinct font sizes in a Text2D");
                    return NGL_ERROR_LIMIT_EXCEEDED;
                }
                sizes[nb_sizes++] = glyph->size;
            }
        }
        const uint64_t key = glyph_key(get_font_index(s, glyph->font), glyph->id, (uint32_t)size_index);
        const uintptr_t index = (uintptr_t)ngli_hmap_get_u64(s->glyph_index, key);
        if (index) {
            if (ngli_darray_try_push(&s->glyph_entries, (uint32_t)(index - 1)) < 0)
                return NGL_ERROR_MEMORY;
            continue;
        }

        struct atlas_glyph entry = {.fill = -1, .stroke = -1, .blur_fill = -1, .blur_stroke = -1};
        ret = add_image(s, glyph, grow_images, &entry);
        if (ret < 0)
            return ret;
        /* The images of the previous layouts fill the atlas: the caller starts over without them */
        if (s->images_full && !grow_images)
            return 0;
        if (!entry.image) {
            ret = add_outline(s, glyph, stroke_width, &entry);
            if (ret < 0)
                return ret;
        }
        if (ngli_darray_try_push(&s->atlas_glyphs, entry) < 0 ||
            ngli_darray_try_push(&s->glyph_entries, (uint32_t)(s->atlas_glyphs.count - 1)) < 0)
            return NGL_ERROR_MEMORY;
        ret = ngli_hmap_try_set_u64(s->glyph_index, key, (void *)(uintptr_t)s->atlas_glyphs.count);
        if (ret < 0)
            return ret;
    }
    return 0;
}

/*
 * The glyphs of the layout in the atlases. The images of the color glyphs stay
 * in theirs for the next layouts while they fit in its texture: it only grows
 * for the images of a single layout.
 */
static int build_atlas(struct text2d_priv *s, float stroke_width)
{
    int ret;
    if (!s->color_index) {
        ret = clear_color_glyphs(s);
        if (ret < 0)
            return ret;
    }
    ret = add_glyphs(s, stroke_width, !s->nb_images);
    if (ret < 0)
        return ret;
    if (s->images_full) {
        /* Without the images of the previous layouts */
        ret = clear_color_glyphs(s);
        if (ret < 0)
            return ret;
        ret = add_glyphs(s, stroke_width, 1);
        if (ret < 0)
            return ret;
        if (s->images_full && !s->atlas_full_logged) {
            LOG(ERROR, "too many distinct color glyphs in a Text2D, some are not drawn");
            s->atlas_full_logged = 1;
        }
    }

    /* The textures are always bound, empty without glyph of their kind */
    if ((ret = ngli_image_atlas_finalize(&s->images)) < 0 ||
        (ret = ngli_slug_finalize(s->slug)) < 0)
        return ret;
    ngli_texture_resource_set(s->image_texture, ngli_image_atlas_get_texture(&s->images));
    ngli_texture_resource_set(s->curve_texture, ngli_slug_get_curve_texture(s->slug));
    ngli_texture_resource_set(s->band_texture, ngli_slug_get_band_texture(s->slug));

    /* Bounds of the strokes, known after the finalization */
    for (size_t i = 0; i < s->atlas_glyphs.count; i++) {
        struct atlas_glyph *entry = &s->atlas_glyphs.data[i];
        const int32_t strokes[] = {entry->stroke, entry->blur_stroke};
        for (size_t j = 0; j < NGLI_ARRAY_SIZE(strokes); j++) {
            if (strokes[j] < 0)
                continue;
            struct slug_glyph_data data;
            ngli_slug_get_glyph_data(s->slug, strokes[j], &data);
            entry->bounds[0] = NGLI_MIN(entry->bounds[0], data.em_bounds[0]);
            entry->bounds[1] = NGLI_MIN(entry->bounds[1], data.em_bounds[1]);
            entry->bounds[2] = NGLI_MAX(entry->bounds[2], data.em_bounds[2]);
            entry->bounds[3] = NGLI_MAX(entry->bounds[3], data.em_bounds[3]);
        }
    }
    return 0;
}

static void get_slug_glyph(const struct slug *slug, int32_t index, float *band, int32_t *glyph)
{
    struct slug_glyph_data data;
    ngli_slug_get_glyph_data(slug, index, &data);
    memcpy(band, data.band_transform, sizeof(data.band_transform));
    memcpy(glyph, data.glyph_loc, sizeof(data.glyph_loc));
    memcpy(glyph + 2, data.band_max, sizeof(data.band_max));
}

/* Smallest scale factor of a 2x2 matrix: its smallest singular value */
static float get_min_scale(const float *m)
{
    const float sum = m[0] * m[0] + m[1] * m[1] + m[2] * m[2] + m[3] * m[3];
    const float det = m[0] * m[3] - m[2] * m[1];
    const float disc = sqrtf(NGLI_MAX(sum * sum - 4.f * det * det, 0.f));
    /* |det| / sigma_max: sqrt((sum - disc) / 2) cancels out on the squashed matrices */
    const float sigma_max = sqrtf((sum + disc) * .5f);
    return sigma_max > 0.f ? fabsf(det) / sigma_max : 0.f;
}

/* Effects state of an instance, false when it hides the instance */
static int set_part_state(float *matrix, float *offset, float *clip, float *feather, float *blur,
                          const struct text2d_part_state *state)
{
    const float min_scale = get_min_scale(state->matrix);
    const float *c = state->clip;
    if (state->opacity <= 0.f || min_scale < 1e-6f || c[0] >= c[2] || c[1] >= c[3])
        return 0;
    memcpy(matrix, state->matrix, 4 * sizeof(*matrix));
    offset[0] = state->offset[0];
    offset[1] = state->offset[1];
    offset[2] = state->opacity;
    memcpy(clip, state->clip, 4 * sizeof(*clip));
    memcpy(feather, state->feather, 4 * sizeof(*feather));
    *blur = state->blur;
    return 1;
}

#define SET_PART_STATE(instance, state) \
    set_part_state((instance)->part_matrix, (instance)->part_offset, (instance)->part_clip, \
                   (instance)->part_feather, &(instance)->part_blur, (state))

/* Colors of the effects over the fill and stroke paints, as half floats the vertex shader unpacks */
static void pack_tints(uint32_t *dst, const float *fill, const float *stroke)
{
    dst[0] = ngli_pack_half2x16(fill[0], fill[1]);
    dst[1] = ngli_pack_half2x16(fill[2], fill[3]);
    dst[2] = ngli_pack_half2x16(stroke[0], stroke[1]);
    dst[3] = ngli_pack_half2x16(stroke[2], stroke[3]);
}

static int build_instances(struct text2d_priv *s, float stroke_width, const float *box)
{
    const struct text2d_layout *layout = &s->text_layout.layout;
    ngli_darray_clear(&s->glyph_instances);
    ngli_darray_clear(&s->blur_glyphs);
    ngli_darray_clear(&s->instance_glyphs);
    s->bounds[0] = s->bounds[1] = FLT_MAX;
    s->bounds[2] = s->bounds[3] = -FLT_MAX;

    for (size_t i = 0; i < layout->glyphs.count; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[i];
        const struct atlas_glyph *entry = &s->atlas_glyphs.data[s->glyph_entries.data[i]];
        if (entry->fill < 0 && !entry->image)
            continue;

        struct glyph_instance instance = {
            .rect         = {entry->bounds[0], entry->bounds[1], entry->bounds[2], entry->bounds[3]},
            .origin       = {box[0] + glyph->x + glyph->dx, box[1] + glyph->y, glyph->size, stroke_width / glyph->size / 2.f},
            .fill_glyph   = {0, 0, -1, -1}, /* no outline */
            .stroke_glyph = {0, 0, -1, -1}, /* no stroke */
            .path         = {1.f, 0.f, 0.f, 0.f}, /* in place */
            .image_rect   = {-1.f, -1.f, -1.f, -1.f},
        };
        if (entry->image) {
            ngli_image_atlas_get_uv(&s->images, entry->image_texels, instance.image_rect);
            if (entry->image_layers > 1)
                instance.image_layer_offset = ngli_image_atlas_get_layer_offset(&s->images, entry->image_texels);
        } else {
            get_slug_glyph(s->slug, entry->fill, instance.fill_band, instance.fill_glyph);
        }
        if (entry->stroke >= 0)
            get_slug_glyph(s->slug, entry->stroke, instance.stroke_band, instance.stroke_glyph);
        struct blur_glyph blur = {
            .fill_glyph   = {0, 0, -1, -1},
            .stroke_glyph = {0, 0, -1, -1},
        };
        if (entry->blur_fill >= 0)
            get_slug_glyph(s->slug, entry->blur_fill, blur.fill_band, blur.fill_glyph);
        if (entry->blur_stroke >= 0)
            get_slug_glyph(s->slug, entry->blur_stroke, blur.stroke_band, blur.stroke_glyph);
        struct text2d_part_state state;
        ngli_text2d_part_state_init(&state);
        SET_PART_STATE(&instance, &state);
        if (ngli_darray_try_push(&s->glyph_instances, instance) < 0 ||
            ngli_darray_try_push(&s->blur_glyphs, blur) < 0 ||
            ngli_darray_try_push(&s->instance_glyphs, (uint32_t)i) < 0)
            return NGL_ERROR_MEMORY;

        const float *o = instance.origin;
        s->bounds[0] = NGLI_MIN(s->bounds[0], o[0] + instance.rect[0] * o[2]);
        s->bounds[1] = NGLI_MIN(s->bounds[1], o[1] + instance.rect[1] * o[2]);
        s->bounds[2] = NGLI_MAX(s->bounds[2], o[0] + instance.rect[2] * o[2]);
        s->bounds[3] = NGLI_MAX(s->bounds[3], o[1] + instance.rect[3] * o[2]);
    }
    if (!s->glyph_instances.count)
        memset(s->bounds, 0, sizeof(s->bounds));
    return 0;
}

/* The x of a line its horizontal alignment holds, as the layout aligns it: justified lines hold their start */
static float get_line_anchor(const struct text2d_line *line, int32_t halign)
{
    enum text2d_align align = (enum text2d_align)halign;
    if (align == NGLI_TEXT2D_ALIGN_START || align == NGLI_TEXT2D_ALIGN_JUSTIFY)
        align = line->rtl ? NGLI_TEXT2D_ALIGN_RIGHT : NGLI_TEXT2D_ALIGN_LEFT;
    else if (align == NGLI_TEXT2D_ALIGN_END)
        align = line->rtl ? NGLI_TEXT2D_ALIGN_LEFT : NGLI_TEXT2D_ALIGN_RIGHT;
    switch (align) {
    case NGLI_TEXT2D_ALIGN_RIGHT:  return line->right;
    case NGLI_TEXT2D_ALIGN_CENTER: return (line->left + line->right) / 2.f;
    default:                       return line->left;
    }
}

/*
 * Points the path places the glyphs by: the glyphs of a character move
 * together, from the middle of its advance on the baseline of its line
 */
static int build_path_refs(struct text2d_priv *s, const float *box)
{
    const struct text2d_layout *layout = &s->text_layout.layout;
    ngli_darray_clear(&s->path_refs);
    if (ngli_darray_try_reserve(&s->path_refs, layout->glyphs.count) < 0)
        return NGL_ERROR_MEMORY;
    s->path_refs.count = layout->glyphs.count;

    size_t start = 0;
    while (start < layout->glyphs.count) {
        const struct text2d_glyph *first = &layout->glyphs.data[start];
        size_t end = start;
        float x0 = FLT_MAX, x1 = -FLT_MAX;
        for (; end < layout->glyphs.count; end++) {
            const struct text2d_glyph *glyph = &layout->glyphs.data[end];
            if (glyph->line != first->line || glyph->grapheme != first->grapheme)
                break;
            x0 = NGLI_MIN(x0, glyph->x);
            x1 = NGLI_MAX(x1, glyph->x + glyph->advance);
        }
        const struct text2d_line *line = &layout->lines.data[first->line];
        const struct path_ref ref = {
            .pos    = {box[0] + (x0 + x1) / 2.f, box[1] + line->baseline},
            .anchor = box[0] + get_line_anchor(line, s->text_layout.key.halign),
        };
        for (size_t i = start; i < end; i++)
            s->path_refs.data[i] = ref;
        start = end;
    }
    return 0;
}

/* Whether the distances wrap around the path: a single closed contour, as in SVG */
static int is_closed_path(const struct path2d_measure *measure)
{
    const struct path2d_contour *closed = NULL;
    for (size_t i = 0; i < measure->contours.count; i++) {
        const struct path2d_contour *contour = &measure->contours.data[i];
        if (!(contour->length > 0.0))
            continue;
        if (closed || !contour->closed)
            return 0;
        closed = contour;
    }
    return closed != NULL;
}

/* Whether a glyph of point ref at rest shows around a closed path: within one turn from the box x */
static int is_in_turn(const struct text2d_priv *s, const struct path_ref *ref)
{
    const double offset = (double)ref->pos[0] - s->text_layout.key.box[0];
    return offset >= 0.0 && fabs((double)s->path_spacing) * offset < s->path_measure.length;
}

/*
 * Placement on the path of a glyph whose point is ref at rest, moved to pos
 * by the effects: the rotation to the tangent at the distance along the path
 * of pos.x, scaled by the path spacing from the anchor of its line, and the
 * offset taking pos to the path point moved along the normal by pos.y from
 * the first baseline. Return false when the glyph is hidden.
 */
static int get_path_placement(const struct text2d_priv *s, const struct path_ref *ref, const float *pos,
                              float *dst)
{
    const struct path2d_measure *measure = &s->path_measure;
    const double length = measure->length;
    const double spacing = s->path_spacing;
    double distance = ref->anchor + spacing * ((double)pos[0] - ref->anchor);
    if (s->path_closed) {
        /* Wherever the effects move it */
        if (!is_in_turn(s, ref))
            return 0;
        /* Its distance within the turn: fmod is exact, whatever the distance */
        if (!isfinite(distance))
            return 0;
        distance = fmod(distance, length);
        if (distance < 0.0)
            distance += length;
    } else if (!(distance >= 0.0 && distance <= length)) {
        return 0;
    }

    double point[2], tangent[2];
    if (!ngli_path2d_measure_get_point(measure, distance, point, tangent))
        return 0;
    const double baseline = s->text_layout.key.box[1] + s->text_layout.layout.lines.data[0].baseline;
    dst[0] = (float)tangent[0];
    dst[1] = (float)tangent[1];
    dst[2] = (float)(point[0] - tangent[0] * pos[0] + tangent[1] * baseline);
    dst[3] = (float)(point[1] - tangent[1] * pos[0] - tangent[0] * baseline);
    return 1;
}

static void grow_bounds(float *bounds, const float *pos)
{
    bounds[0] = NGLI_MIN(bounds[0], pos[0]);
    bounds[1] = NGLI_MIN(bounds[1], pos[1]);
    bounds[2] = NGLI_MAX(bounds[2], pos[0]);
    bounds[3] = NGLI_MAX(bounds[3], pos[1]);
}

/* Grow bounds by the quad of a glyph instance, its margin in em included, as the vertex shader places it */
static void grow_glyph_bounds(float *bounds, const struct glyph_instance *instance, const float *em_margin)
{
    const float *origin = instance->origin;
    const float *m = instance->part_matrix;
    const float *offset = instance->part_offset;
    const float *path = instance->path;
    for (int j = 0; j < 4; j++) {
        const float em_x = j & 1 ? instance->rect[2] + em_margin[0] : instance->rect[0] - em_margin[0];
        const float em_y = j & 2 ? instance->rect[3] + em_margin[1] : instance->rect[1] - em_margin[1];
        const float x = origin[0] + em_x * origin[2];
        const float y = origin[1] + em_y * origin[2];
        const float px = m[0] * x + m[2] * y + offset[0];
        const float py = m[1] * x + m[3] * y + offset[1];
        const float fx = path[0] * px - path[1] * py + path[2];
        const float fy = path[1] * px + path[0] * py + path[3];
        bounds[0] = NGLI_MIN(bounds[0], fx);
        bounds[1] = NGLI_MIN(bounds[1], fy);
        bounds[2] = NGLI_MAX(bounds[2], fx);
        bounds[3] = NGLI_MAX(bounds[3], fy);
    }
}

/* Bounds of the glyph quads at rest placed on the path */
static void build_path_bounds(struct text2d_priv *s)
{
    float *b = s->path_bounds;
    b[0] = b[1] = FLT_MAX;
    b[2] = b[3] = -FLT_MAX;
    for (size_t i = 0; i < s->glyph_instances.count; i++) {
        struct glyph_instance instance = s->glyph_instances.data[i];
        const struct path_ref *ref = &s->path_refs.data[s->instance_glyphs.data[i]];
        if (get_path_placement(s, ref, ref->pos, instance.path))
            grow_glyph_bounds(b, &instance, (const float[]){0.f, 0.f});
    }
    if (b[0] > b[2])
        memset(b, 0, sizeof(s->path_bounds));
}

/* Key of the letters a background box covers */
static uint64_t get_box_key(int32_t target, const struct text2d_glyph *glyph)
{
    switch (target) {
    case BACKGROUND_WORD: return (uint64_t)glyph->line << 32 | glyph->word;
    case BACKGROUND_LINE: return glyph->line;
    default:              return 0;
    }
}

/*
 * Background boxes at rest: horizontally the letters of a word, or the line
 * contents, vertically the ascent and descent of their fonts, padded
 */
static int build_boxes(struct text2d_priv *s, const struct text2d_opts *o, const float *box)
{
    const struct text2d_layout *layout = &s->text_layout.layout;
    ngli_darray_clear(&s->boxes);
    ngli_darray_clear(&s->box_keys);
    ngli_darray_clear(&s->box_refs);
    for (size_t i = 0; i < layout->glyphs.count; i++) {
        const struct text2d_glyph *glyph = &layout->glyphs.data[i];
        if (glyph->space)
            continue;
        /* Around a closed path, the letters of the turn that shows */
        const struct path_ref *ref = o->path_node ? &s->path_refs.data[i] : NULL;
        if (ref && s->path_closed && !is_in_turn(s, ref))
            continue;
        const struct text2d_line *line = &layout->lines.data[glyph->line];
        const int words = o->background_target == BACKGROUND_WORD;
        const float rect[4] = {
            box[0] + (words ? glyph->x : line->left),
            box[1] + line->baseline - glyph->font->ascender * glyph->size,
            box[0] + (words ? glyph->x + glyph->advance : line->right),
            box[1] + line->baseline + glyph->font->descender * glyph->size,
        };

        /* The glyphs of a box mostly follow each other: it is searched from the last one */
        const uint64_t key = get_box_key(o->background_target, glyph);
        size_t index = s->boxes.count;
        while (index > 0 && s->box_keys.data[index - 1] != key)
            index--;
        if (!index) {
            const struct text2d_box new_box = {.rect = {rect[0], rect[1], rect[2], rect[3]}, .glyph = (uint32_t)i};
            if (ngli_darray_try_push(&s->boxes, new_box) < 0 || ngli_darray_try_push(&s->box_keys, key) < 0)
                return NGL_ERROR_MEMORY;
            if (ref) {
                const struct box_ref box_ref = {.first = ref->pos[0], .last = ref->pos[0], .anchor = ref->anchor};
                if (ngli_darray_try_push(&s->box_refs, box_ref) < 0)
                    return NGL_ERROR_MEMORY;
            }
            continue;
        }
        struct text2d_box *b = &s->boxes.data[index - 1];
        b->rect[0] = NGLI_MIN(b->rect[0], rect[0]);
        b->rect[1] = NGLI_MIN(b->rect[1], rect[1]);
        b->rect[2] = NGLI_MAX(b->rect[2], rect[2]);
        b->rect[3] = NGLI_MAX(b->rect[3], rect[3]);
        if (glyph->grapheme < layout->glyphs.data[b->glyph].grapheme)
            b->glyph = (uint32_t)i;
        if (ref) {
            struct box_ref *box_ref = &s->box_refs.data[index - 1];
            box_ref->first = NGLI_MIN(box_ref->first, ref->pos[0]);
            box_ref->last = NGLI_MAX(box_ref->last, ref->pos[0]);
        }
    }

    const float *padding = ngli_node_get_data_ptr(o->background_padding_node, o->background_padding);
    for (size_t i = 0; i < s->boxes.count; i++) {
        float *rect = s->boxes.data[i].rect;
        rect[0] -= padding[0];
        rect[1] -= padding[1];
        rect[2] += padding[2];
        rect[3] += padding[3];
    }
    return 0;
}

static int init_states(struct part_state_darray *states, size_t count)
{
    ngli_darray_clear(states);
    if (ngli_darray_try_reserve(states, count) < 0)
        return NGL_ERROR_MEMORY;
    for (size_t i = 0; i < count; i++)
        ngli_text2d_part_state_init(&states->data[i]);
    states->count = count;
    return 0;
}

/* Apply an effect at time t to the states of the glyphs or of the background boxes */
static int apply_effect(struct text2d_priv *s, struct ngl_node *effect, double t)
{
    const enum text2d_layer layer = ngli_text2deffect_get_layer(effect);
    if (layer == NGLI_TEXT2D_LAYER_BACKGROUND && !s->boxes.count)
        return 0;

    const struct text2d_node_layout *text_layout = &s->text_layout;
    int ret = ngli_text2deffect_get_parts(effect, &text_layout->layout, text_layout->key.box, &s->parts);
    if (ret < 0)
        return ret;
    if (layer == NGLI_TEXT2D_LAYER_BACKGROUND)
        ngli_text2d_parts_set_boxes(&s->parts, s->boxes.data, s->boxes.count);

    const size_t nb_parts = s->parts.parts.count;
    ngli_darray_clear(&s->part_states);
    if (ngli_darray_try_reserve(&s->part_states, nb_parts) < 0)
        return NGL_ERROR_MEMORY;
    for (size_t i = 0; i < nb_parts; i++) {
        ret = ngli_text2deffect_get_state(effect, &s->parts.parts.data[i], t, &s->part_states.data[i]);
        if (ret < 0)
            return ret;
    }
    s->part_states.count = nb_parts;

    const uint32_t *glyph_parts = s->parts.glyph_parts.data;
    if (layer == NGLI_TEXT2D_LAYER_GLYPHS) {
        for (size_t i = 0; i < text_layout->layout.glyphs.count; i++)
            if (glyph_parts[i] != NGLI_TEXT2D_NO_PART)
                ngli_text2d_part_state_apply(&s->glyph_states.data[i], &s->part_states.data[glyph_parts[i]]);
    } else {
        for (size_t i = 0; i < s->boxes.count; i++) {
            const uint32_t part = glyph_parts[s->boxes.data[i].glyph];
            if (part != NGLI_TEXT2D_NO_PART)
                ngli_text2d_part_state_apply(&s->box_states.data[i], &s->part_states.data[part]);
        }
    }
    return 0;
}

/*
 * Map of the x of a background box to its distance along the path: its first
 * and last characters where the path places them, its ends as far from them
 * as at rest whatever the spacing. False for a box of no length.
 */
static int get_box_band(const struct text2d_priv *s, const struct box_ref *ref, const float *rect,
                        struct box_band *dst)
{
    const double spacing = s->path_spacing;
    const double side = spacing < 0.0 ? -1.0 : 1.0;
    const double first = ref->anchor + spacing * ((double)ref->first - ref->anchor);
    const double last = ref->anchor + spacing * ((double)ref->last - ref->anchor);
    const double start = first - side * ((double)ref->first - rect[0]);
    const double end = last + side * ((double)rect[2] - ref->last);
    const double band_spacing = (end - start) / ((double)rect[2] - rect[0]);
    if (!(rect[2] > rect[0]) || band_spacing == 0.0 || !isfinite(band_spacing))
        return 0;
    *dst = (struct box_band){.x = rect[0], .distance = (float)start, .spacing = (float)band_spacing};
    return 1;
}

/*
 * Glyphs and background boxes to draw at time t: at rest moved by the
 * effects, without the ones they hide
 */
static int build_drawn_instances(struct ngl_node *node, double t)
{
    struct text2d_priv *s = node->priv_data;
    const struct text2d_opts *o = node->opts;
    int ret;

    const struct text2d_node_layout *text_layout = &s->text_layout;
    if (o->background_node && (ret = build_boxes(s, o, text_layout->key.box)) < 0)
        return ret;
    if ((ret = init_states(&s->glyph_states, text_layout->layout.glyphs.count)) < 0 ||
        (ret = init_states(&s->box_states, s->boxes.count)) < 0)
        return ret;
    for (size_t i = 0; i < o->effects.count; i++) {
        struct ngl_node *effect = o->effects.data[i];
        if (ngli_text2deffect_is_active(effect, t) && (ret = apply_effect(s, effect, t)) < 0)
            return ret;
    }

    ngli_darray_clear(&s->instances);
    for (size_t i = 0; i < s->glyph_instances.count; i++) {
        struct glyph_instance instance = s->glyph_instances.data[i];
        const uint32_t glyph = s->instance_glyphs.data[i];
        const struct text2d_part_state *state = &s->glyph_states.data[glyph];
        if (!SET_PART_STATE(&instance, state))
            continue;
        pack_tints(instance.part_tints, state->fill_color, state->stroke_color);
        instance.part_paint_opacity[0] = state->fill_opacity;
        instance.part_paint_opacity[1] = state->stroke_opacity;
        if (o->path_node) {
            /* Placed on the path by its point moved by the effects */
            const struct path_ref *ref = &s->path_refs.data[glyph];
            const float *m = state->matrix;
            const float pos[2] = {
                m[0] * ref->pos[0] + m[2] * ref->pos[1] + state->offset[0],
                m[1] * ref->pos[0] + m[3] * ref->pos[1] + state->offset[1],
            };
            if (!get_path_placement(s, ref, pos, instance.path))
                continue;
        }
        /* The blurred glyphs integrate the boundaries of their shapes */
        if (instance.part_blur > 0.f && s->has_blur) {
            const struct blur_glyph *blur = &s->blur_glyphs.data[i];
            memcpy(instance.fill_band, blur->fill_band, sizeof(instance.fill_band));
            memcpy(instance.fill_glyph, blur->fill_glyph, sizeof(instance.fill_glyph));
            memcpy(instance.stroke_band, blur->stroke_band, sizeof(instance.stroke_band));
            memcpy(instance.stroke_glyph, blur->stroke_glyph, sizeof(instance.stroke_glyph));
        } else {
            instance.part_blur = 0.f;
        }
        if (ngli_darray_try_push(&s->instances, instance) < 0)
            return NGL_ERROR_MEMORY;
    }
    s->instances_changed = 1;

    ngli_darray_clear(&s->background_instances);
    ngli_darray_clear(&s->box_bands);
    for (size_t i = 0; i < s->boxes.count; i++) {
        struct background_instance instance = {0};
        memcpy(instance.rect, s->boxes.data[i].rect, sizeof(instance.rect));
        /* The boxes only have a fill: its opacity is theirs */
        struct text2d_part_state state = s->box_states.data[i];
        state.opacity *= state.fill_opacity;
        if (!SET_PART_STATE(&instance, &state))
            continue;
        memcpy(instance.part_fill, state.fill_color, sizeof(instance.part_fill));
        if (o->path_node) {
            struct box_band band;
            if (!get_box_band(s, &s->box_refs.data[i], instance.rect, &band))
                continue;
            if (ngli_darray_try_push(&s->box_bands, band) < 0)
                return NGL_ERROR_MEMORY;
        }
        if (ngli_darray_try_push(&s->background_instances, instance) < 0)
            return NGL_ERROR_MEMORY;
    }
    /* Along the path, the bands built from them are uploaded */
    if (!o->path_node)
        s->background_changed = 1;
    return 0;
}

/*
 * The layout of the layout parameters, shared with TextPath2D
 */

int ngli_text2d_node_layout_init(struct text2d_node_layout *s, const struct text2d_layout_opts *o)
{
    memset(s, 0, sizeof(*s));
    ngli_text2d_layout_init(&s->layout);
    if (!o->font_faces.count) {
        LOG(ERROR, "a text requires at least one font face");
        return NGL_ERROR_INVALID_ARG;
    }
    for (size_t i = 0; i < o->font_faces.count; i++) {
        const struct text2d_font *font = ngli_fontface_get_font(o->font_faces.data[i]);
        if (ngli_darray_try_push(&s->fonts, font) < 0)
            return NGL_ERROR_MEMORY;
    }
    return 0;
}

/* Layout key without its animatable values */
static struct text2d_layout_key get_layout_key(const struct text2d_layout_opts *o)
{
    return (struct text2d_layout_key){
        .halign              = o->halign,
        .valign              = o->valign,
        .wrap                = o->wrap,
        .direction           = o->direction,
        .letter_spacing_mode = o->letter_spacing_mode,
        .max_lines           = NGLI_MAX(o->max_lines, 0),
        .ellipsis            = o->ellipsis,
    };
}

static int build_layout(struct text2d_node_layout *s, const struct text2d_layout_key *key, const char *text)
{
    s->built = 0;
    char *text_copy = ngli_strdup(text);
    if (!text_copy)
        return NGL_ERROR_MEMORY;
    ngli_freep(&s->text);
    s->text = text_copy;
    s->key = *key;

    const struct text2d_layout_params params = {
        .text  = s->text,
        .style = {
            .fonts          = s->fonts.data,
            .nb_fonts       = s->fonts.count,
            .size           = NGLI_MAX(key->font_size, 0.f),
            .letter_spacing = key->letter_spacing,
            .word_spacing   = key->word_spacing,
        },
        .box_width           = NGLI_MAX(key->box[2], 0.f),
        .box_height          = NGLI_MAX(key->box[3], 0.f),
        .align               = (enum text2d_align)key->halign,
        .valign              = (enum text2d_valign)key->valign,
        .direction           = (enum text2d_direction)key->direction,
        .wrap                = (enum text2d_wrap)key->wrap,
        .letter_spacing_mode = (enum text2d_letter_spacing_mode)key->letter_spacing_mode,
        .line_height         = key->line_height,
        .max_lines           = (size_t)key->max_lines,
        .ellipsis            = key->ellipsis,
    };
    int ret = ngli_text2d_layout_build(&s->layout, &params);
    if (ret < 0)
        return ret;
    s->built = 1;
    return 0;
}

int ngli_text2d_node_layout_update(struct text2d_node_layout *s, const struct text2d_layout_opts *o)
{
    struct text2d_layout_key key = get_layout_key(o);
    key.font_size      = get_f32(o->font_size_node, &o->font_size);
    key.line_height    = get_f32(o->line_height_node, &o->line_height);
    key.letter_spacing = get_f32(o->letter_spacing_node, &o->letter_spacing);
    key.word_spacing   = get_f32(o->word_spacing_node, &o->word_spacing);
    memcpy(key.box, ngli_node_get_data_ptr(o->box_node, o->box), sizeof(key.box));

    if (s->built && !memcmp(&key, &s->key, sizeof(key)) && !strcmp(s->text, o->text))
        return 0;
    int ret = build_layout(s, &key, o->text);
    if (ret < 0)
        return ret;
    return 1;
}

/* A parameter at time t: its value, or its animation evaluated */
static int get_value_at(struct ngl_node *anim, const char *name, const void *value, size_t size, double t, void *dst)
{
    if (!anim) {
        memcpy(dst, value, size);
        return 0;
    }
    int ret = ngl_anim_evaluate(anim, dst, t);
    if (ret < 0)
        LOG(ERROR, "%s must be a value or an animation to lay out the text", name);
    return ret;
}

int ngli_text2d_node_layout_init_at(struct text2d_node_layout *s, const struct text2d_layout_opts *o, double t)
{
    memset(s, 0, sizeof(*s));
    ngli_text2d_layout_init(&s->layout);
    if (!o->font_faces.count) {
        LOG(ERROR, "a text requires at least one font face");
        return NGL_ERROR_INVALID_ARG;
    }

    struct text2d_layout_key key = get_layout_key(o);
    int ret;
    if ((ret = get_value_at(o->font_size_node, "font_size", &o->font_size, sizeof(float), t, &key.font_size)) < 0 ||
        (ret = get_value_at(o->box_node, "box", o->box, sizeof(key.box), t, key.box)) < 0 ||
        (ret = get_value_at(o->line_height_node, "line_height", &o->line_height, sizeof(float), t,
                            &key.line_height)) < 0 ||
        (ret = get_value_at(o->letter_spacing_node, "letter_spacing", &o->letter_spacing, sizeof(float), t,
                            &key.letter_spacing)) < 0 ||
        (ret = get_value_at(o->word_spacing_node, "word_spacing", &o->word_spacing, sizeof(float), t,
                            &key.word_spacing)) < 0)
        return ret;

    const size_t nb_fonts = o->font_faces.count;
    s->loaded_fonts = ngli_calloc(nb_fonts, sizeof(*s->loaded_fonts));
    if (!s->loaded_fonts)
        return NGL_ERROR_MEMORY;
    s->nb_loaded_fonts = nb_fonts;
    for (size_t i = 0; i < nb_fonts; i++) {
        const struct fontface_opts *face = o->font_faces.data[i]->opts;
        ret = ngli_text2d_font_init(&s->loaded_fonts[i], face->path, face->index);
        if (ret < 0)
            return ret;
        if (ngli_darray_try_push(&s->fonts, &s->loaded_fonts[i]) < 0)
            return NGL_ERROR_MEMORY;
    }
    return build_layout(s, &key, o->text);
}

void ngli_text2d_node_layout_reset(struct text2d_node_layout *s)
{
    ngli_text2d_layout_reset(&s->layout);
    ngli_freep(&s->text);
    ngli_darray_reset(&s->fonts);
    for (size_t i = 0; i < s->nb_loaded_fonts; i++)
        ngli_text2d_font_reset(&s->loaded_fonts[i]);
    ngli_freep(&s->loaded_fonts);
    memset(s, 0, sizeof(*s));
}

static int text2d_update(struct ngl_node *node, double t)
{
    struct text2d_priv *s = node->priv_data;
    const struct text2d_opts *o = node->opts;

    if (s->built)
        shrink_color_glyphs(node);

    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;

    ret = ngli_text2d_node_layout_update(&s->text_layout, &o->layout);
    if (ret < 0)
        return ret;
    const int relayout = ret;
    const float stroke_width = get_stroke_width(s->stroke);
    const float *box = s->text_layout.key.box;
    int has_blur = 0;
    for (size_t i = 0; i < o->effects.count; i++) {
        const struct ngl_node *effect = o->effects.data[i];
        if (ngli_text2deffect_get_layer(effect) == NGLI_TEXT2D_LAYER_GLYPHS && ngli_text2deffect_has_blur(effect))
            has_blur = 1;
    }
    const int rebuild = relayout || !s->built || stroke_width != s->stroke_width || has_blur != s->has_blur;
    if (rebuild) {
        s->stroke_width = stroke_width;
        s->has_blur = has_blur;
        if ((ret = build_atlas(s, stroke_width)) < 0 ||
            (ret = build_instances(s, stroke_width, box)) < 0 ||
            (o->path_node && (ret = build_path_refs(s, box)) < 0))
            return ret;
        s->built = 1;
    }

    /* The path is measured once per version, the glyphs placed again on a new layout, path or spacing */
    int replace = rebuild;
    if (o->path_node) {
        const struct path2d_info *path = o->path_node->priv_data;
        if (!s->path_measured || s->path_version != path->version) {
            s->path_measured = 0;
            ngli_path2d_measure_reset(&s->path_measure);
            if ((ret = ngli_path2d_measure_init(&s->path_measure, &path->path)) < 0)
                return ret;
            s->path_closed = is_closed_path(&s->path_measure);
            if (o->background_node) {
                ret = ngli_text2d_band_path_init(&s->band_path, &s->path_measure, s->path_closed);
                if (ret < 0)
                    return ret;
            }
            s->path_version = path->version;
            s->path_measured = 1;
            replace = 1;
        }
        const float spacing = get_f32(o->path_spacing_node, &o->path_spacing);
        if (spacing != s->path_spacing) {
            s->path_spacing = spacing;
            replace = 1;
        }
        if (replace) {
            build_path_bounds(s);
            s->bands_changed = 1;
        }
    }

    /* The effects and the background padding animate */
    if ((replace || o->effects.count || o->background_node) && (ret = build_drawn_instances(node, t)) < 0)
        return ret;

    const float *bounds = o->path_node ? s->path_bounds : s->bounds;
    const float half_w = (bounds[2] - bounds[0]) / 2.f;
    const float half_h = (bounds[3] - bounds[1]) / 2.f;
    s->node2d_info.aabb = (struct aabb) {
        .center = {bounds[0] + half_w, bounds[1] + half_h, 0.f, 1.f},
        .extent = {half_w, half_h},
    };
    return 0;
}

static void compute_modelview(struct ngl_node *node, struct ngli_mat4 *modelview)
{
    struct ngli_mat4 trs_matrix;
    ngli_node2d_compute_trs(node, trs_matrix.m);
    ngli_mat4_mul(modelview->m, node->ctx->transform_2d_matrix.m, trs_matrix.m);
}

/*
 * Local units per pixel across the axes of an instance at rest, moved by its
 * effects matrix and rotated (cos, sin) onto the path
 */
static void get_rest_units_per_pixel(const struct ngl_ctx *ctx, const struct ngli_mat4 *modelview,
                                     const float *part_matrix, const float *rotation, float *dst)
{
    const float *m = part_matrix;
    const float c = rotation[0];
    const float sn = rotation[1];
    const struct ngli_mat4 placement = {{
        c * m[0] - sn * m[1], sn * m[0] + c * m[1], 0.f, 0.f,
        c * m[2] - sn * m[3], sn * m[2] + c * m[3], 0.f, 0.f,
        0.f, 0.f, 1.f, 0.f,
        0.f, 0.f, 0.f, 1.f,
    }};
    struct ngli_mat4 rest_modelview;
    ngli_mat4_mul(rest_modelview.m, modelview->m, placement.m);
    ngli_draw2d_get_units_per_pixel(ctx, &rest_modelview, dst);
}

/*
 * Margin of a glyph quad in em, as text2d.vert grows it: a pixel and the reach
 * of the blur of the fragment shader, which blurs the pixel with the glyph
 */
static void get_glyph_margin(const struct ngl_ctx *ctx, const struct ngli_mat4 *modelview,
                             const struct glyph_instance *instance, float *dst)
{
    float fringe[2];
    get_rest_units_per_pixel(ctx, modelview, instance->part_matrix, instance->path, fringe);
    const float blur = instance->part_blur;
    const float pixel_var = (fringe[0] * fringe[0] + fringe[1] * fringe[1]) / 24.f;
    const float sigma = blur > 0.f ? sqrtf(blur * blur + pixel_var) : 0.f;
    dst[0] = (fringe[0] + 3.f * sigma) / instance->origin[2];
    dst[1] = (fringe[1] + 3.f * sigma) / instance->origin[2];
}

/*
 * The background boxes bent along the path, grown by a pixel across their
 * axes at rest as the modelview shows them on the path, and the reach of
 * their blur
 */
static int build_bands(struct ngl_node *node, const struct ngli_mat4 *modelview)
{
    struct text2d_priv *s = node->priv_data;
    ngli_darray_clear(&s->band_strip);
    ngli_darray_clear(&s->band_vertices);
    if (!s->background_instances.count)
        return 0;

    const float baseline = s->text_layout.key.box[1] + s->text_layout.layout.lines.data[0].baseline;
    for (size_t i = 0; i < s->background_instances.count; i++) {
        const struct background_instance *instance = &s->background_instances.data[i];
        const struct box_band *band = &s->box_bands.data[i];
        const float *m = instance->part_matrix;
        const struct text2d_band_params params = {
            .rect     = {instance->rect[0], instance->rect[1], instance->rect[2], instance->rect[3]},
            .matrix   = {m[0], m[1], m[2], m[3]},
            .offset   = {instance->part_offset[0], instance->part_offset[1]},
            .blur     = instance->part_blur,
            .x        = band->x,
            .distance = band->distance,
            .spacing  = band->spacing,
            .baseline = baseline,
        };
        const size_t start = s->band_strip.count;
        int ring;
        int ret = ngli_text2d_band_append(&s->band_path, node->ctx, modelview, &params, &s->band_strip, &ring);
        if (ret < 0)
            return ret;
        if (ngli_darray_try_reserve(&s->band_vertices, s->band_strip.count) < 0)
            return NGL_ERROR_MEMORY;

        /* A ring has no ends */
        const float *rect = instance->rect;
        const float x0 = ring ? -NGLI_TEXT2D_UNBOUNDED : rect[0];
        const float x1 = ring ? NGLI_TEXT2D_UNBOUNDED : rect[2];
        for (size_t j = start; j < s->band_strip.count; j++) {
            const struct text2d_band_vertex *v = &s->band_strip.data[j];
            struct band_vertex vertex = {
                .pos   = {v->pos[0], v->pos[1], v->rest[0], v->rest[1]},
                .part  = {v->part[0], v->part[1], v->distance, instance->part_blur},
                .range = {v->range[0], v->range[1], instance->part_offset[2], 0.f},
                .rect  = {x0, rect[1], x1, rect[3]},
            };
            memcpy(vertex.part_clip, instance->part_clip, sizeof(vertex.part_clip));
            memcpy(vertex.part_feather, instance->part_feather, sizeof(vertex.part_feather));
            memcpy(vertex.part_fill, instance->part_fill, sizeof(vertex.part_fill));
            s->band_vertices.data[s->band_vertices.count++] = vertex;
        }
    }
    return 0;
}

/* Whether the bands are built from the background instances drawn */
static int is_band_source(const struct text2d_priv *s)
{
    const size_t count = s->background_instances.count;
    if (count != s->band_instances.count)
        return 0;
    if (!count)
        return 1;
    return !memcmp(s->band_instances.data, s->background_instances.data, count * sizeof(*s->band_instances.data)) &&
           !memcmp(s->band_box_bands.data, s->box_bands.data, count * sizeof(*s->band_box_bands.data));
}

static int set_band_source(struct text2d_priv *s)
{
    const size_t count = s->background_instances.count;
    ngli_darray_clear(&s->band_instances);
    ngli_darray_clear(&s->band_box_bands);
    if (!count)
        return 0;
    if (ngli_darray_try_reserve(&s->band_instances, count) < 0 ||
        ngli_darray_try_reserve(&s->band_box_bands, count) < 0)
        return NGL_ERROR_MEMORY;
    memcpy(s->band_instances.data, s->background_instances.data, count * sizeof(*s->band_instances.data));
    memcpy(s->band_box_bands.data, s->box_bands.data, count * sizeof(*s->band_box_bands.data));
    s->band_instances.count = count;
    s->band_box_bands.count = count;
    return 0;
}

/*
 * The bands for the modelview, built again when it, the boxes, the path, the
 * layout or the map to the framebuffer change
 */
static int update_bands(struct ngl_node *node, const struct ngli_mat4 *modelview)
{
    struct text2d_priv *s = node->priv_data;
    const struct ngl_ctx *ctx = node->ctx;
    struct band_key key;
    memset(&key, 0, sizeof(key));
    key.modelview = *modelview;
    key.projection = ctx->projection_2d_matrix;
    key.viewport = ctx->viewport;
    const int same_boxes = !s->bands_changed && is_band_source(s);
    if (same_boxes && !memcmp(&key, &s->band_key, sizeof(key)))
        return 0;

    s->background_changed = 1;
    int ret = build_bands(node, modelview);
    if (ret < 0) {
        ngli_darray_clear(&s->band_vertices);
        return ret;
    }
    ret = set_band_source(s);
    if (ret < 0) {
        ngli_darray_clear(&s->band_vertices);
        return ret;
    }
    s->band_key = key;
    s->bands_changed = 0;
    return 0;
}

/* Grow bounds by the quad of a background box, as text2d_background.vert grows and places it */
static void grow_box_bounds(float *bounds, const struct ngl_ctx *ctx, const struct ngli_mat4 *modelview,
                            const struct background_instance *instance)
{
    const float *m = instance->part_matrix;
    const float *offset = instance->part_offset;
    float box_margin[2];
    get_rest_units_per_pixel(ctx, modelview, m, (const float[]){1.f, 0.f}, box_margin);
    box_margin[0] += 3.f * instance->part_blur;
    box_margin[1] += 3.f * instance->part_blur;
    for (int j = 0; j < 4; j++) {
        const float x = j & 1 ? instance->rect[2] + box_margin[0] : instance->rect[0] - box_margin[0];
        const float y = j & 2 ? instance->rect[3] + box_margin[1] : instance->rect[1] - box_margin[1];
        const float pos[2] = {m[0] * x + m[2] * y + offset[0], m[1] * x + m[3] * y + offset[1]};
        grow_bounds(bounds, pos);
    }
}

static void text2d_pre_draw(struct ngl_node *node)
{
    struct text2d_priv *s = node->priv_data;
    const struct text2d_opts *o = node->opts;
    struct ngli_node2d_info *node2d_info = &s->node2d_info;

    if (!o->node2d.visible || (!s->instances.count && !s->background_instances.count)) {
        node2d_info->screen_aabb = NGLI_AABB_EMPTY;
        return;
    }

    ngli_node_pre_draw_children(node);

    struct ngli_mat4 modelview;
    compute_modelview(node, &modelview);
    node2d_info->transform_matrix = modelview;

    /* The drawn quads, as the vertex shaders place them, the reach of every blur included */
    float b[4] = {FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (size_t i = 0; i < s->instances.count; i++) {
        const struct glyph_instance *instance = &s->instances.data[i];
        float em_margin[2];
        get_glyph_margin(node->ctx, &modelview, instance, em_margin);
        grow_glyph_bounds(b, instance, em_margin);
    }
    if (o->path_node) {
        int ret = update_bands(node, &modelview);
        if (ret < 0)
            LOG(ERROR, "could not lay the background boxes of %s along the path (%d)", node->label, ret);
        for (size_t i = 0; i < s->band_vertices.count; i++)
            grow_bounds(b, s->band_vertices.data[i].pos);
    } else {
        for (size_t i = 0; i < s->background_instances.count; i++)
            grow_box_bounds(b, node->ctx, &modelview, &s->background_instances.data[i]);
    }
    if (b[0] > b[2]) {
        node2d_info->screen_aabb = NGLI_AABB_EMPTY;
        return;
    }
    const struct aabb aabb = {
        .center = {(b[0] + b[2]) / 2.f, (b[1] + b[3]) / 2.f, 0.f, 1.f},
        .extent = {(b[2] - b[0]) / 2.f, (b[3] - b[1]) / 2.f},
    };
    node2d_info->screen_aabb = ngli_aabb_apply_transform(&aabb, modelview.m);
}

/* Upload instances, growing their buffer as needed */
static int upload_instances(struct ngl_node *node, struct buffer_resource *resource, size_t *capacity,
                            const void *data, size_t count, size_t instance_size)
{
    struct ngpu_ctx *gpu_ctx = node->ctx->gpu_ctx;
    const size_t size = count * instance_size;
    if (count > *capacity) {
        struct ngpu_buffer *buffer = ngpu_buffer_create(gpu_ctx);
        if (!buffer)
            return NGL_ERROR_MEMORY;
        int ret = ngpu_buffer_init(buffer, size, VERTEX_USAGE_FLAGS);
        if (ret < 0) {
            ngpu_buffer_freep(&buffer);
            return ret;
        }
        ngli_buffer_resource_set(resource, buffer);
        ngpu_buffer_freep(&buffer);
        *capacity = count;
    }
    return ngpu_buffer_upload(ngli_buffer_resource_get(resource), data, 0, size);
}

static void text2d_draw(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct text2d_priv *s = node->priv_data;
    const struct text2d_opts *o = node->opts;

    if (!o->node2d.visible || (!s->instances.count && !s->background_instances.count))
        return;

    ngli_node_draw_children(node);

    struct ngli_mat4 modelview;
    compute_modelview(node, &modelview);

    int ret = 0;
    if (s->instances_changed && s->instances.count) {
        ret = upload_instances(node, s->instance_buffer, &s->instance_capacity, s->instances.data,
                               s->instances.count, sizeof(*s->instances.data));
        s->instances_changed = 0;
    }
    /* The quad of each box, or the vertices of the boxes bent along the path for this modelview */
    const void *background_data = s->background_instances.data;
    size_t nb_backgrounds = s->background_instances.count;
    size_t background_size = sizeof(*s->background_instances.data);
    if (o->path_node) {
        if (ret >= 0)
            ret = update_bands(node, &modelview);
        background_data = s->band_vertices.data;
        nb_backgrounds = s->band_vertices.count;
        background_size = sizeof(*s->band_vertices.data);
    }
    if (ret >= 0 && s->background_changed && nb_backgrounds) {
        ret = upload_instances(node, s->background_buffer, &s->background_capacity, background_data,
                               nb_backgrounds, background_size);
        s->background_changed = 0;
    }
    if (ret < 0) {
        LOG(ERROR, "could not upload the glyphs of %s (%d)", node->label, ret);
        return;
    }

    /* Nothing to draw through a degenerate map */
    float units_per_pixel[2];
    ngli_draw2d_get_units_per_pixel(ctx, &modelview, units_per_pixel);
    if (!(units_per_pixel[0] > 0.f))
        return;

    const struct stroke2d_info *stroke = s->stroke;
    const struct text2d_frag_data frag_data = {
        .fill_visible     = o->fill_node != NULL,
        .has_stroke       = s->stroke_width > 0.f,
        .stroke_alignment = stroke ? stroke->alignment : NGLI_STROKE2D_ALIGNMENT_CENTER,
        .supersample      = o->supersample,
    };

    /* Paints map onto paint_rect, the box, or the glyphs bounds */
    const float *paint_rect = ngli_node_get_data_ptr(o->paint_rect_node, o->paint_rect);
    const float *box = s->text_layout.key.box;
    float rect[4];
    if (paint_rect[2] != 0.f && paint_rect[3] != 0.f)
        memcpy(rect, paint_rect, sizeof(rect));
    else if (box[2] > 0.f && box[3] > 0.f)
        memcpy(rect, box, sizeof(rect));
    else
        memcpy(rect, (const float[]){s->bounds[0], s->bounds[1], s->bounds[2] - s->bounds[0],
                                     s->bounds[3] - s->bounds[1]}, sizeof(rect));
    if (rect[2] == 0.f)
        rect[2] = 1.f;
    if (rect[3] == 0.f)
        rect[3] = 1.f;

    const float *scale = ngli_node_get_data_ptr(o->node2d.scale_node, o->node2d.scale);
    const struct draw2d_state state = {
        .modelview_matrix   = &modelview,
        .paint_rect         = {rect[0], rect[1], rect[2], rect[3]},
        .node_scale         = {scale[0], scale[1]},
        .content            = {.zoom = 1.f},
        .opacity            = get_f32(o->node2d.opacity_node, &o->node2d.opacity),
        .clip_rect          = ngli_node_get_data_ptr(o->clip_rect_node, o->clip_rect),
        .clip_corner_radius = ngli_node_get_data_ptr(o->clip_corner_radius_node, o->clip_corner_radius),
    };
    if (nb_backgrounds) {
        const struct text2d_background_frag_data background_frag_data = {
            .corner_radius = get_f32(o->background_corner_radius_node, &o->background_corner_radius),
        };
        const uint32_t nb_vertices = o->path_node ? (uint32_t)nb_backgrounds : 4;
        const uint32_t nb_instances = o->path_node ? 1 : (uint32_t)nb_backgrounds;
        ret = ngli_draw2d_draw(&s->background_draw, &state, NULL, &background_frag_data, nb_vertices,
                               nb_instances);
    }
    if (ret >= 0 && s->instances.count)
        ret = ngli_draw2d_draw(&s->draw, &state, NULL, &frag_data, 4, (uint32_t)s->instances.count);
    if (ret < 0)
        LOG(ERROR, "could not draw %s (%d)", node->label, ret);
}

/* The GPU resources go away: the atlas and instances are rebuilt on the next update */
static void text2d_release(struct ngl_node *node)
{
    struct text2d_priv *s = node->priv_data;
    ngli_draw2d_release(&s->draw);
    ngli_draw2d_release(&s->background_draw);
    ngli_texture_resource_set(s->curve_texture, NULL);
    ngli_texture_resource_set(s->band_texture, NULL);
    ngli_texture_resource_set(s->image_texture, NULL);
    reset_color_glyphs(node);
    ngli_buffer_resource_set(s->instance_buffer, NULL);
    ngli_buffer_resource_set(s->background_buffer, NULL);
    s->instance_capacity = 0;
    s->background_capacity = 0;
    ngli_slug_release(s->slug);
    s->built = 0;
}

static void text2d_unprepare(struct ngl_node *node)
{
    struct text2d_priv *s = node->priv_data;
    ngli_draw2d_unprepare(&s->draw);
    ngli_draw2d_unprepare(&s->background_draw);
}

static void text2d_uninit(struct ngl_node *node)
{
    struct text2d_priv *s = node->priv_data;
    ngli_draw2d_reset(&s->draw);
    ngli_draw2d_reset(&s->background_draw);
    ngli_texture_resource_releasep(&s->curve_texture);
    ngli_texture_resource_releasep(&s->band_texture);
    ngli_texture_resource_releasep(&s->image_texture);
    ngli_image_atlas_reset(&s->images);
    ngli_buffer_resource_releasep(&s->instance_buffer);
    ngli_buffer_resource_releasep(&s->background_buffer);
    ngli_darray_reset(&s->boxes);
    ngli_darray_reset(&s->box_keys);
    ngli_darray_reset(&s->box_states);
    ngli_darray_reset(&s->background_instances);
    ngli_text2d_band_path_reset(&s->band_path);
    ngli_darray_reset(&s->box_refs);
    ngli_darray_reset(&s->box_bands);
    ngli_darray_reset(&s->band_strip);
    ngli_darray_reset(&s->band_vertices);
    ngli_darray_reset(&s->band_instances);
    ngli_darray_reset(&s->band_box_bands);
    ngli_slug_freep(&s->slug);
    ngli_hmap_freep(&s->glyph_index);
    ngli_darray_reset(&s->atlas_glyphs);
    ngli_hmap_freep(&s->color_index);
    ngli_darray_reset(&s->color_glyphs);
    ngli_darray_reset(&s->glyph_entries);
    ngli_darray_reset(&s->glyph_instances);
    ngli_darray_reset(&s->blur_glyphs);
    ngli_darray_reset(&s->instance_glyphs);
    ngli_text2d_parts_reset(&s->parts);
    ngli_darray_reset(&s->part_states);
    ngli_darray_reset(&s->glyph_states);
    ngli_darray_reset(&s->instances);
    ngli_darray_reset(&s->quads);
    ngli_darray_reset(&s->stroke_elements);
    ngli_path2d_boundary_reset(&s->regions);
    ngli_darray_reset(&s->boundary);
    ngli_path2d_reset(&s->path);
    ngli_path2d_measure_reset(&s->path_measure);
    ngli_darray_reset(&s->path_refs);
    ngli_text2d_node_layout_reset(&s->text_layout);
}

NGL_API int ngl_text2d_get_layout(struct ngl_node *node, double t, struct ngl_text2d_layout *dst)
{
    memset(dst, 0, sizeof(*dst));
    if (!node || node->cls->id != NGL_NODE_TEXT2D)
        return NGL_ERROR_INVALID_ARG;

    const struct text2d_opts *o = node->opts;
    struct text2d_node_layout text_layout;
    const struct text2d_layout *layout = &text_layout.layout;
    int ret = ngli_text2d_node_layout_init_at(&text_layout, &o->layout, t);
    if (ret < 0)
        goto end;
    ret = ngli_text2d_count_parts(layout, &dst->nb_chars, &dst->nb_words);
    if (ret < 0)
        goto end;

    dst->lines = ngli_calloc(layout->lines.count, sizeof(*dst->lines));
    if (layout->lines.count && !dst->lines) {
        ret = NGL_ERROR_MEMORY;
        goto end;
    }
    dst->nb_lines = layout->lines.count;
    const float *box = text_layout.key.box;
    for (size_t i = 0; i < layout->lines.count; i++) {
        const struct text2d_line *line = &layout->lines.data[i];
        dst->lines[i] = (struct ngl_text2d_line){
            .left       = box[0] + line->left,
            .right      = box[0] + line->right,
            .top        = box[1] + line->top,
            .baseline   = box[1] + line->baseline,
            .bottom     = box[1] + line->bottom,
            .text_start = line->text_start,
            .text_end   = line->text_end,
        };
    }
    dst->width = layout->width;
    dst->height = layout->height;
    const struct text2d_font *font = text_layout.fonts.data[0];
    const float size = NGLI_MAX(text_layout.key.font_size, 0.f);
    dst->cap_height = font->cap_height * size;
    dst->ascender = font->ascender * size;
    dst->descender = font->descender * size;

end:
    if (ret < 0)
        ngl_text2d_layout_reset(dst);
    ngli_text2d_node_layout_reset(&text_layout);
    return ret;
}

const struct node_class ngli_text2d_class = {
    .id            = NGL_NODE_TEXT2D,
    .category      = NGLI_NODE_CATEGORY_DRAW,
    .name          = "Text2D",
    .init          = text2d_init,
    .prepare       = text2d_prepare,
    .unprepare     = text2d_unprepare,
    .update        = text2d_update,
    .pre_draw      = text2d_pre_draw,
    .draw          = text2d_draw,
    .release       = text2d_release,
    .uninit        = text2d_uninit,
    .opts_size     = sizeof(struct text2d_opts),
    .priv_size     = sizeof(struct text2d_priv),
    .params        = text2d_params,
    .node2d_offset = offsetof(struct text2d_opts, node2d),
    .flags         = NGLI_NODE_FLAG_2D,
    .file          = __FILE__,
};

#else

static int text2d_init(struct ngl_node *node)
{
    LOG(ERROR, "nope.gl is not compiled with text libraries support");
    return NGL_ERROR_UNSUPPORTED;
}

NGL_API int ngl_text2d_get_layout(struct ngl_node *node, double t, struct ngl_text2d_layout *dst)
{
    memset(dst, 0, sizeof(*dst));
    LOG(ERROR, "nope.gl is not compiled with text libraries support");
    return NGL_ERROR_UNSUPPORTED;
}

const struct node_class ngli_text2d_class = {
    .id            = NGL_NODE_TEXT2D,
    .category      = NGLI_NODE_CATEGORY_DRAW,
    .name          = "Text2D",
    .init          = text2d_init,
    .opts_size     = sizeof(struct text2d_opts),
    .params        = text2d_params,
    .node2d_offset = offsetof(struct text2d_opts, node2d),
    .flags         = NGLI_NODE_FLAG_2D,
    .file          = __FILE__,
};

#endif

NGL_API void ngl_text2d_layout_reset(struct ngl_text2d_layout *layout)
{
    ngli_freep(&layout->lines);
    memset(layout, 0, sizeof(*layout));
}
