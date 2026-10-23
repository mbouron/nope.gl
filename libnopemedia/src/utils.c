/*
 * This file is part of nope.media.
 *
 * Copyright (c) 2015 Stupeflix
 *
 * nope.media is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * nope.media is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with nope.media; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA
 */

#include <math.h>
#include <string.h>

#include <libavutil/dict.h>
#include <libavutil/display.h>
#include <libavutil/error.h>

#include "nopemedia/nopemedia.h"
#include "internal.h"

static const struct {
    enum AVPixelFormat ff;
    enum nmd_pixel_format nmd;
} pix_fmts_mapping[] = {
    {AV_PIX_FMT_MEDIACODEC,   NMD_PIXFMT_MEDIACODEC},
    {AV_PIX_FMT_VAAPI,        NMD_PIXFMT_VAAPI},
    {AV_PIX_FMT_VIDEOTOOLBOX, NMD_PIXFMT_VT},
    {AV_PIX_FMT_BGRA,         NMD_PIXFMT_BGRA},
    {AV_PIX_FMT_RGBA,         NMD_PIXFMT_RGBA},
    {AV_PIX_FMT_NV12,         NMD_PIXFMT_NV12},
    {AV_PIX_FMT_YUV420P,      NMD_PIXFMT_YUV420P},
    {AV_PIX_FMT_YUVJ420P,     NMD_PIXFMT_YUV420P},
    {AV_PIX_FMT_YUV422P,      NMD_PIXFMT_YUV422P},
    {AV_PIX_FMT_YUVJ422P,     NMD_PIXFMT_YUV422P},
    {AV_PIX_FMT_YUV444P,      NMD_PIXFMT_YUV444P},
    {AV_PIX_FMT_YUVJ444P,     NMD_PIXFMT_YUV444P},
    {AV_PIX_FMT_P010LE,       NMD_PIXFMT_P010LE},
    {AV_PIX_FMT_YUV420P10LE,  NMD_PIXFMT_YUV420P10LE},
    {AV_PIX_FMT_YUV422P10LE,  NMD_PIXFMT_YUV422P10LE},
    {AV_PIX_FMT_YUV444P10LE,  NMD_PIXFMT_YUV444P10LE},
};

static const struct {
    enum AVSampleFormat ff;
    enum nmd_pixel_format nmd;
} smp_fmts_mapping[] = {
    {AV_SAMPLE_FMT_FLT,       NMD_SMPFMT_FLT},
};

enum AVPixelFormat nmdi_pix_fmts_nmd2ff(enum nmd_pixel_format pix_fmt)
{
    for (size_t i = 0; i < FF_ARRAY_ELEMS(pix_fmts_mapping); i++)
        if (pix_fmts_mapping[i].nmd == pix_fmt)
            return pix_fmts_mapping[i].ff;
    return AV_PIX_FMT_NONE;
}

enum nmd_pixel_format nmdi_pix_fmts_ff2nmd(enum AVPixelFormat pix_fmt)
{
    for (size_t i = 0; i < FF_ARRAY_ELEMS(pix_fmts_mapping); i++)
        if (pix_fmts_mapping[i].ff == pix_fmt)
            return pix_fmts_mapping[i].nmd;
    return -1;
}

enum nmd_pixel_format nmdi_smp_fmts_ff2nmd(enum AVSampleFormat smp_fmt)
{
    for (size_t i = 0; i < FF_ARRAY_ELEMS(smp_fmts_mapping); i++)
        if (smp_fmts_mapping[i].ff == smp_fmt)
            return smp_fmts_mapping[i].nmd;
    return -1;
}


void nmdi_update_dimensions(int *width, int *height, int max_pixels)
{
    if (max_pixels) {
        const int w = *width;
        const int h = *height;
        const int t = w * h;
        if (t > max_pixels) {
            const double f = sqrt((double)max_pixels / t);
            *width  = (int)(w * f) & ~1;
            *height = (int)(h * f) & ~1;
        }
    }
}

int nmdi_is_image_brand(const char *brand)
{
    static const char * const image_brands[] = {"heic", "heix", "heim", "heis", "mif1", "mif2", "avif"};
    for (size_t i = 0; i < FF_ARRAY_ELEMS(image_brands); i++)
        if (!memcmp(brand, image_brands[i], 4))
            return 1;
    return 0;
}

const char *nmdi_get_orientation_filters(const int32_t *matrix, int *transpose)
{
    double theta = -round(av_display_rotation_get(matrix));
    theta -= 360. * floor(theta / 360. + 0.9 / 360.);
    *transpose = fabs(theta - 90.) < 1. || fabs(theta - 270.) < 1.;
    if (fabs(theta - 90.) < 1.)
        return matrix[3] > 0 ? "transpose=cclock_flip" : "transpose=clock";
    if (fabs(theta - 180.) < 1.) {
        if (matrix[0] < 0)
            return matrix[4] < 0 ? "hflip,vflip" : "hflip";
        return matrix[4] < 0 ? "vflip" : NULL;
    }
    if (fabs(theta - 270.) < 1.)
        return matrix[3] < 0 ? "transpose=clock_flip" : "transpose=cclock";
    if (fabs(theta) < 1. && matrix[4] < 0)
        return "vflip";
    return NULL;
}

int nmdi_set_input_options(const char **filename, AVDictionary **opts)
{
    if (strncmp(*filename, "fd:", 3))
        return 0;

    int fd;
    if (sscanf(*filename, "fd:%d", &fd) != 1)
        return AVERROR(EINVAL);
    int ret = av_dict_set_int(opts, "fd", fd, 0);
    if (ret < 0)
        return ret;
    *filename = "fd:";
    return 0;
}
