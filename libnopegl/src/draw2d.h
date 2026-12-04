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

#ifndef DRAW2D_H
#define DRAW2D_H

#include <stddef.h>
#include <stdint.h>

#include <nopegpu/nopegpu.h>

#include "blend_mode.h"
#include "shader2d.h"
#include "libnopeutil/darray.h"

struct ngl_ctx;
struct ngl_node;
struct ngli_mat4;
struct ngli_pipeline;
struct paint_info;
struct stroke2d_info;
struct buffer_resource;
struct texture_resource;

/*
 * Paint program shared by the 2D draw nodes: a fill paint and an optional
 * stroke paint, composited stroke over fill with premultiplied alpha, over the
 * coverage the node computes, then clipped by the active clips.
 *
 * The node provides:
 *   - vertex GLSL defining void ngli_vertex(), which calls
 *     ngli_emit_vertex(local_pos, rect_uv) with a position in the node's local
 *     space and its normalized coordinates in the paint rectangle
 *   - fragment GLSL defining vec2 ngli_coverage(), the fill (x) and stroke (y)
 *     coverages of the fragment; the ngli_sdf_* helpers are available
 *   - the fields it appends to the vertex and fragment uniform blocks, filled
 *     from C structs with the matching std140 layout
 *   - optional textures and varyings of its own
 *
 * Paints are mapped onto the paint rectangle: its normalized coordinates are
 * the rect_uv of the paint fragment input.
 */

struct draw2d_params {
    const char *label;
    enum ngpu_primitive_topology topology;
    const char *vert_base;
    const char *frag_base;
    const struct ngpu_block_field *vert_fields;
    size_t nb_vert_fields;
    size_t vert_data_size;
    const struct ngpu_block_field *frag_fields;
    size_t nb_frag_fields;
    size_t frag_data_size;
    const struct ngpu_pgcraft_texture *textures;
    size_t nb_textures;
    const struct ngpu_pgcraft_iovar *varyings;
    size_t nb_varyings;
    /* Node vertex buffers, bound with ngli_draw2d_set_vertex_resource() */
    const struct ngpu_pgcraft_vertex_buffer_layout *vertex_buffer_layouts;
    size_t nb_vertex_buffer_layouts;
    /*
     * The node draws an image with the fill: frag_base defines vec4
     * ngli_image(), a premultiplied color the fill paint does not apply to
     * (color glyphs). It may call vec4 ngli_premultiplied_fill(), the fill paint
     * color premultiplied (the foreground of the color glyphs).
     */
    int image_layer;
    /*
     * The node recolors and fades the paints: frag_base defines vec4
     * ngli_fill_tint() and vec4 ngli_stroke_tint(), premultiplied colors
     * painted over the paint colors, which keep their alpha, and vec2
     * ngli_paint_opacities(), the factors of the fill and stroke opacities
     */
    int paint_tint;
};

/* Transform of the fill paint content */
struct draw2d_content {
    float zoom;
    float translate[2];
    int orientation_quarter; /* rotation in quarter turns, 0 to 3 */
};

struct draw2d_state {
    const struct ngli_mat4 *modelview_matrix;
    float paint_rect[4]; /* x, y, width, height in local space */
    float node_scale[2]; /* for the aspect ratio of the scaled paint texture */
    struct draw2d_content content;
    float opacity;       /* local opacity, the group opacity applies on top */
    const float *clip_rect;
    const float *clip_corner_radius;
};

/* A paint uniform: node data (CustomPaint) or prebuilt paint storage */
struct draw2d_uniform {
    int32_t field_index;
    const uint8_t *data;
    const struct ngl_node *node;
};

struct draw2d {
    struct ngl_ctx *ctx;
    const struct paint_info *fill_paint;
    const struct paint_info *stroke_paint;
    const struct stroke2d_info *stroke;
    enum ngpu_primitive_topology topology;

    struct shader2d shader;
    char *frag_shader;
    struct ngpu_pgcraft *crafter;
    struct ngli_pipeline *pipeline;
    bool transparent_is_noop;

    struct ngpu_block_desc vert_block_desc;
    size_t vert_block_size;
    int32_t vert_block_index;
    struct ngpu_block_desc frag_block_desc;
    size_t frag_block_size;
    int32_t frag_block_index;
    struct ngpu_block_desc user_block_desc;
    size_t user_block_size;
    int32_t user_block_index;
    NGLI_DARRAY(struct draw2d_uniform) uniforms;
};

void ngli_draw2d_init(struct draw2d *s);

/* Build the program of node; fill_node and stroke_node may be NULL */
int ngli_draw2d_craft(struct draw2d *s, struct ngl_node *node,
                      struct ngl_node *fill_node, struct ngl_node *stroke_node,
                      const struct draw2d_params *params);

int ngli_draw2d_prepare(struct draw2d *s, const struct ngpu_rendertarget_layout *layout,
                        enum ngli_blend_mode blend_mode);

/* Bind a node texture declared in draw2d_params.textures */
int ngli_draw2d_set_texture_resource(struct draw2d *s, const char *name,
                                     const struct texture_resource *resource);

/* Bind the node vertex buffer holding the attribute name */
int ngli_draw2d_set_vertex_resource(struct draw2d *s, const char *name,
                                    const struct buffer_resource *resource);

/* vert_data and frag_data hold the node fields of each stage */
int ngli_draw2d_draw(struct draw2d *s, const struct draw2d_state *state,
                     const void *vert_data, const void *frag_data,
                     uint32_t nb_vertices, uint32_t nb_instances);

void ngli_draw2d_release(struct draw2d *s);
void ngli_draw2d_unprepare(struct draw2d *s);
void ngli_draw2d_reset(struct draw2d *s);

/* Local units per framebuffer pixel across each local axis, (0, 0) through a degenerate map */
void ngli_draw2d_get_units_per_pixel(const struct ngl_ctx *ctx, const struct ngli_mat4 *modelview, float *dst);

#endif
