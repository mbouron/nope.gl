/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2015 Inigo Quilez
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
 * Signed distance to an axis-aligned ellipse centred at the origin with
 * semi-axes (ab.x, ab.y).
 *
 * Reference: https://iquilezles.org/articles/ellipsedist/
 */
float ngli_sdf_ellipse(vec2 p, vec2 ab)
{
    p = abs(p);
    bool s = dot(p / ab, p / ab) > 1.0;
    float w = s
        ? atan(p.y * ab.x, p.x * ab.y)
        : ((ab.x * (p.x - ab.x) < ab.y * (p.y - ab.y)) ? 1.5707963 : 0.0);
    for (int i = 0; i < 5; i++) {
        vec2 cs = vec2(cos(w), sin(w));
        vec2 u  = ab * vec2( cs.x, cs.y);
        vec2 v  = ab * vec2(-cs.y, cs.x);
        w = w + dot(p - u, v) / (dot(p - u, u) + dot(v, v));
    }
    return length(p - ab * vec2(cos(w), sin(w))) * (s ? 1.0 : -1.0);
}

/*
 * Signed distance to a rounded rectangle with per-axis corner radii.
 */
float ngli_sdf_rounded_box(vec2 pos, vec2 half_size, vec2 radius)
{
    if (radius.x == radius.y) {
        vec2 q = abs(pos) - half_size + radius.x;
        return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - radius.x;
    }
    vec2 d = abs(pos) - half_size;
    vec2 q = d + radius;
    if (radius.x > 0.0 && radius.y > 0.0 && q.x > 0.0 && q.y > 0.0)
        return ngli_sdf_ellipse(q, radius);
    return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
}

/*
 * Signed distance in pixels to a rounded rectangle, from the derivatives fw of
 * the position: the rectangle measured in the pixels of each axis, its corners
 * elliptic where the axes scale unevenly.
 */
float ngli_sdf_rounded_box_px(vec2 pos, vec2 half_size, vec2 radius, vec2 fw)
{
    vec2 px = 1.0 / max(fw, vec2(1e-6));
    return ngli_sdf_rounded_box(pos * px, half_size * px, radius * px);
}

/*
 * Half a pixel in the units of ngli_sdf_rounded_box() at pos, from the
 * derivatives fw of the position: across the nearest edge, or along the normal
 * of the nearest corner, whatever the scale of each axis.
 */
float ngli_rounded_box_aa(vec2 pos, vec2 half_size, vec2 radius, vec2 fw)
{
    vec2 r = radius.x > 0.0 && radius.y > 0.0 ? radius : vec2(0.0);
    vec2 q = abs(pos) - half_size + r;
    /* Normal of an elliptic corner: its gradient, (q.x / r.x², q.y / r.y²) */
    vec2 across = q.x > 0.0 && q.y > 0.0 ? normalize(r.x > 0.0 ? q * r.yx * r.yx : q)
                : q.x > q.y               ? vec2(1.0, 0.0)
                :                           vec2(0.0, 1.0);
    return max(length(fw * across) * 0.5, 1e-6);
}

/* Coverage of the fragment, defined by the node */
struct ngli_coverage_info {
    float fill;   /* fill coverage */
    float stroke; /* stroke coverage */
    float alpha;  /* factor of the stroke over fill composite */
};

ngli_coverage_info ngli_coverage();

/*
 * Rounded clip rectangles: each clip is a rounded box evaluated in its own
 * local space: map the canvas-pixel position into that space (inverse of the
 * clip's transform), evaluate the rounded-box SDF and anti-alias the edge over
 * one pixel. The clip region is the intersection of all clips, so we take the
 * minimum coverage.
 */
