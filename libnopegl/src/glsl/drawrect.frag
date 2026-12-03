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

#include gaussian.glsl

ngli_coverage_info ngli_coverage()
{
    /* Rounded-rectangle SDF in pixel space */
    vec2 half_size = ngli_paint_size * 0.5;
    vec2 pos       = (ngli_v_rect_uv - 0.5) * ngli_paint_size;
    vec2 r         = ngli_corner_radius;
    float d        = ngli_sdf_rounded_box(pos, half_size, r);

    /*
     * Use the screen-space position derivatives instead of fwidth(d) for the
     * anti-aliasing width.  The box SDF uses max(q.x, q.y) in its interior,
     * which has a derivative discontinuity at sharp corners (where q.x ==
     * q.y).  Within the GPU 2×2 fragment quad, max() can select different axes
     * in neighbouring fragments, making fwidth(d) depend on which row/column
     * the hardware samples — producing different results across GPUs.  pos
     * always has smooth, hardware-independent derivatives so min(fwidth) gives
     * a stable per-pixel transition width.  They are constant over the draw,
     * computed on the CPU (ngli_local_fwidth = fwidth(pos)).
     */
    float aa = min(ngli_local_fwidth.x, ngli_local_fwidth.y) * 0.5;

    /*
     * Outline inner/outer edges:
     *   inside (0):  outline occupies [-ngli_outline_width, 0]
     *   center (1):  outline occupies [-ngli_outline_width/2, ngli_outline_width/2]
     *   outside (2): outline occupies [0, ngli_outline_width]
     */
    float inner_edge = (ngli_outline_mode == 2) ?  0.0 : (ngli_outline_mode == 1) ? -ngli_outline_width * 0.5 : -ngli_outline_width;
    float outer_edge = (ngli_outline_mode == 0) ?  0.0 : (ngli_outline_mode == 1) ?  ngli_outline_width * 0.5 :  ngli_outline_width;
    float inner_width = max(-inner_edge, 0.0);

    if (ngli_blur > 0.0) {
        /* The blur of the stroke ring is the blur of its outer box minus the blur of its inner box */
        float sigma = sqrt(ngli_blur * ngli_blur + aa * aa / 3.0);
        float fill = ngli_blurred_box(pos, half_size, r, sigma);
        float stroke = 0.0;
        if (ngli_outline_width > 0.0) {
            float outer = ngli_blurred_box(pos, half_size + outer_edge, r, sigma);
            float inner = ngli_blurred_box(pos, half_size - inner_width, r, sigma);
            stroke = clamp(outer - inner, 0.0, 1.0);
        }
        return ngli_coverage_info(fill, stroke, 1.0);
    }

    /* Fill boundary: always the original rect (no stroke shrinkage) */
    float fill_alpha  = 1.0 - smoothstep(-aa, aa, d);

    /*
     * Stroke ring: inner edge shrunk by inner_width, outer edge expanded by
     * outer_edge, both with the same ngli_corner_radius so curvature is
     * consistent across the two edges.
     */
    float d_inner      = ngli_sdf_rounded_box(pos, half_size - inner_width, r);
    float inner_alpha  = 1.0 - smoothstep(-aa, aa, d_inner);
    float d_outer      = ngli_sdf_rounded_box(pos, half_size + outer_edge, r);
    float outer_alpha  = 1.0 - smoothstep(-aa, aa, d_outer);
    float stroke_alpha = clamp(outer_alpha - inner_alpha, 0.0, 1.0);

    return ngli_coverage_info(fill_alpha, stroke_alpha, 1.0);
}
