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

#include "draw2d.h"
#include "internal.h"
#include "log.h"
#include "node2d.h"
#include "node_block.h"
#include "node_paint.h"
#include "node_stroke2d.h"
#include "node_texture.h"
#include "node_uniform.h"
#include "pipeline.h"
#include "libnopeutil/bstr.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

#include "draw2d_frag.h"
#include "draw2d_vert.h"
#include "helper_misc_utils_glsl.h"
#include "helper_noise_glsl.h"
#include "helper_srgb_glsl.h"

/* ngli_color() and ngli_stroke() without paint: transparent */
static const char no_fill_glsl[] =
    "vec4 ngli_color(const ngl_FragmentInput frag) { return vec4(0.0); }\n";

static const char no_stroke_glsl[] =
    "vec4 ngli_stroke(const ngl_FragmentInput frag) { return vec4(0.0); }\n";

static const char *const paint_texture_names[PAINT_SHADER_ROLE_NB] = {
    [PAINT_SHADER_ROLE_FILL]   = "ngli_fill_tex",
    [PAINT_SHADER_ROLE_STROKE] = "ngli_stroke_tex",
};

NGLI_DECLARE_DARRAY_WITH_NAME(texture_darray, struct ngpu_pgcraft_texture);
NGLI_DECLARE_DARRAY_WITH_NAME(block_darray, struct ngpu_pgcraft_block);
NGLI_DECLARE_DARRAY_WITH_NAME(iovar_darray, struct ngpu_pgcraft_iovar);

struct uv_transform {
    float lin[4];
    float off[4];
};

#define UV_TRANSFORM_FIELDS(prefix) \
    {.name = prefix "_lin", .type = NGPU_TYPE_VEC4}, \
    {.name = prefix "_off", .type = NGPU_TYPE_VEC4}

/*
 * Affine map from the local space to the framebuffer pixels and its inverse,
 * the 2x2 matrices in column-major order
 */
struct window_map {
    float lin[4];
    float inv[4];
    float off[4]; /* translations of the map (xy) and of its inverse (zw) */
};

struct draw2d_vert_block {
    struct ngli_mat4 projection_matrix;
    struct ngli_mat4 modelview_matrix;
    struct window_map window;
    float paint_rect[4];
    struct uv_transform content_uv;
    struct uv_transform fill_uv;
    struct uv_transform stroke_uv;
    struct uv_transform fill_tex_uv;
    struct uv_transform stroke_tex_uv;
};

/* Scalars first: the block ends on vec4 arrays, at a 16-byte boundary */
struct draw2d_frag_block {
    float paint_size[2];
    float opacity;
    float fill_opacity;
    float stroke_opacity;
    int32_t fill_content_wrap;
    int32_t stroke_content_wrap;
    int32_t fill_premult;
    int32_t stroke_premult;
    int32_t nb_clips;
    float local_fwidth[2];
    struct uv_transform content_uv;
    struct uv_transform fill_uv;
    struct uv_transform stroke_uv;
    struct ngli_vec4 clip_inv[NGLI_MAX_CLIPS_2D];
    struct ngli_vec4 clip_rect[NGLI_MAX_CLIPS_2D];
    struct ngli_vec4 clip_radius[NGLI_MAX_CLIPS_2D];
};

static const struct ngpu_block_field vert_fields[] = {
    {.name = "ngli_projection_matrix", .type = NGPU_TYPE_MAT4},
    {.name = "ngli_modelview_matrix",  .type = NGPU_TYPE_MAT4},
    {.name = "ngli_window_lin",        .type = NGPU_TYPE_VEC4},
    {.name = "ngli_window_inv",        .type = NGPU_TYPE_VEC4},
    {.name = "ngli_window_off",        .type = NGPU_TYPE_VEC4},
    {.name = "ngli_paint_rect",        .type = NGPU_TYPE_VEC4},
    /* Unnamed block members need distinct names across stages on GLES. */
    UV_TRANSFORM_FIELDS("ngli_vert_content_uv"),
    UV_TRANSFORM_FIELDS("ngli_vert_fill_uv"),
    UV_TRANSFORM_FIELDS("ngli_vert_stroke_uv"),
    UV_TRANSFORM_FIELDS("ngli_vert_fill_tex_uv"),
    UV_TRANSFORM_FIELDS("ngli_vert_stroke_tex_uv"),
};

static const struct ngpu_block_field frag_fields[] = {
    {.name = "ngli_paint_size",          .type = NGPU_TYPE_VEC2},
    {.name = "ngli_opacity",             .type = NGPU_TYPE_F32},
    {.name = "ngli_fill_opacity",        .type = NGPU_TYPE_F32},
    {.name = "ngli_stroke_opacity",      .type = NGPU_TYPE_F32},
    {.name = "ngli_fill_content_wrap",   .type = NGPU_TYPE_I32},
    {.name = "ngli_stroke_content_wrap", .type = NGPU_TYPE_I32},
    {.name = "ngli_fill_premult",        .type = NGPU_TYPE_I32},
    {.name = "ngli_stroke_premult",      .type = NGPU_TYPE_I32},
    {.name = "ngli_nb_clips",            .type = NGPU_TYPE_I32},
    {.name = "ngli_local_fwidth",        .type = NGPU_TYPE_VEC2},
    UV_TRANSFORM_FIELDS("ngli_content_uv"),
    UV_TRANSFORM_FIELDS("ngli_fill_uv"),
    UV_TRANSFORM_FIELDS("ngli_stroke_uv"),
    {.name = "ngli_clip_inv",            .type = NGPU_TYPE_VEC4, .count = NGLI_MAX_CLIPS_2D},
    {.name = "ngli_clip_rect",           .type = NGPU_TYPE_VEC4, .count = NGLI_MAX_CLIPS_2D},
    {.name = "ngli_clip_radius",         .type = NGPU_TYPE_VEC4, .count = NGLI_MAX_CLIPS_2D},
};

