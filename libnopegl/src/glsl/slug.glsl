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

vec2 SlugRender(vec2 renderCoord, vec4 bandTransform, ivec4 glyphData, bool needDist, bool evenOdd)
{
    vec2 emsPerPixel = fwidth(renderCoord);
    vec2 pixelsPerEm = 1.0 / emsPerPixel;

    ivec2 bandMax = glyphData.zw;
    bandMax.y &= 0x00FF;

    ivec2 bandIndex = clamp(ivec2(renderCoord * bandTransform.xy + bandTransform.zw), ivec2(0, 0), bandMax);
    ivec2 glyphLoc = glyphData.xy;

    float xcov = 0.0;
    float xwgt = 0.0;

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

        if (hstart ? min(min(p12.x, p12.z), p3.x) * pixelsPerEm.x > 0.5
                   : max(max(p12.x, p12.z), p3.x) * pixelsPerEm.x < -0.5)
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
            }

            if (code > 1U)
            {
                xcov -= cov.y;
                xwgt = max(xwgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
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

        if (vstart ? min(min(p12.y, p12.w), p3.y) * pixelsPerEm.y > 0.5
                   : max(max(p12.y, p12.w), p3.y) * pixelsPerEm.y < -0.5)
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
            }

            if (code > 1U)
            {
                ycov += cov.y;
                ywgt = max(ywgt, clamp(1.0 - abs(r.y) * 2.0, 0.0, 1.0));
            }
        }
    }

    if (vstart)
        ycov = -ycov;

    if (evenOdd) {
        xcov = EvenOddCoverage(xcov);
        ycov = EvenOddCoverage(ycov);
    }
    float coverage = CalcCoverage(xcov, ycov, xwgt, ywgt);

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
