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

vec2 ngli_map_coord(vec4 lin, vec4 off, vec2 uv)
{
    return mat2(lin.xy, lin.zw) * uv + off.xy;
}

/*
 * The local position of the vertex on the 1/16 framebuffer pixel grid nearest
 * to local_pos. The rasterizers snap the vertices to their subpixel grids, but
 * not the attributes, which then interpolate up to half a subpixel away from
 * the pixel centers, by a shift depending on the quad and the implementation.
 * Their grids are 1/16 pixel or finer (4 subpixel bits at least in OpenGL and
 * Vulkan): on that grid, the vertices stay where they are.
 */
vec2 ngli_snap_vertex(vec2 local_pos)
{
    vec2 pos = mat2(ngli_window_lin.xy, ngli_window_lin.zw) * local_pos + ngli_window_off.xy;
    vec2 snapped = floor(pos * 16.0 + 0.5) / 16.0;
    return mat2(ngli_window_inv.xy, ngli_window_inv.zw) * snapped + ngli_window_off.zw;
}

/*
 * Units per framebuffer pixel across each axis of a space m maps linearly into
 * the local space: the norms of the rows of the inverse of its map to the
 * framebuffer, as ngli_draw2d_get_units_per_pixel()
 */
vec2 ngli_units_per_pixel(mat2 m)
{
    mat2 inv = inverse(m) * mat2(ngli_window_inv.xy, ngli_window_inv.zw);
    return vec2(length(vec2(inv[0][0], inv[1][0])), length(vec2(inv[0][1], inv[1][1])));
}

/*
 * Emit a vertex at local_pos, in the node's local space, with rect_uv its
 * normalized coordinates in the paint rectangle.
 */
void ngli_emit_vertex(vec2 local_pos, vec2 rect_uv)
{
    vec4 canvas_pos = ngli_modelview_matrix * vec4(local_pos, 0.0, 1.0);
    ngl_out_pos = ngli_projection_matrix * canvas_pos;
    ngli_v_clip_pos = canvas_pos.xy;
    ngli_v_rect_uv = rect_uv;
    ngli_v_content_uv = ngli_map_coord(ngli_vert_content_uv_lin, ngli_vert_content_uv_off, rect_uv);
    ngli_v_fill_uv = ngli_map_coord(ngli_vert_fill_uv_lin, ngli_vert_fill_uv_off, rect_uv);
    ngli_v_stroke_uv = ngli_map_coord(ngli_vert_stroke_uv_lin, ngli_vert_stroke_uv_off, rect_uv);
    ngli_v_fill_tex_uv = ngli_map_coord(ngli_vert_fill_tex_uv_lin, ngli_vert_fill_tex_uv_off, rect_uv);
    ngli_v_stroke_tex_uv = ngli_map_coord(ngli_vert_stroke_tex_uv_lin, ngli_vert_stroke_tex_uv_off, rect_uv);
}
