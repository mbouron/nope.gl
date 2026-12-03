/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2018 Inigo Quilez
 * Copyright 2017 Eric Lengyel.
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
 *
 * Adapted from the Slug algorithm reference implementation by Eric Lengyel
 * (MIT license). Coverage and root classification (section 2):
 * https://jcgt.org/published/0006/02/02/paper.pdf
 */

#include gaussian.glsl

#define kLogBandTextureWidth 12

/*
 * Refine a closest-point candidate by solving dot(B(t), B'(t)) = 0 for
 * B(t) = p0 + c*t + a*t^2. Keep t within the curve.
 */
float BezierClosestNewton(vec2 p0, vec2 c, vec2 a, float t)
{
    for (int i = 0; i < 3; i++) {
        vec2 pt = p0 + (c + a * t) * t;
        vec2 dt = c + 2.0 * a * t;
        float f = dot(pt, dt);
        float df = dot(dt, dt) + 2.0 * dot(pt, a);
        if (df > 0.0)
            t = clamp(t - f / df, 0.0, 1.0);
    }
    return t;
}

/*
 * Closest point to the origin, using Inigo Quilez's sdBezier():
 * https://iquilezles.org/articles/distfunctions2d/
 *
 * Newton iterations refine the analytic solution in single precision. For
 * nearly straight curves, start from the chord projection to avoid the
 * ill-conditioned cubic. a is the second difference computed on the CPU.
 * Distances use the control points' coordinate units.
 */
vec2 BezierClosestPoint(vec2 p0, vec2 p1, vec2 p2, vec2 a)
{
    vec2 c = 2.0 * (p1 - p0);
    vec2 e = p2 - p0;
    float ee = dot(e, e);
    if (dot(a, a) <= 1e-4 * ee) {
        if (ee == 0.0)
            return p0;
        float t = BezierClosestNewton(p0, c, a, clamp(-dot(p0, e) / ee, 0.0, 1.0));
        return p0 + (c + a * t) * t;
    }

    vec2 b1 = p1 - p0;
    float kk = 1.0 / dot(a, a);
    float kx = kk * dot(b1, a);
    float ky = kk * (2.0 * dot(b1, b1) + dot(p0, a)) / 3.0;
    float kz = kk * dot(p0, b1);

    float p = ky - kx * kx;
    float q = kx * (2.0 * kx * kx - 3.0 * ky) + kz;
    float p3 = p * p * p;
    float h = q * q + 4.0 * p3;

    if (h >= 0.0) {
        h = sqrt(h);
        vec2 x = (vec2(h, -h) - q) / 2.0;
        vec2 uv = sign(x) * pow(abs(x), vec2(1.0 / 3.0));
        float t = BezierClosestNewton(p0, c, a, clamp(uv.x + uv.y - kx, 0.0, 1.0));
        return p0 + (c + a * t) * t;
    }
    float z = sqrt(-p);
    float v = acos(clamp(q / (p * z * 2.0), -1.0, 1.0)) / 3.0;
    float m = cos(v);
    float n = sin(v) * 1.732050808;
    float t1 = BezierClosestNewton(p0, c, a, clamp((m + m) * z - kx, 0.0, 1.0));
    float t2 = BezierClosestNewton(p0, c, a, clamp((-n - m) * z - kx, 0.0, 1.0));
    vec2 dp1 = p0 + (c + a * t1) * t1;
    vec2 dp2 = p0 + (c + a * t2) * t2;
    return dot(dp1, dp1) < dot(dp2, dp2) ? dp1 : dp2;
}

/* Unsigned distance from the origin to a quadratic curve */
float udBezier(vec2 p0, vec2 p1, vec2 p2, vec2 a)
{
    return length(BezierClosestPoint(p0, p1, p2, a));
}

uint CalcRootCode(float y1, float y2, float y3)
{
    uint i1 = floatBitsToUint(y1) >> 31U;
    uint i2 = floatBitsToUint(y2) >> 30U;
    uint i3 = floatBitsToUint(y3) >> 29U;

    uint shift = (i2 & 2U) | (i1 & ~2U);
    shift = (i3 & 4U) | (shift & ~4U);

    return ((0x2E74U >> shift) & 0x0101U);
}

/*
 * Roots of a*t^2 - 2*b*t + y0 = 0. Preserve the order (b-d)/a, (b+d)/a
 * because CalcRootCode() assigns a winding contribution to each root.
 * Compute the root of smaller magnitude as y0/q to avoid cancellation.
 * See Kahan, section 1 (A = a, B = b, C = y0):
 * https://people.eecs.berkeley.edu/~wkahan/Qdrtcs.pdf#page=2
 */
