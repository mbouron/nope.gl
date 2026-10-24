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

#include <stdint.h>
#include <string.h>

#include "config.h"

#if HAVE_LCMS2
#include <lcms2.h>
#endif

#include "icc.h"
#include "math_utils.h"
#include "nopegl/nopegl.h"
#include "libnopeutil/utils.h"

#if HAVE_LCMS2
/* RGB → XYZ (D50 PCS) matrix of a matrix-shaper profile, the columns being the colorants */
static int get_colorants(cmsHPROFILE profile, float *dst)
{
    static const cmsTagSignature tags[] = {cmsSigRedColorantTag, cmsSigGreenColorantTag, cmsSigBlueColorantTag};
    NGLI_ALIGNED_MAT(matrix) = NGLI_MAT4_IDENTITY;
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(tags); i++) {
        const cmsCIEXYZ *xyz = cmsReadTag(profile, tags[i]);
        if (!xyz)
            return NGL_ERROR_INVALID_DATA;
        matrix[i * 4 + 0] = (float)xyz->X;
        matrix[i * 4 + 1] = (float)xyz->Y;
        matrix[i * 4 + 2] = (float)xyz->Z;
    }
    memcpy(dst, matrix, sizeof(matrix));
    return 0;
}

static int get_colormap(cmsHPROFILE profile, cmsHPROFILE srgb, struct ngli_colormap *colormap)
{
    /*
     * Matrix-shaper RGB profiles only: the conversion to sRGB (relative
     * colorimetric) is the profile curves, then the matrix to sRGB
     */
    if (cmsGetColorSpace(profile) != cmsSigRgbData)
        return NGL_ERROR_UNSUPPORTED;

    if (cmsGetPCS(profile) != cmsSigXYZData)
        return NGL_ERROR_UNSUPPORTED;

    if (!cmsIsMatrixShaper(profile))
        return NGL_ERROR_UNSUPPORTED;

    if (cmsIsCLUT(profile, INTENT_RELATIVE_COLORIMETRIC, LCMS_USED_AS_INPUT))
        return NGL_ERROR_UNSUPPORTED;

    NGLI_ALIGNED_MAT(rgb2xyz);
    NGLI_ALIGNED_MAT(srgb2xyz);
    int ret = get_colorants(profile, rgb2xyz);
    if (ret < 0)
        return ret;
    ret = get_colorants(srgb, srgb2xyz);
    if (ret < 0)
        return ret;

    NGLI_ALIGNED_MAT(xyz2srgb);
    ngli_mat4_inverse(xyz2srgb, srgb2xyz);
    ngli_mat4_mul(colormap->matrix.m, xyz2srgb, rgb2xyz);

    static const cmsTagSignature tags[] = {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
    for (size_t c = 0; c < NGLI_ARRAY_SIZE(tags); c++) {
        const cmsToneCurve *curve = cmsReadTag(profile, tags[c]);
        if (!curve)
            return NGL_ERROR_INVALID_DATA;
        for (int i = 0; i < NGLI_COLORMAP_CURVE_SIZE; i++)
            colormap->curves[i][c] = cmsEvalToneCurveFloat(curve, (float)i / (NGLI_COLORMAP_CURVE_SIZE - 1));
    }
    for (int i = 0; i < NGLI_COLORMAP_CURVE_SIZE; i++)
        colormap->curves[i][3] = 1.f;

    return 0;
}
#endif

int ngli_icc_get_colormap(const uint8_t *data, size_t size, struct ngli_colormap *colormap)
{
#if HAVE_LCMS2
    if (size > UINT32_MAX)
        return NGL_ERROR_INVALID_DATA;

    cmsHPROFILE profile = cmsOpenProfileFromMem(data, (cmsUInt32Number)size);
    if (!profile)
        return NGL_ERROR_INVALID_DATA;
    cmsHPROFILE srgb = cmsCreate_sRGBProfile();
    if (!srgb) {
        cmsCloseProfile(profile);
        return NGL_ERROR_MEMORY;
    }

    int ret = get_colormap(profile, srgb, colormap);
    cmsCloseProfile(srgb);
    cmsCloseProfile(profile);
    return ret;
#else
    return NGL_ERROR_UNSUPPORTED;
#endif
}
