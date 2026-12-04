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

const vec2 corners[] = vec2[](
    vec2(0.0, 0.0),
    vec2(1.0, 0.0),
    vec2(0.0, 1.0),
    vec2(1.0, 1.0)
);

void ngli_vertex()
{
    /*
     * The glyph quad in em, with an anti-aliasing fringe of a pixel and the
     * reach of the blur, moved by the effects in the text laid out straight,
     * where they clip it, then placed on the path. The paints stay on the
     * glyph as it moves.
     */
    float size = ngli_glyph_origin.z;
    mat2 part_matrix = mat2(ngli_glyph_part_matrix);
    mat2 path_matrix = mat2(ngli_glyph_path.xy, -ngli_glyph_path.y, ngli_glyph_path.x);
    /* The blur of the fragment shader spreads the pixel too (text2d_blur_sigma()) */
    vec2 fringe = ngli_units_per_pixel(path_matrix * part_matrix);
    float blur = ngli_glyph_scalars.w;
    float sigma = blur > 0.0 ? sqrt(blur * blur + dot(fringe, fringe) / 24.0) : 0.0;
    vec2 margin = (fringe + 3.0 * sigma) / size;
    vec2 em = mix(ngli_glyph_rect.xy - margin, ngli_glyph_rect.zw + margin, corners[ngl_vertex_index]);
    vec2 rest_pos = ngli_glyph_origin.xy + em * size;
    vec2 part_pos = part_matrix * rest_pos + ngli_glyph_part_offset.xy;
    vec2 local_pos = path_matrix * part_pos + ngli_glyph_path.zw;
    /* On the subpixel grid, unless the effects flatten the quad, drawing nothing */
    if (determinant(part_matrix) != 0.0) {
        local_pos = ngli_snap_vertex(local_pos);
        part_pos = transpose(path_matrix) * (local_pos - ngli_glyph_path.zw);
        rest_pos = inverse(part_matrix) * (part_pos - ngli_glyph_part_offset.xy);
        em = (rest_pos - ngli_glyph_origin.xy) / size;
    }
    ngli_v_em = em;
    ngli_v_hw = ngli_glyph_origin.w;
    ngli_v_fill_band = ngli_glyph_fill_band;
    ngli_v_stroke_band = ngli_glyph_stroke_band;
    ngli_v_fill_glyph = ngli_glyph_fill_glyph;
    ngli_v_stroke_glyph = ngli_glyph_stroke_glyph;
    ngli_v_part_pos = part_pos;
    ngli_v_part_opacities = vec4(ngli_glyph_part_offset.z, ngli_glyph_scalars.yz, ngli_glyph_scalars.w / size);
    ngli_v_part_clip = ngli_glyph_part_clip;
    ngli_v_part_feather = ngli_glyph_part_feather;
    /* Color glyphs: the image over the glyph quad, the fringe past it */
    vec2 extent = max(ngli_glyph_rect.zw - ngli_glyph_rect.xy, vec2(1e-20));
    ngli_v_image_uv = mix(ngli_glyph_image_rect.xy, ngli_glyph_image_rect.zw, (em - ngli_glyph_rect.xy) / extent);
    ngli_v_image_rect = ngli_glyph_image_rect;
    ngli_v_image_layer_offset = ngli_glyph_scalars.x;
    ngli_v_part_fill = vec4(unpackHalf2x16(ngli_glyph_part_tints.x), unpackHalf2x16(ngli_glyph_part_tints.y));
    ngli_v_part_stroke = vec4(unpackHalf2x16(ngli_glyph_part_tints.z), unpackHalf2x16(ngli_glyph_part_tints.w));
    ngli_emit_vertex(local_pos, (rest_pos - ngli_paint_rect.xy) / ngli_paint_rect.zw);
}
