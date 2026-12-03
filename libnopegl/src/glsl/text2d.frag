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
 * Coverages of the glyph fill and stroke, in em. The inside and outside stroke
 * alignments keep the part of a centered stroke of twice the width inside or
 * outside the fill. The effects scale the composite with their opacity and
 * the anti-aliased coverage of their clip window.
 */
ngli_coverage_info ngli_coverage()
{
    /* The glyph decides: the branches are uniform over its quad */
    float fill = 0.0;
    if (ngli_v_fill_glyph.z >= 0)
        fill = SlugRender(ngli_v_em, ngli_v_fill_band, ngli_v_fill_glyph, false, false, ngli_supersample != 0).x;

    float stroke = 0.0;
    if (ngli_has_stroke != 0 && ngli_v_stroke_glyph.z >= 0) {
        stroke = SlugStroke(ngli_v_em, ngli_v_stroke_band, ngli_v_stroke_glyph, ngli_v_hw);
        if (ngli_stroke_alignment == 0)
            stroke *= fill;
        else if (ngli_stroke_alignment == 2)
            stroke *= 1.0 - fill;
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
 * Color glyphs keep their colors: the fill paint does not apply to them, but
 * as their foreground color, from their layers painted with a transparent, an
 * opaque black and an opaque white foreground
 */
vec4 ngli_image()
{
    if (ngli_v_image_rect.x < 0.0)
        return vec4(0.0);
    /* The fringe of the quad past the image is transparent */
    vec2 inside = step(ngli_v_image_rect.xy, ngli_v_image_uv) * step(ngli_v_image_uv, ngli_v_image_rect.zw);
    vec4 color = texture(image_tex, ngli_v_image_uv);
    if (ngli_v_image_layer_offset > 0.0) {
        vec2 offset = vec2(ngli_v_image_layer_offset, 0.0);
        vec4 black = texture(image_tex, ngli_v_image_uv + offset);
        vec4 white = texture(image_tex, ngli_v_image_uv + 2.0 * offset);
        /* The foreground per channel: the weights of the white layer, of the black one, the rest */
        vec4 foreground = ngli_premultiplied_fill();
        color = color * (1.0 - foreground.a) + black * (foreground.a - foreground) + white * foreground;
    }
    return color * inside.x * inside.y;
}
