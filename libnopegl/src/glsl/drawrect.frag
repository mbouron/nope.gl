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

/*
 * Error function approximation from Abramowitz and Stegun, equation 7.1.26:
 * https://personal.math.ubc.ca/~cbm/aands/page_299.htm
 * The published error bound is 1.5e-7, before floating-point rounding.
 */
float ngli_erf(float x)
{
    float t = 1.0 / (1.0 + 0.3275911 * abs(x));
    float p = ((((1.061405429 * t - 1.453152027) * t + 1.421413741) * t - 0.284496736) * t + 0.254829592) * t;
    return sign(x) * (1.0 - p * exp(-x * x));
}

/* Share of a centered Gaussian over [a, b], k = 1 / (sigma * sqrt(2)) */
float ngli_gauss_share(float a, float b, float k)
{
    return 0.5 * (ngli_erf(b * k) - ngli_erf(a * k));
}

/*
 * Coverage of a rounded box blurred by a Gaussian of standard deviation sigma:
 * the share of the Gaussian centered on pos that falls inside the box. It is
 * separable for the rows of the box spanning its whole width; the rows of the
 * corners narrow, so each slice approximates their width at its midpoint
 * and integrates the Gaussian over that width.
 */
float ngli_blurred_box(vec2 pos, vec2 half_size, vec2 r, float sigma)
{
    if (half_size.x <= 0.0 || half_size.y <= 0.0)
        return 0.0;
    r = min(r, half_size);
    if (r.x <= 0.0 || r.y <= 0.0)
        r = vec2(0.0);
    float k = 0.70710678 / sigma;
    float mid = half_size.y - r.y;
    float coverage = ngli_gauss_share(-mid - pos.y, mid - pos.y, k)
                   * ngli_gauss_share(-half_size.x - pos.x, half_size.x - pos.x, k);
    if (r.x <= 0.0 || r.y <= 0.0)
        return coverage;

    /*
     * Slice the corners by their angle: the slices thin where their width
     * changes fast, toward the tips. Rows at y = mid + r.y sin(angle) are
     * r.x (1 - cos(angle)) narrower than the box.
     */
    const int nb_slices = 12;
    for (int side = 0; side < 2; side++) {
        float y = side == 0 ? pos.y : -pos.y;
        float lo = clamp((y - 4.0 * sigma - mid) / r.y, 0.0, 1.0);
        float hi = clamp((y + 4.0 * sigma - mid) / r.y, 0.0, 1.0);
        if (lo >= hi)
            continue;
        float a0 = asin(lo);
        float step = (asin(hi) - a0) / float(nb_slices);
        float y0 = mid + r.y * lo;
        for (int i = 1; i <= nb_slices; i++) {
            float a = a0 + float(i) * step;
            float y1 = mid + r.y * sin(a);
            float w = half_size.x - r.x * (1.0 - cos(a - 0.5 * step));
            coverage += ngli_gauss_share(y0 - y, y1 - y, k) * ngli_gauss_share(-w - pos.x, w - pos.x, k);
            y0 = y1;
        }
    }
    return coverage;
}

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
     * a stable per-pixel transition width.
     */
    float aa = min(fwidth(pos.x), fwidth(pos.y)) * 0.5;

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
        /* Approximate pixel integration by adding the variance of a box filter of width 2 * aa */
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
