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
#include text2d_part.glsl

/* Coverage of the rounded box, scaled by the effects */
ngli_coverage_info ngli_coverage()
{
    vec2 pos = ngli_v_box_pos;
    vec4 rect = ngli_v_box_rect;
    vec2 half_size = (rect.zw - rect.xy) * 0.5;
    float radius = clamp(ngli_corner_radius, 0.0, min(half_size.x, half_size.y));
    vec2 center_pos = pos - (rect.xy + rect.zw) * 0.5;
    float d = ngli_sdf_rounded_box(center_pos, half_size, vec2(radius));
    /*
     * Half a pixel each side of the edge, from the derivatives of the position
     * across the nearest edge, or corner: smooth across the corners, a pixel
     * wide on every side of the boxes the effects scale unevenly
     */
    vec2 q = abs(center_pos) - half_size + radius;
    vec2 across = q.x > 0.0 && q.y > 0.0 ? normalize(q) : q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
    float aa = max(length(fwidth(pos) * across) * 0.5, 1e-6);
    float fill = 1.0 - smoothstep(-aa, aa, d);
    if (ngli_v_part_blur > 0.0) {
        /* Combined with the pixel, a box of variance 1/12, as for the blur of DrawRect2D */
        float sigma = sqrt(ngli_v_part_blur * ngli_v_part_blur + aa * aa / 3.0);
        fill = ngli_blurred_box(center_pos, half_size, vec2(radius), sigma);
    }
    /* Along a path, the box stops across it at the ends of its contour */
    float distance = ngli_v_path_distance;
    vec2 range = ngli_v_path_range;
    float aa_distance = max(fwidth(distance), 1e-6);
    fill *= clamp((distance - range.x) / aa_distance + 0.5, 0.0, 1.0) *
            clamp((range.y - distance) / aa_distance + 0.5, 0.0, 1.0);
    float alpha = text2d_part_alpha(ngli_v_part_pos, ngli_v_part_clip, ngli_v_part_feather, ngli_v_part_opacity);
    return ngli_coverage_info(fill, 0.0, alpha);
}

/* The color of the effects over the paint: the boxes have no stroke, their opacity takes the fill one */
vec4 ngli_fill_tint()
{
    return ngli_v_part_fill;
}

vec4 ngli_stroke_tint()
{
    return vec4(0.0);
}

vec2 ngli_paint_opacities()
{
    return vec2(1.0);
}