vec2 SolveCurveRoots(float y0, float b, float a)
{
    if (abs(a) < 1.0 / 65536.0) {
        float t = y0 * 0.5 / b;
        return vec2(t, t);
    }
    float d = sqrt(max(b * b - a * y0, 0.0));
    float q = b >= 0.0 ? b + d : b - d;
    float r = q != 0.0 ? y0 / q : 0.0;
    return b >= 0.0 ? vec2(r, q / a) : vec2(q / a, r);
}

vec2 SolveHorizPoly(vec4 p12, vec2 a)
{
    vec2 b = p12.xy - p12.zw;
    vec2 t = SolveCurveRoots(p12.y, b.y, a.y);
    return vec2((a.x * t.x - b.x * 2.0) * t.x + p12.x, (a.x * t.y - b.x * 2.0) * t.y + p12.x);
}

vec2 SolveVertPoly(vec4 p12, vec2 a)
{
    vec2 b = p12.xy - p12.zw;
    vec2 t = SolveCurveRoots(p12.x, b.x, a.x);
    return vec2((a.y * t.x - b.y * 2.0) * t.x + p12.y, (a.y * t.y - b.y * 2.0) * t.y + p12.y);
}

ivec2 CalcBandLoc(ivec2 glyphLoc, int offset)
{
    ivec2 bandLoc = ivec2(glyphLoc.x + offset, glyphLoc.y);
    bandLoc.y += bandLoc.x >> kLogBandTextureWidth;
    bandLoc.x &= (1 << kLogBandTextureWidth) - 1;
    return bandLoc;
}

/*
 * Even-odd fill rule: the fractional winding number folded into [0, 1], so an
 * edge between winding 1 and 2 is covered like an edge between 1 and 0.
 */
float EvenOddCoverage(float w)
{
    return abs(w - 2.0 * round(w * 0.5));
}

float CalcCoverage(float xcov, float ycov, float xwgt, float ywgt)
{
    float coverage = max(abs(xcov * xwgt + ycov * ywgt) / max(xwgt + ywgt, 1.0 / 65536.0), min(abs(xcov), abs(ycov)));
    return clamp(coverage, 0.0, 1.0);
}

float minDistFromBand(ivec2 glyphLoc, ivec2 bandLoc, vec2 renderCoord)
{
    vec4 bandData = texelFetch(band_tex, bandLoc, 0);
    int count = int(bandData.x);
    ivec2 hBandLoc = CalcBandLoc(glyphLoc, int(bandData.y));
    float md = 1e10;
    for (int i = 0; i < count; i++) {
        vec4 clocData = texelFetch(band_tex, ivec2(hBandLoc.x + i, hBandLoc.y), 0);
        ivec2 curveLoc = ivec2(clocData.xy);
        vec4 p12 = texelFetch(curve_tex, curveLoc, 0) - vec4(renderCoord, renderCoord);
        vec4 t1 = texelFetch(curve_tex, ivec2(curveLoc.x + 1, curveLoc.y), 0);
        md = min(md, udBezier(p12.xy, p12.zw, t1.xy - renderCoord, t1.zw));
    }
    return md;
}

/* The two smallest of the distances kept in nearest and of d */
vec2 KeepNearest(vec2 nearest, float d)
{
    return d < nearest.x ? vec2(d, nearest.x) : vec2(nearest.x, min(nearest.y, d));
}

/*
 * Coverage of the pixel around renderCoord, pixelsPerEm being the pixels per
 * render unit, and the weight of its supersampling: the coverage of a ray
 * resolves a single edge, so the weight is 1 when a second edge crosses a ray
 * within a pixel of the fragment, fading out to 0 at 1.25 pixels for the
 * coverage to stay continuous. The rays walk the curves up to reach pixels
 * behind the fragment: past half a pixel, they only count for the weight.
 */