float ngli_clip_coverage()
{
    float clip_cov = 1.0;
    for (int i = 0; i < ngli_nb_clips; i++) {
        vec4 inv = ngli_clip_inv[i];
        vec4 rc  = ngli_clip_rect[i];
        vec2 rad = ngli_clip_radius[i].xy;
        vec2 dlt = ngli_v_clip_pos - rc.xy;
        vec2 loc = vec2(dot(inv.xy, dlt), dot(inv.zw, dlt));
        float cd  = ngli_sdf_rounded_box(loc, rc.zw, rad);
        float caa = max(fwidth(cd) * 0.5, 1e-6);
        clip_cov = min(clip_cov, 1.0 - smoothstep(-caa, caa, cd));
    }
    return clip_cov;
}

#ifdef NGLI_PAINT_TINT
/*
 * A paint color with a tint painted over it, inside it: on the encoded values,
 * as the paints composite, the tint replaces the fraction of the color its
 * alpha gives. The paint keeps its alpha, straight or premultiplied.
 */
vec4 ngli_apply_tint(vec4 color, vec4 tint, bool premultiplied)
{
    return vec4(color.rgb * (1.0 - tint.a) + tint.rgb * (premultiplied ? color.a : 1.0), color.a);
}
#endif

/* The fill paint color, premultiplied, with the opacity of the paint, recolored and faded by the node */
vec4 ngli_premultiplied_fill()
{
    vec4 color = ngli_color(ngli_fill_fragment_input());
    float opacity = ngli_fill_opacity;
#ifdef NGLI_PAINT_TINT
    color = ngli_apply_tint(color, ngli_fill_tint(), ngli_fill_premult == 0);
    opacity *= ngli_paint_opacities().x;
#endif
    float rgb_scale = (ngli_fill_premult != 0 ? color.a : 1.0) * opacity;
    return vec4(color.rgb * rgb_scale, color.a * opacity);
}

void main()
{
    /* Coverages first: they use derivatives, undefined next to a discarded fragment */
    float clip_cov = ngli_clip_coverage();
    ngli_coverage_info coverage = ngli_coverage();
    if (clip_cov <= 0.0)
        discard;

    float fill_alpha = coverage.fill;
    float stroke_alpha = coverage.stroke;

    vec4 stroke_color = ngli_stroke(ngli_stroke_fragment_input());
    float stroke_opacity = ngli_stroke_opacity;
#ifdef NGLI_PAINT_TINT
    stroke_color = ngli_apply_tint(stroke_color, ngli_stroke_tint(), ngli_stroke_premult == 0);
    stroke_opacity *= ngli_paint_opacities().y;
#endif
    float ol_alpha = stroke_alpha * stroke_color.a * stroke_opacity;

    /* Evaluate the paint wherever the fill contributes, including its AA edge. */
    vec4 fill = vec4(0.0);
    if (fill_alpha > 0.0) {
        fill = ngli_premultiplied_fill() * fill_alpha;
    }

    /*
     * Premultiplied-alpha compositing: stroke over fill.
     * Blending uses ONE, ONE_MINUS_SRC_ALPHA so the output rgb must be
     * premultiplied (rgb *= alpha).  Using straight-alpha mixing would leave
     * non-zero rgb where alpha==0, causing fill color to bleed into
     * transparent pixels outside the shape.
     */
    vec3 fill_rgb = fill.rgb;
    float fill_a = fill.a;
#ifdef NGLI_IMAGE_LAYER
    /* The image of the node with the fill, under the stroke */
    vec4 image = ngli_image();
    fill_rgb += image.rgb;
    fill_a += image.a;
#endif
    float stroke_rgb_scale = (ngli_stroke_premult != 0 ? stroke_color.a : 1.0)
                           * stroke_alpha * stroke_opacity;
    ngl_out_color.rgb = stroke_color.rgb * stroke_rgb_scale + fill_rgb * (1.0 - ol_alpha);
    ngl_out_color.a   = ol_alpha + fill_a * (1.0 - ol_alpha);

    /* Node alpha, global opacity and anti-aliased cascaded clip coverage */
    ngl_out_color *= coverage.alpha * ngli_opacity * clip_cov;
}