static const struct ngpu_pgcraft_iovar common_varyings[] = {
    {.name = "ngli_v_rect_uv",       .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_clip_pos",      .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_content_uv",    .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_fill_tex_uv",   .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_stroke_tex_uv", .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_fill_uv",       .type = NGPU_TYPE_VEC2},
    {.name = "ngli_v_stroke_uv",     .type = NGPU_TYPE_VEC2},
};

void ngli_draw2d_init(struct draw2d *s)
{
    memset(s, 0, sizeof(*s));
    ngli_shader2d_init(&s->shader);
    s->vert_block_index = -1;
    s->frag_block_index = -1;
    s->user_block_index = -1;
}

static bool is_2d_texture(const struct ngl_node *node)
{
    const enum ngpu_pgcraft_texture_type type = ngli_node_texture_get_pgcraft_texture_type(node);
    return type == NGPU_PGCRAFT_TEXTURE_TYPE_2D || type == NGPU_PGCRAFT_TEXTURE_TYPE_VIDEO;
}

static void get_texture_uv_transform(const struct paint_info *paint, float *dst)
{
    const struct ngl_node *texture = paint ? paint->texture : NULL;
    const struct ngli_image *image = NULL;
    if (texture) {
        const struct texture_info *info = ngli_node_texture_get_texture_info(texture);
        image = ngli_image_resource_get(info->resource);
    }
    ngli_image_get_coordinates_scale_offset(image, dst, dst + 2);
}

/*
 * Scale of the paint UV fitting or filling the paint texture into the paint
 * rectangle, whose aspect ratio includes the node scale.
 */
static void compute_texture_uv_scale(const struct paint_info *paint, const float *rect,
                                     const float *node_scale, bool orientation_is_transposed,
                                     float *uv_scale)
{
    uv_scale[0] = 1.f;
    uv_scale[1] = 1.f;

    if (!paint)
        return;

    const struct paint_base_opts *opts = paint->opts;
    const struct ngl_node *texture = paint->texture;
    if (opts->scaling == PAINT_SCALING_NONE || !texture)
        return;

    const struct texture_info *texture_info = ngli_node_texture_get_texture_info(texture);
    const struct ngli_image_params *image_params = ngli_image_get_params(texture_info->image);
    const float tex_w = orientation_is_transposed ? (float)image_params->height : (float)image_params->width;
    const float tex_h = orientation_is_transposed ? (float)image_params->width  : (float)image_params->height;
    const float scaled_w = rect[2] * node_scale[0];
    const float scaled_h = rect[3] * node_scale[1];
    if (tex_w <= 0.f || tex_h <= 0.f || scaled_w <= 0.f || scaled_h <= 0.f)
        return;

    const float ratio = (scaled_w / scaled_h) / (tex_w / tex_h);
    if (opts->scaling == PAINT_SCALING_FIT) {
        uv_scale[0] = ratio > 1.f ? ratio : 1.f;
        uv_scale[1] = ratio < 1.f ? 1.f / ratio : 1.f;
    } else {
        uv_scale[0] = ratio < 1.f ? ratio : 1.f;
        uv_scale[1] = ratio > 1.f ? 1.f / ratio : 1.f;
    }
}

static struct uv_transform compute_uv_transform(const float *cos_sin, const float *scale,
                                                float zoom, const float *translate)
{
    const float co = cos_sin[0], so = cos_sin[1];
    const float dx = scale[0] / zoom, dy = scale[1] / zoom;
    const float ox = translate[0] - 0.5f * dx;
    const float oy = translate[1] - 0.5f * dy;
    return (struct uv_transform) {
        .lin = {co * dx, so * dx, -so * dy, co * dy},
        .off = {co * ox - so * oy + 0.5f, so * ox + co * oy + 0.5f},
    };
}

static struct uv_transform apply_texture_uv_transform(struct uv_transform map, const float *uv_transform)
{
    for (size_t i = 0; i < 2; i++) {
        map.lin[i] *= uv_transform[i];
        map.lin[2 + i] *= uv_transform[i];
        map.off[i] = map.off[i] * uv_transform[i] + uv_transform[2 + i];
    }
    return map;
}

/*
 * Viewport * projection * modelview on the z = 0 plane: affine, the 2D
 * projection being orthographic and the 2D transforms affine. The inverse of a
 * degenerate map is zero: the nodes draw nothing through it.
 */
static struct window_map compute_window_map(const struct ngli_mat4 *projection, const struct ngli_mat4 *modelview,
                                            const struct ngpu_viewport *viewport)
{
    const float *p = projection->m;
    const float *m = modelview->m;

    /* Rows x and y of projection * modelview, on the columns x, y and w */
    static const size_t columns[] = {0, 1, 3};
    double pm[2][3];
    for (size_t row = 0; row < 2; row++) {
        for (size_t col = 0; col < 3; col++) {
            const float *column = m + columns[col] * 4;
            pm[row][col] = (double)p[row] * column[0] + (double)p[4 + row] * column[1] +
                           (double)p[8 + row] * column[2] + (double)p[12 + row] * column[3];
        }
    }

    const double sx = viewport->width * .5;
    const double sy = viewport->height * .5;
    const double l00 = sx * pm[0][0], l01 = sx * pm[0][1];
    const double l10 = sy * pm[1][0], l11 = sy * pm[1][1];
    const double ox = viewport->x + sx * (pm[0][2] + 1.);
    const double oy = viewport->y + sy * (pm[1][2] + 1.);
    struct window_map map = {
        .lin = {(float)l00, (float)l10, (float)l01, (float)l11},
        .off = {(float)ox, (float)oy},
    };

    const double det = l00 * l11 - l01 * l10;
    if (det == 0. || !isfinite(det))
        return map;
    const double i00 = l11 / det, i01 = -l01 / det;
    const double i10 = -l10 / det, i11 = l00 / det;
    map.inv[0] = (float)i00;
    map.inv[1] = (float)i10;
    map.inv[2] = (float)i01;
    map.inv[3] = (float)i11;
    map.off[2] = (float)-(i00 * ox + i01 * oy);
    map.off[3] = (float)-(i10 * ox + i11 * oy);
    return map;
}

static void write_fragment_input(struct bstr *b, const char *role)
{
    const bool fill = !strcmp(role, "fill");
    const char *content_uv = fill ? "ngli_v_content_uv" : "ngli_v_rect_uv";
    const char *content_lin = fill ? "ngli_content_uv_lin" : "vec4(1.0, 0.0, 0.0, 1.0)";
    const char *content_off = fill ? "ngli_content_uv_off.xy" : "vec2(0.0)";
    ngli_bstr_printf(b, "ngl_FragmentInput ngli_%s_fragment_input() {\n", role);
    ngli_bstr_print(b,  "    ngl_FragmentInput frag;\n"
                        "    frag.rect_uv = ngli_v_rect_uv;\n"
                        "    frag.rect_size = ngli_paint_size;\n"
                        "    frag.canvas_px = ngli_v_clip_pos;\n");
    ngli_bstr_printf(b, "    frag.content_uv = %s;\n", content_uv);
    ngli_bstr_printf(b, "    frag._uv = ngli_v_%s_uv;\n"
                        "    frag._coord = ngli_v_%s_tex_uv;\n"
                        "    frag._lin = ngli_%s_uv_lin;\n"
                        "    frag._off = ngli_%s_uv_off.xy;\n", role, role, role, role);
    ngli_bstr_printf(b, "    frag._content_lin = %s;\n"
                        "    frag._content_off = %s;\n", content_lin, content_off);
    ngli_bstr_print(b, "    return frag;\n}\n");
}

static int write_fragment_shader(struct draw2d *s, const struct draw2d_params *params)
{
    const struct paint_info *fill_paint = s->fill_paint;
    const struct paint_info *stroke_paint = s->stroke_paint;

    struct bstr *b = ngli_bstr_create();
    if (!b)
        return NGL_ERROR_MEMORY;

    ngli_shader2d_write_header(&s->shader, b);
    write_fragment_input(b, "fill");
    write_fragment_input(b, "stroke");
    if (fill_paint && fill_paint->texture)
        ngli_shader2d_write_texture_helpers(b, paint_texture_names[PAINT_SHADER_ROLE_FILL]);
    if (stroke_paint && stroke_paint->texture)
        ngli_shader2d_write_texture_helpers(b, paint_texture_names[PAINT_SHADER_ROLE_STROKE]);
    const uint32_t helper_flags = (fill_paint ? fill_paint->helper_flags : 0) |
                                  (stroke_paint ? stroke_paint->helper_flags : 0);
    if (helper_flags & PAINT_HELPER_MISC_UTILS) ngli_bstr_print(b, helper_misc_utils_glsl);
    if (helper_flags & PAINT_HELPER_NOISE)      ngli_bstr_print(b, helper_noise_glsl);
    if (helper_flags & PAINT_HELPER_SRGB)       ngli_bstr_print(b, helper_srgb_glsl);

    const size_t nb_outputs = fill_paint ? fill_paint->color_output_count : 0;
    int ret = 0;
    if (fill_paint)
        ret = ngli_paint_glsl_write(b, fill_paint, PAINT_SHADER_ROLE_FILL, nb_outputs ? "ngli_colors" : "ngli_color");
    else
        ngli_bstr_print(b, no_fill_glsl);
    if (ret >= 0 && nb_outputs) {
        ngli_bstr_print(b, "void main() { ngli_colors(ngli_fill_fragment_input()); }\n");
    } else if (ret >= 0) {
        if (stroke_paint && fill_paint && fill_paint->custom && stroke_paint->custom &&
            fill_paint->texture == stroke_paint->texture &&
            !strcmp(fill_paint->glsl, stroke_paint->glsl)) {
            ngli_bstr_print(b, "vec4 ngli_stroke(const ngl_FragmentInput frag) { return ngli_color(frag); }\n");
        } else if (stroke_paint) {
            ret = ngli_paint_glsl_write(b, stroke_paint, PAINT_SHADER_ROLE_STROKE, "ngli_stroke");
        } else {
            ngli_bstr_print(b, no_stroke_glsl);
        }
        if (params->image_layer)
            ngli_bstr_print(b, "#define NGLI_IMAGE_LAYER\nvec4 ngli_image();\n");
        if (params->paint_tint)
            ngli_bstr_print(b, "#define NGLI_PAINT_TINT\nvec4 ngli_fill_tint();\nvec4 ngli_stroke_tint();\n"
                               "vec2 ngli_paint_opacities();\n");
        ngli_bstr_print(b, draw2d_frag);
        ngli_bstr_print(b, params->frag_base);
    }
    if (ret >= 0)
        ret = ngli_bstr_check(b);
    if (ret >= 0) {
        s->frag_shader = ngli_bstr_strdup(b);
        if (!s->frag_shader)
            ret = NGL_ERROR_MEMORY;
    }
    ngli_bstr_freep(&b);
    return ret;
}

/* A resource of the stroke paint also bound by the fill paint, declared by the fill */
static int is_fill_resource(const struct draw2d *s, const char *name)
{
    return s->fill_paint && ngli_paint_get_custom_resource(s->fill_paint, name);
}

static int push_uniform(struct draw2d *s, const char *name, enum ngpu_type type, size_t count,
                        const uint8_t *data, const struct ngl_node *node)
{
    const int field_index = ngpu_block_desc_add_field(&s->user_block_desc, name, type, count);
    if (field_index < 0)
        return field_index;
    const struct draw2d_uniform uniform = {.field_index = field_index, .data = data, .node = node};
    if (ngli_darray_try_push(&s->uniforms, uniform) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

/*
 * Prebuilt and CustomPaint uniforms of a paint go into the user block. A
 * resource both paints bind is declared once, by the fill.
 */
static int add_paint_uniforms(struct draw2d *s, const struct paint_info *paint, enum paint_shader_role role)
{
    for (size_t i = 0; i < paint->uniforms.count; i++) {
        const struct paint_uniform_def *def = &paint->uniforms.data[i];
        char name[NGPU_ID_LEN];
        ngli_paint_get_builtin_resource_name(name, sizeof(name), role, def->name);
        int ret = push_uniform(s, name, def->type, def->count, def->data, NULL);
        if (ret < 0)
            return ret;
    }
    for (size_t i = 0; i < paint->custom_uniforms.count; i++) {
        const struct paint_custom_uniform_def *def = &paint->custom_uniforms.data[i];
        if (role == PAINT_SHADER_ROLE_STROKE && is_fill_resource(s, def->name))
            continue;
        int ret = push_uniform(s, def->name, def->type, 0, NULL, def->node);
        if (ret < 0)
            return ret;
    }
    return 0;
}

static int push_texture(struct texture_darray *textures, const char *name, const struct ngl_node *node)
{
    const struct texture_info *info = ngli_node_texture_get_texture_info(node);
    struct ngpu_pgcraft_texture tex = {
        .type        = ngli_node_texture_get_pgcraft_texture_type(node),
        .stage       = NGPU_PROGRAM_STAGE_FRAG,
        .format      = info->params.format,
        .clamp_video = info->clamp_video,
        .premult     = info->premult,
    };
    snprintf(tex.name, sizeof(tex.name), "%s", name);
    if (ngli_darray_try_push(textures, tex) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

static int add_paint_textures(struct draw2d *s, struct texture_darray *textures, const struct paint_info *paint,
                              enum paint_shader_role role)
{
    if (paint->texture) {
        int ret = push_texture(textures, paint_texture_names[role], paint->texture);
        if (ret < 0)
            return ret;
    }
    for (size_t i = 0; i < paint->custom_textures.count; i++) {
        const struct paint_custom_texture_def *def = &paint->custom_textures.data[i];
        if (role == PAINT_SHADER_ROLE_STROKE && is_fill_resource(s, def->name))
            continue;
        int ret = push_texture(textures, def->name, def->texture_node);
        if (ret < 0)
            return ret;
    }
    return 0;
}

static int add_paint_blocks(struct draw2d *s, struct block_darray *blocks, const struct paint_info *paint,
                            enum paint_shader_role role)
{
    struct ngpu_ctx *gpu_ctx = s->ctx->gpu_ctx;
    for (size_t i = 0; i < paint->custom_blocks.count; i++) {
        const struct paint_custom_block_def *def = &paint->custom_blocks.data[i];
        if (role == PAINT_SHADER_ROLE_STROKE && is_fill_resource(s, def->name))
            continue;
        struct block_info *block_info = def->node->priv_data;
        struct ngpu_block_desc *block = &block_info->block;
        const size_t block_size = ngpu_block_desc_get_size(block, 0);

        enum ngpu_type type = NGPU_TYPE_UNIFORM_BUFFER;
        if (block->layout == NGPU_BLOCK_LAYOUT_STD430) {
            type = NGPU_TYPE_STORAGE_BUFFER;
        } else {
            const struct ngpu_limits *limits = ngpu_ctx_get_limits(gpu_ctx);
            if (block_size > limits->max_uniform_block_size)
                type = NGPU_TYPE_STORAGE_BUFFER;
        }

        int ret = ngli_node_block_extend_usage_from_type(def->node, type);
        if (ret < 0)
            return ret;

        struct ngpu_pgcraft_block crafter_block = {.type = type, .stage = NGPU_PROGRAM_STAGE_FRAG, .block = block};
        snprintf(crafter_block.name, sizeof(crafter_block.name), "%s", def->name);
        if (ngli_darray_try_push(blocks, crafter_block) < 0)
            return NGL_ERROR_MEMORY;
    }
    return 0;
}

static int push_block(struct block_darray *blocks, const char *name, enum ngpu_program_stage stage,
                      const struct ngpu_block_desc *desc)
{
    struct ngpu_pgcraft_block block = {
        .instance_name = "",
        .type          = NGPU_TYPE_UNIFORM_BUFFER_DYNAMIC,
        .stage         = stage,
        .block         = desc,
    };
    snprintf(block.name, sizeof(block.name), "%s", name);
    if (ngli_darray_try_push(blocks, block) < 0)
        return NGL_ERROR_MEMORY;
    return 0;
}

/*
 * A uniform block made of the common fields followed by the node fields. The
 * common fields end on a 16-byte boundary, so the node fields keep the std140
 * layout of a standalone block and fill from a C struct copied after the
 * common one.
 */
static int init_block(struct draw2d *s, struct ngpu_block_desc *desc, size_t *size,
                      const struct ngpu_block_field *fields, size_t nb_fields, size_t common_size,
                      const struct ngpu_block_field *node_fields, size_t nb_node_fields, size_t node_size)
{
    ngpu_block_desc_init(s->ctx->gpu_ctx, desc, NGPU_BLOCK_LAYOUT_STD140);
    int ret = ngpu_block_desc_add_fields(desc, fields, nb_fields);
    if (ret < 0)
        return ret;
    ngli_assert(desc->size == common_size);
    ret = ngpu_block_desc_add_fields(desc, node_fields, nb_node_fields);
    if (ret < 0)
        return ret;
    ngli_assert(!nb_node_fields || desc->fields[nb_fields].offset == common_size);
    *size = ngpu_block_desc_get_size(desc, 0);
    ngli_assert(*size == common_size + node_size);
    return 0;
}

static int craft_program(struct draw2d *s, const struct ngl_node *node, const struct ngl_node *fill_node,
                         const struct draw2d_params *params,
                         struct texture_darray *textures, struct block_darray *blocks,
                         struct iovar_darray *varyings, struct bstr *vert)
{
    struct ngpu_ctx *gpu_ctx = s->ctx->gpu_ctx;
    const struct paint_info *fill_paint = s->fill_paint;
    const struct paint_info *stroke_paint = s->stroke_paint;

    int ret;
    if ((ret = init_block(s, &s->vert_block_desc, &s->vert_block_size,
                          vert_fields, NGLI_ARRAY_SIZE(vert_fields), sizeof(struct draw2d_vert_block),
                          params->vert_fields, params->nb_vert_fields, params->vert_data_size)) < 0 ||
        (ret = init_block(s, &s->frag_block_desc, &s->frag_block_size,
                          frag_fields, NGLI_ARRAY_SIZE(frag_fields), sizeof(struct draw2d_frag_block),
                          params->frag_fields, params->nb_frag_fields, params->frag_data_size)) < 0)
        return ret;

    if ((ret = push_block(blocks, "ngli_vert", NGPU_PROGRAM_STAGE_VERT, &s->vert_block_desc)) < 0 ||
        (ret = push_block(blocks, "ngli_frag", NGPU_PROGRAM_STAGE_FRAG, &s->frag_block_desc)) < 0)
        return ret;

    ngpu_block_desc_init(gpu_ctx, &s->user_block_desc, NGPU_BLOCK_LAYOUT_STD140);
    if ((fill_paint && (ret = add_paint_uniforms(s, fill_paint, PAINT_SHADER_ROLE_FILL)) < 0) ||
        (stroke_paint && (ret = add_paint_uniforms(s, stroke_paint, PAINT_SHADER_ROLE_STROKE)) < 0))
        return ret;
    if (s->uniforms.count) {
        s->user_block_size = ngpu_block_desc_get_size(&s->user_block_desc, 0);
        ret = push_block(blocks, "ngli_user", NGPU_PROGRAM_STAGE_FRAG, &s->user_block_desc);
        if (ret < 0)
            return ret;
    }

    if ((fill_paint && (ret = add_paint_blocks(s, blocks, fill_paint, PAINT_SHADER_ROLE_FILL)) < 0) ||
        (stroke_paint && (ret = add_paint_blocks(s, blocks, stroke_paint, PAINT_SHADER_ROLE_STROKE)) < 0))
        return ret;

    if ((fill_paint && (ret = add_paint_textures(s, textures, fill_paint, PAINT_SHADER_ROLE_FILL)) < 0) ||
        (stroke_paint && (ret = add_paint_textures(s, textures, stroke_paint, PAINT_SHADER_ROLE_STROKE)) < 0))
        return ret;
    for (size_t i = 0; i < params->nb_textures; i++) {
        if (ngli_darray_try_push(textures, params->textures[i]) < 0)
            return NGL_ERROR_MEMORY;
    }

    for (size_t i = 0; i < NGLI_ARRAY_SIZE(common_varyings); i++) {
        if (ngli_darray_try_push(varyings, common_varyings[i]) < 0)
            return NGL_ERROR_MEMORY;
    }
    for (size_t i = 0; i < params->nb_varyings; i++) {
        if (ngli_darray_try_push(varyings, params->varyings[i]) < 0)
            return NGL_ERROR_MEMORY;
    }

    ngli_bstr_print(vert, draw2d_vert);
    ret = ngli_shader2d_write_vertex(&s->shader, vert, params->vert_base,
                                     varyings->data, varyings->count, "ngli_v_rect_uv");
    if (ret < 0)
        return ret;

    const struct ngpu_pgcraft_params crafter_params = {
        .program_label            = params->label,
        .vert_base                = ngli_bstr_strptr(vert),
        .frag_base                = s->frag_shader,
        .textures                 = textures->data,
        .nb_textures              = textures->count,
        .blocks                   = blocks->data,
        .nb_blocks                = blocks->count,
        .vertex_buffer_layouts    = params->vertex_buffer_layouts,
        .nb_vertex_buffer_layouts = params->nb_vertex_buffer_layouts,
        .vert_out_vars            = s->shader.varyings.data,
        .nb_vert_out_vars         = s->shader.varyings.count,
        .nb_frag_output           = fill_paint ? fill_paint->color_output_count : 0,
    };

    s->crafter = ngpu_pgcraft_create(gpu_ctx);
    if (!s->crafter)
        return NGL_ERROR_MEMORY;

    ret = ngpu_pgcraft_craft(s->crafter, &crafter_params);
    if (ret < 0) {
        const struct stroke2d_info *stroke = s->stroke;
        LOG(ERROR, "%s %s: GLSL source 1 is fill %s; source 2 is stroke %s",
            node->cls->name, node->label, fill_node ? fill_node->label : "(none)",
            stroke ? stroke->paint->label : "(none)");
        return ret;
    }

    s->vert_block_index = ngpu_pgcraft_get_block_index(s->crafter, "ngli_vert", NGPU_PROGRAM_STAGE_VERT);
    s->frag_block_index = ngpu_pgcraft_get_block_index(s->crafter, "ngli_frag", NGPU_PROGRAM_STAGE_FRAG);
    if (s->uniforms.count)
        s->user_block_index = ngpu_pgcraft_get_block_index(s->crafter, "ngli_user", NGPU_PROGRAM_STAGE_FRAG);
    return 0;
}

int ngli_draw2d_craft(struct draw2d *s, struct ngl_node *node,
                      struct ngl_node *fill_node, struct ngl_node *stroke_node,
                      const struct draw2d_params *params)
{
    s->ctx = node->ctx;
    s->topology = params->topology;

    const struct paint_info *fill_paint = fill_node ? fill_node->priv_data : NULL;
    const struct stroke2d_info *stroke = stroke_node ? ngli_stroke2d_get_info(stroke_node) : NULL;
    const struct paint_info *stroke_paint = stroke ? stroke->paint->priv_data : NULL;
    if (fill_paint && fill_paint->color_output_count && stroke_paint) {
        LOG(ERROR, "%s.stroke is not supported with a multi-render-target CustomPaint", node->cls->name);
        return NGL_ERROR_INVALID_USAGE;
    }
    if (stroke_paint && stroke_paint->color_output_count) {
        LOG(ERROR, "a Stroke2D paint cannot be a multi-render-target CustomPaint");
        return NGL_ERROR_INVALID_USAGE;
    }
    int ret = fill_paint ? ngli_paint_check_compatible(fill_paint, stroke_paint) : 0;
    if (ret < 0)
        return ret;
    s->fill_paint = fill_paint;
    s->stroke = stroke;
    s->stroke_paint = stroke_paint;

    const struct paint_info *paints[] = {fill_paint, stroke_paint};
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(paints); i++) {
        if (!paints[i])
            continue;
        for (size_t j = 0; j < paints[i]->custom_textures.count; j++) {
            const struct paint_custom_texture_def *t = &paints[i]->custom_textures.data[j];
            if (!is_2d_texture(t->texture_node))
                continue;
            ret = ngli_shader2d_add_texture(&s->shader, t->name);
            if (ret < 0)
                return ret;
        }
    }

    ret = write_fragment_shader(s, params);
    if (ret < 0)
        return ret;

    struct texture_darray textures = {0};
    struct block_darray blocks = {0};
    struct iovar_darray varyings = {0};
    struct bstr *vert = ngli_bstr_create();
    if (!vert)
        return NGL_ERROR_MEMORY;
    ret = craft_program(s, node, fill_node, params, &textures, &blocks, &varyings, vert);
    ngli_bstr_freep(&vert);
    ngli_darray_reset(&textures);
    ngli_darray_reset(&blocks);
    ngli_darray_reset(&varyings);
    return ret;
}

static int register_paint_images(struct draw2d *s)
{
    int32_t image_index = 0;
    const struct paint_info *paints[PAINT_SHADER_ROLE_NB] = {
        [PAINT_SHADER_ROLE_FILL]   = s->fill_paint,
        [PAINT_SHADER_ROLE_STROKE] = s->stroke_paint,
    };
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(paints); i++) {
        const struct paint_info *paint = paints[i];
        if (!paint)
            continue;
        if (paint->texture) {
            const struct texture_info *info = ngli_node_texture_get_texture_info(paint->texture);
            int ret = ngli_pipeline_set_image_source(s->pipeline, image_index++, info->resource);
            if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
                return ret;
        }
        for (size_t j = 0; j < paint->custom_textures.count; j++) {
            const struct paint_custom_texture_def *ct = &paint->custom_textures.data[j];
            if (i == PAINT_SHADER_ROLE_STROKE && is_fill_resource(s, ct->name))
                continue;
            const struct texture_info *info = ngli_node_texture_get_texture_info(ct->texture_node);
            int ret = ngli_pipeline_set_image_source(s->pipeline, image_index++, info->resource);
            if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
                return ret;
        }
    }
    return 0;
}

static int register_paint_blocks(struct draw2d *s, const struct paint_info *paint, enum paint_shader_role role)
{
    for (size_t i = 0; i < paint->custom_blocks.count; i++) {
        const struct paint_custom_block_def *def = &paint->custom_blocks.data[i];
        if (role == PAINT_SHADER_ROLE_STROKE && is_fill_resource(s, def->name))
            continue;
        const struct block_info *info = def->node->priv_data;
        const int32_t index = ngpu_pgcraft_get_block_index(s->crafter, def->name, NGPU_PROGRAM_STAGE_FRAG);
        int ret = ngli_pipeline_set_buffer_source(s->pipeline, index, info->resource, 0, NGPU_BUFFER_WHOLE_SIZE);
        if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
            return ret;
    }
    return 0;
}

int ngli_draw2d_prepare(struct draw2d *s, const struct ngpu_rendertarget_layout *layout,
                        enum ngli_blend_mode blend_mode)
{
    struct ngpu_ctx *gpu_ctx = s->ctx->gpu_ctx;

    struct ngpu_graphics_state state = NGPU_GRAPHICS_STATE_DEFAULTS;
    int ret = ngli_blend_mode_apply(&state, blend_mode);
    if (ret < 0)
        return ret;
    s->transparent_is_noop = ngli_blend_mode_transparent_is_noop(blend_mode);

    s->pipeline = ngli_pipeline_create(gpu_ctx);
    if (!s->pipeline)
        return NGL_ERROR_MEMORY;

    const struct ngli_pipeline_params params = {
        .type = NGPU_PIPELINE_TYPE_GRAPHICS,
        .graphics = {
            .topology     = s->topology,
            .state        = state,
            .rt_layout    = *layout,
            .vertex_state = ngpu_pgcraft_get_vertex_state(s->crafter),
        },
        .program       = ngpu_pgcraft_get_program(s->crafter),
        .layout_desc   = ngpu_pgcraft_get_bindgroup_layout_desc(s->crafter),
        .texture_infos = ngpu_pgcraft_get_texture_infos(s->crafter),
    };

    ret = ngli_pipeline_init(s->pipeline, &params);
    if (ret < 0)
        return ret;

    if ((ret = register_paint_images(s)) < 0 ||
        (s->fill_paint && (ret = register_paint_blocks(s, s->fill_paint, PAINT_SHADER_ROLE_FILL)) < 0) ||
        (s->stroke_paint && (ret = register_paint_blocks(s, s->stroke_paint, PAINT_SHADER_ROLE_STROKE)) < 0))
        return ret;

    return 0;
}

int ngli_draw2d_set_texture_resource(struct draw2d *s, const char *name, const struct texture_resource *resource)
{
    const int32_t image = ngpu_pgcraft_get_image_index(s->crafter, name);
    if (image < 0)
        return NGL_ERROR_NOT_FOUND;
    const struct ngpu_pgcraft_texture_infos infos = ngpu_pgcraft_get_texture_infos(s->crafter);
    return ngli_pipeline_set_texture_source(s->pipeline, infos.infos[image].sampler_index, resource);
}

int ngli_draw2d_set_vertex_resource(struct draw2d *s, const char *name, const struct buffer_resource *resource)
{
    const int32_t index = ngpu_pgcraft_get_vertex_buffer_index(s->crafter, name);
    if (index < 0)
        return NGL_ERROR_NOT_FOUND;
    return ngli_pipeline_set_vertex_source(s->pipeline, index, resource);
}

static int push_block_data(struct draw2d *s, int32_t index, size_t size,
                           const void *common, size_t common_size, const void *node_data)
{
    struct ngl_ctx *ctx = s->ctx;
    size_t offset = 0;
    uint8_t *data = ngpu_staging_buffer_reserve(ctx->current_staging_buffer, size, &offset);
    if (!data)
        return NGL_ERROR_MEMORY;
    memcpy(data, common, common_size);
    if (size > common_size)
        memcpy(data + common_size, node_data, size - common_size);
    struct ngpu_buffer *buffer = ngpu_staging_buffer_get_buffer(ctx->current_staging_buffer);
    return ngli_pipeline_update_buffer(s->pipeline, index, buffer, offset, size);
}

static int push_user_block(struct draw2d *s)
{
    struct ngl_ctx *ctx = s->ctx;
    size_t offset = 0;
    uint8_t *data = ngpu_staging_buffer_reserve(ctx->current_staging_buffer, s->user_block_size, &offset);
    if (!data)
        return NGL_ERROR_MEMORY;
    const struct ngpu_block_field *fields = s->user_block_desc.fields;
    for (size_t i = 0; i < s->uniforms.count; i++) {
        const struct draw2d_uniform *uniform = &s->uniforms.data[i];
        const struct ngpu_block_field *field = &fields[uniform->field_index];
        const uint8_t *src = uniform->node ? ngli_node_get_data_ptr(uniform->node, NULL) : uniform->data;
        ngpu_block_field_copy(field, data + field->offset, src);
    }
    struct ngpu_buffer *buffer = ngpu_staging_buffer_get_buffer(ctx->current_staging_buffer);
    return ngli_pipeline_update_buffer(s->pipeline, s->user_block_index, buffer, offset, s->user_block_size);
}

/*
 * The inverse of the smallest singular value of the linear part of the local
 * to framebuffer map; 0 if it is degenerate
 */
float ngli_draw2d_get_units_per_pixel(const struct ngl_ctx *ctx, const struct ngli_mat4 *modelview)
{
    const struct window_map window = compute_window_map(&ctx->projection_2d_matrix, modelview, &ctx->viewport);
    const float *l = window.lin;
    const float sum = l[0] * l[0] + l[1] * l[1] + l[2] * l[2] + l[3] * l[3];
    const float det = l[0] * l[3] - l[2] * l[1];
    const float disc = sqrtf(NGLI_MAX(sum * sum - 4.f * det * det, 0.f));
    const float sigma_max = sqrtf((sum + disc) * .5f);
    /* 1 / sigma_min = sigma_max / |det|: sqrt((sum - disc) / 2) cancels out on the squashed maps */
    const float units = det != 0.f ? sigma_max / fabsf(det) : 0.f;
    return isfinite(units) ? units : 0.f;
}

/*
 * fwidth() of the local position, constant under the affine 2D transforms: the
 * sums of the absolute derivatives of each local coordinate along the
 * framebuffer axes, on the rows of the inverse map
 */
static void get_local_fwidth(const struct window_map *window, float *dst)
{
    dst[0] = fabsf(window->inv[0]) + fabsf(window->inv[2]);
    dst[1] = fabsf(window->inv[1]) + fabsf(window->inv[3]);
}

static const float orientation_cos_sin[][2] = {
    [0] = { 1.f,  0.f}, /* 0°   */
    [1] = { 0.f,  1.f}, /* 90°  */
    [2] = {-1.f,  0.f}, /* 180° */
    [3] = { 0.f, -1.f}, /* 270° */
};

int ngli_draw2d_draw(struct draw2d *s, const struct draw2d_state *state,
                     const void *vert_data, const void *frag_data,
                     uint32_t nb_vertices, uint32_t nb_instances)
{
    struct ngl_ctx *ctx = s->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;

    /* The shader scales the whole output by the opacity: a zero one draws nothing */
    const float opacity = state->opacity * ctx->opacity_2d;
    if (opacity == 0.f && s->transparent_is_noop)
        return 0;

    const struct paint_info *fill_paint = s->fill_paint;
    const struct paint_base_opts *fill_opts = fill_paint ? fill_paint->opts : NULL;
    const struct paint_info *stroke_paint = s->stroke_paint;
    const struct paint_base_opts *stroke_opts = stroke_paint ? stroke_paint->opts : NULL;
    const float *rect = state->paint_rect;

    /* Paint texture scaling, the fill content can be rotated by quarter turns */
    const int quarter = state->content.orientation_quarter & 3;
    float fill_uv_scale[2], stroke_uv_scale[2];
    compute_texture_uv_scale(fill_paint, rect, state->node_scale, quarter & 1, fill_uv_scale);
    compute_texture_uv_scale(stroke_paint, rect, state->node_scale, false, stroke_uv_scale);

    float zoom = state->content.zoom > 0.f ? state->content.zoom : 1.f;
    float translate[2] = {state->content.translate[0], state->content.translate[1]};
    if (fill_opts && fill_opts->scaling == PAINT_SCALING_FIT) {
        zoom = 1.f;
        const float max_tx = (fill_uv_scale[0] - 1.f) * 0.5f;
        const float max_ty = (fill_uv_scale[1] - 1.f) * 0.5f;
        translate[0] = NGLI_MIN(NGLI_MAX(translate[0], -max_tx), max_tx);
        translate[1] = NGLI_MIN(NGLI_MAX(translate[1], -max_ty), max_ty);
    }

    float fill_tex_transform[4], stroke_tex_transform[4];
    get_texture_uv_transform(fill_paint, fill_tex_transform);
    get_texture_uv_transform(stroke_paint, stroke_tex_transform);

    const float *cos_sin = orientation_cos_sin[quarter];
    const float unit_scale[] = {1.f, 1.f};
    const float zero_translate[] = {0.f, 0.f};
    const struct uv_transform content_uv = compute_uv_transform(cos_sin, unit_scale, zoom, translate);
    const struct uv_transform fill_uv = compute_uv_transform(cos_sin, fill_uv_scale, zoom, translate);
    const struct uv_transform stroke_uv = compute_uv_transform(orientation_cos_sin[0], stroke_uv_scale, 1.f, zero_translate);

    const struct window_map window = compute_window_map(&ctx->projection_2d_matrix, state->modelview_matrix,
                                                        &ctx->viewport);
    const struct draw2d_vert_block common_vert = {
        .projection_matrix = ctx->projection_2d_matrix,
        .modelview_matrix  = *state->modelview_matrix,
        .window            = window,
        .paint_rect        = {rect[0], rect[1], rect[2], rect[3]},
        .content_uv        = content_uv,
        .fill_uv           = fill_uv,
        .stroke_uv         = stroke_uv,
        .fill_tex_uv       = apply_texture_uv_transform(fill_uv, fill_tex_transform),
        .stroke_tex_uv     = apply_texture_uv_transform(stroke_uv, stroke_tex_transform),
    };

    struct draw2d_frag_block common_frag = {
        .paint_size          = {rect[2], rect[3]},
        .opacity             = opacity,
        .fill_opacity        = fill_opts ? fill_opts->opacity : 1.f,
        .stroke_opacity      = stroke_opts ? stroke_opts->opacity : 1.f,
        .fill_content_wrap   = fill_opts ? fill_opts->wrap : PAINT_WRAP_DEFAULT,
        .stroke_content_wrap = stroke_opts ? stroke_opts->wrap : PAINT_WRAP_DEFAULT,
        .fill_premult        = fill_opts ? fill_opts->premult : 1,
        .stroke_premult      = stroke_opts ? stroke_opts->premult : 1,
        .content_uv          = content_uv,
        .fill_uv             = fill_uv,
        .stroke_uv           = stroke_uv,
    };
    size_t nb_clips = ctx->nb_clips_2d;
    for (size_t i = 0; i < nb_clips; i++) {
        common_frag.clip_inv[i]    = ctx->clips_2d[i].inv;
        common_frag.clip_rect[i]   = ctx->clips_2d[i].rect;
        common_frag.clip_radius[i] = ctx->clips_2d[i].radius;
    }
    struct ngli_clip2d clip;
    if (nb_clips < NGLI_MAX_CLIPS_2D &&
        ngli_node2d_compute_clip(state->modelview_matrix, state->clip_rect, state->clip_corner_radius, &clip)) {
        common_frag.clip_inv[nb_clips]    = clip.inv;
        common_frag.clip_rect[nb_clips]   = clip.rect;
        common_frag.clip_radius[nb_clips] = clip.radius;
        nb_clips++;
    }
    common_frag.nb_clips = (int32_t)nb_clips;
    get_local_fwidth(&window, common_frag.local_fwidth);

    int ret;
    if ((ret = push_block_data(s, s->vert_block_index, s->vert_block_size,
                               &common_vert, sizeof(common_vert), vert_data)) < 0 ||
        (ret = push_block_data(s, s->frag_block_index, s->frag_block_size,
                               &common_frag, sizeof(common_frag), frag_data)) < 0 ||
        (s->user_block_index >= 0 && (ret = push_user_block(s)) < 0))
        return ret;

    if (!ngpu_ctx_is_render_pass_active(gpu_ctx))
        ngpu_ctx_begin_render_pass(gpu_ctx, ctx->current_rendertarget);
    ngpu_ctx_set_viewport(gpu_ctx, &ctx->viewport);
    ngpu_ctx_set_scissor(gpu_ctx, &ctx->scissor);

    const struct pipeline_execution execution = {.staging = ctx->current_staging_buffer};
    return ngli_pipeline_draw(s->pipeline, &execution, nb_vertices, nb_instances, 0);
}

void ngli_draw2d_release(struct draw2d *s)
{
    ngli_pipeline_discard_resources(s->pipeline);
}

void ngli_draw2d_unprepare(struct draw2d *s)
{
    ngli_pipeline_freep(&s->pipeline);
}

void ngli_draw2d_reset(struct draw2d *s)
{
    ngli_pipeline_freep(&s->pipeline);
    ngpu_pgcraft_freep(&s->crafter);
    ngli_darray_reset(&s->uniforms);
    ngpu_block_desc_reset(&s->vert_block_desc);
    ngpu_block_desc_reset(&s->frag_block_desc);
    ngpu_block_desc_reset(&s->user_block_desc);
    ngli_freep(&s->frag_shader);
    ngli_shader2d_reset(&s->shader);
    ngli_draw2d_init(s);
}