vec2 SlugCoverage(vec2 renderCoord, vec2 pixelsPerEm, vec4 bandTransform, ivec4 glyphData, bool evenOdd, float reach)
{
    ivec2 bandMax = glyphData.zw;
    bandMax.y &= 0x00FF;

    ivec2 bandIndex = clamp(ivec2(renderCoord * bandTransform.xy + bandTransform.zw), ivec2(0, 0), bandMax);
    ivec2 glyphLoc = glyphData.xy;

    float xcov = 0.0;
    float xwgt = 0.0;
    vec2 xnear = vec2(1e10);

    /*
     * Cast left below the band split, right otherwise. Each list starts
     * with the farthest curves so traversal can stop past the fragment.
     */
    vec4 hbandData = texelFetch(band_tex, ivec2(glyphLoc.x + bandIndex.y, glyphLoc.y), 0);
    int hcount = int(hbandData.x);
    bool hstart = renderCoord.x < hbandData.w;
    ivec2 hbandLoc = CalcBandLoc(glyphLoc, int(hstart ? hbandData.z : hbandData.y));

    for (int curveIndex = 0; curveIndex < hcount; curveIndex++)
    {
        vec4 clocData = texelFetch(band_tex, ivec2(hbandLoc.x + curveIndex, hbandLoc.y), 0);
        ivec2 curveLoc = ivec2(clocData.xy);

        vec4 p12 = texelFetch(curve_tex, curveLoc, 0) - vec4(renderCoord, renderCoord);
        vec4 t1 = texelFetch(curve_tex, ivec2(curveLoc.x + 1, curveLoc.y), 0);
        vec2 p3 = t1.xy - renderCoord;

        if (hstart ? min(min(p12.x, p12.z), p3.x) * pixelsPerEm.x > reach
                   : max(max(p12.x, p12.z), p3.x) * pixelsPerEm.x < -reach)
            break;

        uint code = CalcRootCode(p12.y, p12.w, p3.y);
        if (code != 0U)
        {
            vec2 r = SolveHorizPoly(p12, t1.zw) * pixelsPerEm.x;
            vec2 cov = clamp(hstart ? 0.5 - r : r + 0.5, 0.0, 1.0);

            if ((code & 1U) != 0U)
            {
                xcov += cov.x;
                xwgt = max(xwgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));
                xnear = KeepNearest(xnear, abs(r.x));
            }

            if (code > 1U)
            {
                xcov -= cov.y;
                xwgt = max(xwgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
                xnear = KeepNearest(xnear, abs(r.y));
            }
        }
    }

    /*
     * Reversing the ray reverses the winding contribution of a closed contour.
     */
    if (hstart)
        xcov = -xcov;

    float ycov = 0.0;
    float ywgt = 0.0;
    vec2 ynear = vec2(1e10);

    /* Apply the same choice along the vertical ray */
    vec4 vbandData = texelFetch(band_tex, ivec2(glyphLoc.x + bandMax.y + 1 + bandIndex.x, glyphLoc.y), 0);
    int vcount = int(vbandData.x);
    bool vstart = renderCoord.y < vbandData.w;
    ivec2 vbandLoc = CalcBandLoc(glyphLoc, int(vstart ? vbandData.z : vbandData.y));

    for (int curveIndex = 0; curveIndex < vcount; curveIndex++)
    {
        vec4 clocData = texelFetch(band_tex, ivec2(vbandLoc.x + curveIndex, vbandLoc.y), 0);
        ivec2 curveLoc = ivec2(clocData.xy);

        vec4 p12 = texelFetch(curve_tex, curveLoc, 0) - vec4(renderCoord, renderCoord);
        vec4 t1 = texelFetch(curve_tex, ivec2(curveLoc.x + 1, curveLoc.y), 0);
        vec2 p3 = t1.xy - renderCoord;

        if (vstart ? min(min(p12.y, p12.w), p3.y) * pixelsPerEm.y > reach
                   : max(max(p12.y, p12.w), p3.y) * pixelsPerEm.y < -reach)
            break;

        uint code = CalcRootCode(p12.x, p12.z, p3.x);
        if (code != 0U)
        {
            vec2 r = SolveVertPoly(p12, t1.zw) * pixelsPerEm.y;
            vec2 cov = clamp(vstart ? 0.5 - r : r + 0.5, 0.0, 1.0);

            if ((code & 1U) != 0U)
            {
                ycov -= cov.x;
                ywgt = max(ywgt, clamp(1.0 - abs(r.x) * 2.0, 0.0, 1.0));
                ynear = KeepNearest(ynear, abs(r.x));
            }

            if (code > 1U)
            {
                ycov += cov.y;
                ywgt = max(ywgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
                ynear = KeepNearest(ynear, abs(r.y));
            }
        }
    }

    if (vstart)
        ycov = -ycov;

    if (evenOdd) {
        xcov = EvenOddCoverage(xcov);
        ycov = EvenOddCoverage(ycov);
    }
    return vec2(CalcCoverage(xcov, ycov, xwgt, ywgt), 1.0 - smoothstep(1.0, 1.25, min(xnear.y, ynear.y)));
}

vec2 SlugRender(vec2 renderCoord, vec4 bandTransform, ivec4 glyphData, bool needDist, bool evenOdd, bool supersample)
{
    vec2 emsPerPixel = fwidth(renderCoord);
    vec2 pixelsPerEm = 1.0 / emsPerPixel;

    ivec2 bandMax = glyphData.zw;
    bandMax.y &= 0x00FF;
    ivec2 glyphLoc = glyphData.xy;

    /*
     * Supersampled, where two edges are near the fragment: the mean coverage
     * of the quarters of the pixel, half a pixel wide each
     */
    vec2 pixel = SlugCoverage(renderCoord, pixelsPerEm, bandTransform, glyphData, evenOdd, supersample ? 1.25 : 0.5);
    float coverage = pixel.x;
    if (supersample && pixel.y > 0.0) {
        const vec2 quarters[] = vec2[](vec2(-0.25, -0.25), vec2(0.25, -0.25), vec2(-0.25, 0.25), vec2(0.25, 0.25));
        float quarterCoverage = 0.0;
        for (int i = 0; i < 4; i++) {
            vec2 quarterCoord = renderCoord + quarters[i] * emsPerPixel;
            quarterCoverage += SlugCoverage(quarterCoord, 2.0 * pixelsPerEm, bandTransform, glyphData, evenOdd, 0.5).x;
        }
        coverage = mix(coverage, 0.25 * quarterCoverage, pixel.y);
    }

    float minDist = 1e10;
    if (needDist) {
        /*
         * Effects need the distance to the whole outline, including curves
         * outside the fragment's bands.
         */
        for (int i = 0; i <= bandMax.y; i++) {
            ivec2 bandLoc = ivec2(glyphLoc.x + i, glyphLoc.y);
            minDist = min(minDist, minDistFromBand(glyphLoc, bandLoc, renderCoord));
        }
        int vBandBase = bandMax.y + 1;
        for (int i = 0; i <= bandMax.x; i++) {
            ivec2 bandLoc = ivec2(glyphLoc.x + vBandBase + i, glyphLoc.y);
            minDist = min(minDist, minDistFromBand(glyphLoc, bandLoc, renderCoord));
        }
    }

    float sign = coverage > 0.5 ? 1.0 : -1.0;
    return vec2(coverage, sign * minDist);
}

/*
 * Strokes: the maximum coverage of the stroke elements (curve bands, disks,
 * convex polygons) of the grid cells around the fragment.
 */

/*
 * Anti-aliased coverage on the inner side of an edge on the stroke boundary,
 * sd being the signed distance to it (positive inside) along the unit normal
 * n, in render units; dx and dy are the render coordinates derivatives.
 */
float StrokeEdge(float sd, vec2 n, vec2 dx, vec2 dy)
{
    float units_per_pixel = length(vec2(dot(n, dx), dot(n, dy)));
    return clamp(sd / max(units_per_pixel, 1e-20) + 0.5, 0.0, 1.0);
}

/*
 * Side of the normal at p0 of the unit tangent t, where elements meet inside
 * the stroke: the elements on both sides evaluate this same expression on
 * the same point and tangent, negated on one side, so that they always cover
 * the normal together, whatever the rounding.
 */
float StrokeSeam(vec2 p0, vec2 t)
{
    return dot(-p0, t);
}

/*
 * Bevel of a join at the origin from the tangent ta to the tangent tb: the
 * side of the line between the ends of the outer edges, at hw cos(turn / 2)
 * from the vertex, d being the position relative to the vertex.
 */
float StrokeBevel(vec2 d, vec2 ta, vec2 tb, float hw, vec2 dx, vec2 dy)
{
    float side = ta.x * tb.y - ta.y * tb.x > 0.0 ? -1.0 : 1.0;
    vec2 n = normalize(side * vec2(-ta.y - tb.y, ta.x + tb.x));
    float dist = hw * sqrt(max((1.0 + dot(ta, tb)) * 0.5, 0.0));
    return StrokeEdge(dist - dot(d, n), n, dx, dy);
}

/* Coverage past the normal at p0 of the end of a curve with tangent t */
float StrokeEnd(vec2 p0, vec2 t, vec2 tj, uint soft, uint bevel, float hw, vec2 dx, vec2 dy)
{
    if (bevel != 0U)
        return StrokeBevel(-p0, t, tj, hw, dx, dy);
    float side = -StrokeSeam(p0, t);
    return soft != 0U ? StrokeEdge(side, t, dx, dy) : step(0.0, side);
}

/*
 * A soft edge near a curve (point, angle of its outward tangent, distance
 * along the path), applied within a pixel of the curve that does not hold it
 * (path2d_stroke.h)
 */
float StrokeNearEdge(vec4 edge, vec2 renderCoord, vec2 dx, vec2 dy)
{
    if (edge.w <= 0.0)
        return 1.0;
    vec2 t = vec2(cos(edge.z), sin(edge.z));
    float units_per_pixel = length(vec2(dot(t, dx), dot(t, dy)));
    if (edge.w > units_per_pixel)
        return 1.0;
    return StrokeEdge(dot(edge.xy - renderCoord, t), t, dx, dy);
}

float StrokeElementCoverage(vec4 t0, vec4 t1, vec4 t2, vec4 t3, vec4 t4, vec4 t5, vec2 renderCoord, vec2 dx,
                            vec2 dy, float hw)
{
    int shape = int(t0.x);
    uint flags = uint(t0.y);
    vec2 p0 = t0.zw - renderCoord;

    if (shape == 0) {
        /*
         * Curve band, between the normals at its ends; the second difference
         * comes from the points before their translation rounds them.
         */
        vec2 p2 = t1.zw - renderCoord;
        vec2 q = BezierClosestPoint(p0, t1.xy - renderCoord, p2, t0.zw - 2.0 * t1.xy + t1.zw);
        float dist = length(q);
        vec2 n = dist > 0.0 ? -q / dist : vec2(1.0, 0.0);
        float coverage = StrokeEdge(hw - dist, n, dx, dy);
        /* The start is the end of the reversed curve */
        coverage *= StrokeEnd(p0, -t2.xy, -t2.zw, flags & 1U, flags & 4U, hw, dx, dy);
        coverage *= StrokeEnd(p2, t3.xy, t3.zw, flags & 2U, flags & 8U, hw, dx, dy);
        coverage *= StrokeNearEdge(t4, renderCoord, dx, dy) * StrokeNearEdge(t5, renderCoord, dx, dy);
        return coverage;
    }

    if (shape == 1) {
        /* Disk */
        float dist = length(p0);
        vec2 n = dist > 0.0 ? -p0 / dist : vec2(1.0, 0.0);
        return StrokeEdge(hw - dist, n, dx, dy);
    }

    if (shape == 2) {
        /*
         * Miter join: the wedge past the end of the curve before and before
         * the start of the curve after, within the outer edges of both
         */
        vec2 ta = t2.xy;
        vec2 tb = t3.xy;
        float coverage = step(0.0, StrokeSeam(p0, ta)) * step(0.0, -StrokeSeam(p0, tb));
        float side = ta.x * tb.y - ta.y * tb.x > 0.0 ? -1.0 : 1.0;
        vec2 na = side * vec2(-ta.y, ta.x);
        vec2 nb = side * vec2(-tb.y, tb.x);
        return coverage * StrokeEdge(hw - dot(-p0, na), na, dx, dy) * StrokeEdge(hw - dot(-p0, nb), nb, dx, dy);
    }

    if (shape == 3) {
        /* Square cap: half a width past the contour end */
        vec2 t = t2.xy;
        vec2 nt = vec2(-t.y, t.x);
        float along = StrokeSeam(p0, t);
        float across = dot(-p0, nt);
        float coverage = step(0.0, along) * StrokeEdge(hw - along, t, dx, dy);
        return coverage * StrokeEdge(hw - abs(across), across >= 0.0 ? nt : -nt, dx, dy);
    }

    /* Axis aligned square */
    vec2 d = -p0;
    return StrokeEdge(hw - abs(d.x), vec2(1.0, 0.0), dx, dy) * StrokeEdge(hw - abs(d.y), vec2(0.0, 1.0), dx, dy);
}

/*
 * Whether the element of the first two texels t0 and t1 can cover the
 * fragment, fringe being its reach: its bounds are those of the elements in
 * the cells (slug.c), the miter joins aside, their tips depending on the
 * tangents.
 */
bool StrokeElementReaches(vec4 t0, vec4 t1, vec2 renderCoord, vec2 fringe, float hw)
{
    int shape = int(t0.x);
    if (shape == 2)
        return true;
    vec2 lo = t0.zw;
    vec2 hi = t0.zw;
    float reach = hw;
    if (shape == 0) {
        lo = min(lo, min(t1.xy, t1.zw));
        hi = max(hi, max(t1.xy, t1.zw));
    } else if (shape > 2) {
        reach *= 1.41421356; /* the box corners */
    }
    return all(greaterThanEqual(renderCoord + fringe, lo - reach)) && all(lessThanEqual(renderCoord - fringe, hi + reach));
}

float SlugStroke(vec2 renderCoord, vec4 cellTransform, ivec4 glyphData, float hw)
{
    vec2 dx = dFdx(renderCoord);
    vec2 dy = dFdy(renderCoord);

    /* The cells within a pixel of the fragment hold every element reaching it */
    vec2 fringe = abs(dx) + abs(dy);
    ivec2 cellMax = glyphData.zw;
    ivec2 c0 = clamp(ivec2(floor((renderCoord - fringe) * cellTransform.xy + cellTransform.zw)), ivec2(0), cellMax);
    ivec2 c1 = clamp(ivec2(floor((renderCoord + fringe) * cellTransform.xy + cellTransform.zw)), ivec2(0), cellMax);

    float coverage = 0.0;
    for (int cy = c0.y; cy <= c1.y; cy++) {
        for (int cx = c0.x; cx <= c1.x; cx++) {
            vec4 cell = texelFetch(band_tex, ivec2(glyphData.x + cy * (cellMax.x + 1) + cx, glyphData.y), 0);
            int count = int(cell.x);
            ivec2 listLoc = CalcBandLoc(glyphData.xy, int(cell.y));
            for (int i = 0; i < count; i++) {
                ivec2 loc = ivec2(texelFetch(band_tex, ivec2(listLoc.x + i, listLoc.y), 0).xy);
                vec4 t0 = texelFetch(curve_tex, loc, 0);
                vec4 t1 = texelFetch(curve_tex, ivec2(loc.x + 1, loc.y), 0);
                if (!StrokeElementReaches(t0, t1, renderCoord, fringe, hw))
                    continue;
                vec4 t2 = texelFetch(curve_tex, ivec2(loc.x + 2, loc.y), 0);
                vec4 t3 = texelFetch(curve_tex, ivec2(loc.x + 3, loc.y), 0);
                vec4 t4 = vec4(-1.0);
                vec4 t5 = vec4(-1.0);
                if (int(t0.x) == 0) {
                    t4 = texelFetch(curve_tex, ivec2(loc.x + 4, loc.y), 0);
                    t5 = texelFetch(curve_tex, ivec2(loc.x + 5, loc.y), 0);
                }
                coverage = max(coverage, StrokeElementCoverage(t0, t1, t2, t3, t4, t5, renderCoord, dx, dy, hw));
            }
        }
    }
    return coverage;
}

/*
 * Blur: the coverage convolved with a Gaussian of standard deviation sigma,
 * past which the reach of a contribution is SLUG_BLUR_REACH sigmas.
 */
#define SLUG_BLUR_REACH 3.5

/* Standard normal distribution and density */
float SlugNormalCdf(float x)
{
    return 0.5 + 0.5 * ngli_erf(x * 0.70710678);
}

float SlugNormalPdf(float x)
{
    return 0.39894228 * exp(-0.5 * x * x);
}

/*
 * Parameter in [ta, tb] where the coordinate c(t) = c0 + 2 (c1 - c0) t + a t^2
 * of a curve, monotonic over [ta, tb], takes the value v
 */
float SlugBlurSolve(float c0, float c1, float a, float v, float ta, float tb)
{
    vec2 r = SolveCurveRoots(c0 - v, c0 - c1, a);
    float mid = 0.5 * (ta + tb);
    return clamp(abs(r.x - mid) < abs(r.y - mid) ? r.x : r.y, ta, tb);
}

/*
 * Integral of Phi(q x) dPhi(y) over the part [ta, tb] of a curve within the
 * reach, Phi being the standard normal distribution, in units of sigma from
 * the fragment: the integrand is smooth along the curve, composite
 * Gauss-Legendre quadrature, two nodes for every 1.5 sigmas of its travel.
 */
float SlugBlurQuadrature(vec2 p0, vec2 c, vec2 a, float ta, float tb, float travel, float q)
{
    int nb = clamp(int(ceil(travel / 1.5)), 1, 10);
    float h = (tb - ta) / float(nb);
    float sum = 0.0;
    for (int i = 0; i < nb; i++) {
        for (int j = 0; j < 2; j++) {
            float t = ta + h * (float(i) + (j == 0 ? 0.21132487 : 0.78867513));
            vec2 p = p0 + (c + a * t) * t;
            sum += SlugNormalCdf(q * p.x) * SlugNormalPdf(p.y) * (c.y + 2.0 * a.y * t);
        }
    }
    return 0.5 * h * sum;
}

/*
 * SlugBlurQuadrature() over the part [ta, tb] of a curve along which both
 * coordinates are monotonic, within the slice [lo, hi] of y: past the reach,
 * Phi(q x) is 1 and the integral the rise of Phi(y), or 0.
 */
float SlugBlurPiece(vec2 p0, vec2 p1, vec2 a, float ta, float tb, float lo, float hi, float q)
{
    vec2 c = 2.0 * (p1 - p0);
    float ya = p0.y + (c.y + a.y * ta) * ta;
    float yb = p0.y + (c.y + a.y * tb) * tb;
    if (ya == yb || max(ya, yb) <= lo || min(ya, yb) >= hi)
        return 0.0;
    float t0 = ya < lo || ya > hi ? SlugBlurSolve(p0.y, p1.y, a.y, ya < lo ? lo : hi, ta, tb) : ta;
    float t1 = yb < lo || yb > hi ? SlugBlurSolve(p0.y, p1.y, a.y, yb < lo ? lo : hi, ta, tb) : tb;

    const float reach = SLUG_BLUR_REACH;
    float xa = q * (p0.x + (c.x + a.x * t0) * t0);
    float xb = q * (p0.x + (c.x + a.x * t1) * t1);
    if (max(xa, xb) <= -reach)
        return 0.0;
    float y0 = p0.y + (c.y + a.y * t0) * t0;
    float y1 = p0.y + (c.y + a.y * t1) * t1;
    if (min(xa, xb) >= reach)
        return SlugNormalCdf(y1) - SlugNormalCdf(y0);
    float n0 = t0;
    float n1 = t1;
    float coverage = 0.0;
    if (max(xa, xb) > reach) {
        float t = SlugBlurSolve(p0.x, p1.x, a.x, q * reach, t0, t1);
        float y = p0.y + (c.y + a.y * t) * t;
        if (xa > xb) {
            coverage = SlugNormalCdf(y) - SlugNormalCdf(y0);
            n0 = t;
        } else {
            coverage = SlugNormalCdf(y1) - SlugNormalCdf(y);
            n1 = t;
        }
    }
    if (min(xa, xb) < -reach) {
        float t = SlugBlurSolve(p0.x, p1.x, a.x, -q * reach, t0, t1);
        if (xa < xb)
            n0 = t;
        else
            n1 = t;
    }

    vec2 pn0 = p0 + (c + a * n0) * n0;
    vec2 pn1 = p0 + (c + a * n1) * n1;
    vec2 d = abs(pn1 - pn0);
    return coverage + SlugBlurQuadrature(p0, c, a, n0, n1, d.x + d.y, q);
}

/*
 * SlugBlurPiece() over a curve, cut at the extrema of its coordinates, or the
 * quadrature over all of it when its control points are within the slice and
 * the reach, its travel within that of its control polygon
 */
float SlugBlurCurve(vec2 p0, vec2 p1, vec2 p2, vec2 a, float lo, float hi, float q)
{
    const float reach = SLUG_BLUR_REACH;
    vec3 x = q * vec3(p0.x, p1.x, p2.x);
    vec3 y = vec3(p0.y, p1.y, p2.y);
    if (min(min(y.x, y.y), y.z) >= lo && max(max(y.x, y.y), y.z) <= hi &&
        min(min(x.x, x.y), x.z) >= -reach && max(max(x.x, x.y), x.z) <= reach) {
        vec2 d = abs(p1 - p0) + abs(p2 - p1);
        return SlugBlurQuadrature(p0, 2.0 * (p1 - p0), a, 0.0, 1.0, d.x + d.y, q);
    }

    vec2 te = vec2(a.x != 0.0 ? (p0.x - p1.x) / a.x : 0.0, a.y != 0.0 ? (p0.y - p1.y) / a.y : 0.0);
    te = clamp(te, 0.0, 1.0);
    float s1 = min(te.x, te.y);
    float s2 = max(te.x, te.y);
    float coverage = 0.0;
    if (s1 > 0.0)
        coverage += SlugBlurPiece(p0, p1, a, 0.0, s1, lo, hi, q);
    if (s2 > s1)
        coverage += SlugBlurPiece(p0, p1, a, s1, s2, lo, hi, q);
    if (s2 < 1.0)
        coverage += SlugBlurPiece(p0, p1, a, s2, 1.0, lo, hi, q);
    return coverage;
}

/*
 * Coverage of a fill (nonzero rule) blurred by a Gaussian of standard
 * deviation sigma, in render units.
 *
 * In units of sigma from the fragment, the separable Gaussian blur is the
 * Gaussian blur along x of each horizontal line, a crossing at x contributing
 * Phi(x), weighted by the density at the height of the line. Integrated over
 * the heights, it is the integral of Phi(x) dPhi(y) along the curves (Green's
 * theorem): unlike the integrand over the heights, which jumps where the
 * lines pass horizontal edges or the tops of round contours, this one is
 * smooth along each curve.
 *
 * Over a closed outline, the integral of dPhi(y) cancels out: Phi(x) can be
 * replaced with Phi(x) - 1 = -Phi(-x). As for the coverage, the curves are
 * walked from the nearer side of the glyph, q being the sign of the walk,
 * with Phi(q x): the curves past the reach on the far side count for
 * nothing, the walk of a band stops at them. The horizontal bands within the
 * reach list a curve in each band it overlaps: it counts in the band of its
 * lowest point, nudged up past the rounding of the band bounds, or the
 * nearest one walked.
 *
 * The curves must bound the shape once and with one orientation: where the
 * contours overlap, the glyph holds the boundary of their union instead
 * (path2d_boundary.h).
 */
float SlugBlur(vec2 renderCoord, float sigma, vec4 bandTransform, ivec4 glyphData)
{
    if (bandTransform.y <= 0.0)
        return 0.0;
    ivec2 bandMax = glyphData.zw;
    bandMax.y &= 0x00FF;
    ivec2 glyphLoc = glyphData.xy;

    const float reach = SLUG_BLUR_REACH;
    float k = 1.0 / sigma;
    float y = renderCoord.y * bandTransform.y + bandTransform.w;
    float bandReach = reach * sigma * bandTransform.y;
    int first = clamp(int(floor(y - bandReach)), 0, bandMax.y);
    int last = clamp(int(floor(y + bandReach)), 0, bandMax.y);
    bool start = renderCoord.x * bandTransform.x + bandTransform.z < 0.5 * float(bandMax.x + 1);
    float q = start ? -1.0 : 1.0;

    float coverage = 0.0;
    for (int band = first; band <= last; band++) {
        vec4 bandData = texelFetch(band_tex, ivec2(glyphLoc.x + band, glyphLoc.y), 0);
        int count = int(bandData.x);
        ivec2 bandLoc = CalcBandLoc(glyphLoc, int(start ? bandData.z : bandData.y));
        for (int i = 0; i < count; i++) {
            ivec2 curveLoc = ivec2(texelFetch(band_tex, ivec2(bandLoc.x + i, bandLoc.y), 0).xy);
            vec4 t0 = texelFetch(curve_tex, curveLoc, 0);
            vec4 t1 = texelFetch(curve_tex, ivec2(curveLoc.x + 1, curveLoc.y), 0);
            vec2 p0 = (t0.xy - renderCoord) * k;
            vec2 p1 = (t0.zw - renderCoord) * k;
            vec2 p2 = (t1.xy - renderCoord) * k;
            vec3 x = q * vec3(p0.x, p1.x, p2.x);
            if (max(max(x.x, x.y), x.z) <= -reach)
                break;
            float lowest = min(min(t0.y, t0.w), t1.y) * bandTransform.y + bandTransform.w;
            float highest = max(max(t0.y, t0.w), t1.y) * bandTransform.y + bandTransform.w;
            int home = int(floor(lowest + 1e-3));
            if (highest < float(home))
                home--;
            if (clamp(home, first, last) != band)
                continue;
            if (max(max(p0.y, p1.y), p2.y) <= -reach || min(min(p0.y, p1.y), p2.y) >= reach)
                continue;
            if (min(min(x.x, x.y), x.z) >= reach)
                coverage += SlugNormalCdf(clamp(p2.y, -reach, reach)) - SlugNormalCdf(clamp(p0.y, -reach, reach));
            else
                coverage += SlugBlurCurve(p0, p1, p2, t1.zw * k, -reach, reach, q);
        }
    }
    return clamp(abs(coverage), 0.0, 1.0);
}
