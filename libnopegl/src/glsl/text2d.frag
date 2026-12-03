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

#include slug.glsl
#include text2d_part.glsl

/*
 * Standard deviation in em of the blur of the glyph combined with the pixel,
 * a box of variance 1/12, as for the blur of DrawRect2D
 */
float text2d_blur_sigma()
{
    vec2 dx = dFdx(ngli_v_em);
    vec2 dy = dFdy(ngli_v_em);
    float blur = ngli_v_part_opacities.w;
    return sqrt(blur * blur + (dot(dx, dx) + dot(dy, dy)) / 24.0);
}

/*
 * Coverages of the glyph fill and stroke, in em. The inside and outside stroke
 * alignments keep the part of a centered stroke of twice the width inside or
 * outside the fill. The effects scale the composite with their opacity and
 * the anti-aliased coverage of their clip window.
 */
ngli_coverage_info ngli_coverage()
{
    /* The glyph decides: the branches are uniform over its quad */
    float fill = 0.0;
    float stroke = 0.0;
    if (ngli_v_part_opacities.w > 0.0) {
        /* The blurred glyphs are the boundaries of the fill and of the aligned stroke (node_text2d.c) */
        float sigma = text2d_blur_sigma();
        if (ngli_fill_visible != 0 && ngli_v_fill_glyph.z >= 0)
            fill = SlugBlur(ngli_v_em, sigma, ngli_v_fill_band, ngli_v_fill_glyph);
        if (ngli_has_stroke != 0 && ngli_v_stroke_glyph.z >= 0)
            stroke = SlugBlur(ngli_v_em, sigma, ngli_v_stroke_band, ngli_v_stroke_glyph);
    } else {
        if (ngli_v_fill_glyph.z >= 0)
            fill = SlugRender(ngli_v_em, ngli_v_fill_band, ngli_v_fill_glyph, false, false, ngli_supersample != 0).x;
        if (ngli_has_stroke != 0 && ngli_v_stroke_glyph.z >= 0) {
            stroke = SlugStroke(ngli_v_em, ngli_v_stroke_band, ngli_v_stroke_glyph, ngli_v_hw);
            if (ngli_stroke_alignment == 0)
                stroke *= fill;
            else if (ngli_stroke_alignment == 2)
                stroke *= 1.0 - fill;
        }
    }

    float alpha = text2d_part_alpha(ngli_v_part_pos, ngli_v_part_clip, ngli_v_part_feather, ngli_v_part_opacities.x);
    return ngli_coverage_info(ngli_fill_visible != 0 ? fill : 0.0, stroke, alpha);
}

/* The colors and opacities of the effects over the paints, the foreground of the color glyphs included */
vec4 ngli_fill_tint()
{
    return ngli_v_part_fill;
}

vec4 ngli_stroke_tint()
{
    return ngli_v_part_stroke;
}

vec2 ngli_paint_opacities()
{
    return ngli_v_part_opacities.yz;
}

/*
 * Color of a glyph painted with the foreground color, from its layers painted
 * with a transparent, an opaque black and an opaque white foreground
 */
vec4 text2d_foreground(vec4 color, vec4 black, vec4 white)
{
    /* The foreground per channel: the weights of the white layer, of the black one, the rest */
    vec4 foreground = ngli_premultiplied_fill();
    return color * (1.0 - foreground.a) + black * (foreground.a - foreground) + white * foreground;
}

/*
 * Layer of a color glyph blurred by a Gaussian of standard deviation sigma in
 * em: the texels of a mipmap level of its image, each weighted by the share
 * of the Gaussian over it, the Gaussian narrowed by the variance their
 * averaging and extent add. The level is the coarsest with texels not larger
 * than sigma, up to the sixteenth, beyond which the atlas padding no longer
 * keeps the images apart (image_atlas.c): an approximation, 16 texels of the
 * level wide at most.
 */
vec4 text2d_blurred_layer(float sigma, float layer)
{
    vec2 size = vec2(textureSize(image_tex, 0));
    vec2 offset = vec2(layer * ngli_v_image_layer_offset, 0.0);
    vec2 pos = (ngli_v_image_uv + offset) * size;
    vec4 rect = (ngli_v_image_rect + offset.xyxy) * size.xyxy;
    /* Texels per em: the images are scaled uniformly */
    float s = sigma * length(dFdx(ngli_v_image_uv) * size) / length(dFdx(ngli_v_em));
    int level = clamp(int(floor(log2(max(s, 1.0)))), 0, 4);
    float cell = exp2(float(level));
    float g = sqrt(max(s * s - cell * cell * (level == 0 ? 1.0 / 12.0 : 1.0 / 6.0), 0.0625 * cell * cell));
    float reach = SLUG_BLUR_REACH * g;
    ivec2 lo = max(ivec2(floor((pos - reach) / cell)), ivec2(floor(rect.xy / cell)));
    ivec2 hi = min(ivec2(floor((pos + reach) / cell)), ivec2(ceil(rect.zw / cell)) - 1);
    hi = min(hi, lo + 15);

    float k = 0.70710678 / g;
    float wx[16];
    float wy[16];
    for (int i = 0; i <= hi.x - lo.x; i++) {
        float x = float(lo.x + i) * cell - pos.x;
        wx[i] = ngli_gauss_share(x, x + cell, k);
    }
    for (int j = 0; j <= hi.y - lo.y; j++) {
        float y = float(lo.y + j) * cell - pos.y;
        wy[j] = ngli_gauss_share(y, y + cell, k);
    }
    vec4 color = vec4(0.0);
    for (int j = 0; j <= hi.y - lo.y; j++)
        for (int i = 0; i <= hi.x - lo.x; i++)
            color += wx[i] * wy[j] * texelFetch(image_tex, lo + ivec2(i, j), level);
    return color;
}

/*
 * Color glyphs keep their colors: the fill paint does not apply to them, but
 * as their foreground color
 */
vec4 ngli_image()
{
    if (ngli_v_image_rect.x < 0.0)
        return vec4(0.0);
    if (ngli_v_part_opacities.w > 0.0) {
        float sigma = text2d_blur_sigma();
        vec4 color = text2d_blurred_layer(sigma, 0.0);
        if (ngli_v_image_layer_offset > 0.0)
            color = text2d_foreground(color, text2d_blurred_layer(sigma, 1.0), text2d_blurred_layer(sigma, 2.0));
        return color;
    }
    /* The fringe of the quad past the image is transparent */
    vec2 inside = step(ngli_v_image_rect.xy, ngli_v_image_uv) * step(ngli_v_image_uv, ngli_v_image_rect.zw);
    vec4 color = texture(image_tex, ngli_v_image_uv);
    if (ngli_v_image_layer_offset > 0.0) {
        vec2 offset = vec2(ngli_v_image_layer_offset, 0.0);
        vec4 black = texture(image_tex, ngli_v_image_uv + offset);
        vec4 white = texture(image_tex, ngli_v_image_uv + 2.0 * offset);
        color = text2d_foreground(color, black, white);
    }
    return color * inside.x * inside.y;
}
