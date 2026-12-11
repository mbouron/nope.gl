/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#include <limits.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#include <lcms2.h>

#include <libavcodec/avcodec.h>
#include <libavfilter/avfilter.h>
#include <libavfilter/buffersink.h>
#include <libavfilter/buffersrc.h>
#include <libavutil/buffer.h>
#include <libavutil/csp.h>
#include <libavutil/dict.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
#include <libavutil/pixdesc.h>
#include <libswscale/swscale.h>

#include "internal.h"

static const int scale_filters[] = {
    [NMD_IMAGE_FILTER_LANCZOS]  = SWS_LANCZOS,
    [NMD_IMAGE_FILTER_BILINEAR] = SWS_BILINEAR,
    [NMD_IMAGE_FILTER_BICUBIC]  = SWS_BICUBIC,
    [NMD_IMAGE_FILTER_AREA]     = SWS_AREA,
};

static int nmd_ret_from_av(int ret)
{
    return ret >= 0 ? NMD_RET_SUCCESS : ret == AVERROR(ENOMEM) ? NMD_ERR_MEMORY : NMD_ERR_GENERIC;
}

static bool check_format(enum nmd_image_format format)
{
    return format == NMD_IMAGE_FORMAT_PNG || format == NMD_IMAGE_FORMAT_JPEG;
}

static bool check_color(int primaries, int trc)
{
    if (primaries == NMD_COL_PRI_UNSPECIFIED && trc == NMD_COL_TRC_UNSPECIFIED)
        return true;

    if (trc != NMD_COL_TRC_IEC61966_2_1)
        return false;

    if (primaries != NMD_COL_PRI_BT709 && primaries != NMD_COL_PRI_SMPTE432)
        return false;

    return true;
}

static bool check_image(const struct nmd_image *image)
{
    if (!image || !image->data)
        return false;

    const int max_width = INT_MAX / 4;
    if (image->width <= 0 || image->width > max_width)
        return false;

    const int min_stride = image->width * 4;
    if (image->stride < min_stride)
        return false;

    const size_t max_height = SIZE_MAX / (size_t)image->stride;
    if (image->height <= 0 || (size_t)image->height > max_height)
        return false;

    if (image->data_size < (size_t)image->stride * image->height)
        return false;

    if (image->pix_fmt != NMD_PIXFMT_RGBA && image->pix_fmt != NMD_PIXFMT_BGRA)
        return false;

    if (image->alpha_mode < NMD_IMAGE_ALPHA_STRAIGHT || image->alpha_mode > NMD_IMAGE_ALPHA_OPAQUE)
        return false;

    return true;
}

static AVFrame *alloc_frame(int width, int height, enum AVPixelFormat format)
{
    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return NULL;

    const uint64_t flags = av_pix_fmt_desc_get(format)->flags;
    const enum AVColorSpace colorspace = flags & AV_PIX_FMT_FLAG_RGB ? AVCOL_SPC_RGB : AVCOL_SPC_SMPTE170M;

    frame->width = width;
    frame->height = height;
    frame->format = format;
    frame->colorspace = colorspace;
    frame->color_range = AVCOL_RANGE_JPEG;
    if (av_frame_get_buffer(frame, 0) < 0)
        av_frame_free(&frame);
    return frame;
}

static int scale_frame(AVFrame *dst, const AVFrame *src, int flags)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src->format);
    struct SwsContext *sws = sws_getContext(src->width, src->height, src->format,
                                            dst->width, dst->height, dst->format,
                                            flags | SWS_FULL_CHR_H_INT | SWS_ACCURATE_RND, NULL, NULL, NULL);
    if (!sws)
        return AVERROR(ENOMEM);

    const int full_range = src->color_range == AVCOL_RANGE_JPEG || (desc->flags & AV_PIX_FMT_FLAG_RGB);
    const int *src_coefficients = sws_getCoefficients(src->colorspace);
    const int *dst_coefficients = sws_getCoefficients(dst->colorspace);
    int ret = sws_setColorspaceDetails(sws, src_coefficients, full_range, dst_coefficients, 1, 0, 1 << 16, 1 << 16);
    if (ret >= 0) {
        ret = sws_scale(sws, (const uint8_t *const *)src->data, src->linesize, 0, src->height, dst->data, dst->linesize);
        if (ret >= 0 && ret != dst->height)
            ret = AVERROR(EINVAL);
    }
    sws_freeContext(sws);
    return ret;
}

/* Filters applying the decoded image orientation (see nmdi_get_orientation_filters()) */
static const char *get_orientation_filters(const AVFrame *frame, int *transpose)
{
    *transpose = 0;
    const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX);
    if (!sd || sd->size < 9 * sizeof(int32_t))
        return NULL;
    return nmdi_get_orientation_filters((const int32_t *)sd->data, transpose);
}

/*
 * Apply orientation to a frame, keeping the same pixel format. The
 * transpositions of the 4:2:2 formats go through a format without chroma
 * subsampling, which libavfilter inserts.
 */
static int apply_orientation(AVFrame **framep, const char *orientation_filters)
{
    AVFrame *frame = *framep;
    AVFrame *filtered = NULL;
    AVFilterContext *buffersrc_ctx = NULL;
    AVFilterContext *buffersink_ctx = NULL;
    AVFilterInOut *outputs = avfilter_inout_alloc();
    AVFilterInOut *inputs = avfilter_inout_alloc();
    AVFilterGraph *graph = avfilter_graph_alloc();
    int ret = 0;
    if (!outputs || !inputs || !graph) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    av_opt_set_int(graph, "threads", 1, 0);

    char args[256];
    snprintf(args, sizeof(args), "video_size=%dx%d:pix_fmt=%s:time_base=1/1:pixel_aspect=1/1",
             frame->width, frame->height, av_get_pix_fmt_name(frame->format));
    ret = avfilter_graph_create_filter(&buffersrc_ctx, avfilter_get_by_name("buffer"), "in", args, NULL, graph);
    if (ret < 0)
        goto end;
    ret = avfilter_graph_create_filter(&buffersink_ctx, avfilter_get_by_name("buffersink"), "out", NULL, NULL, graph);
    if (ret < 0)
        goto end;

    outputs->name = av_strdup("in");
    outputs->filter_ctx = buffersrc_ctx;
    inputs->name = av_strdup("out");
    inputs->filter_ctx = buffersink_ctx;
    if (!outputs->name || !inputs->name) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    snprintf(args, sizeof(args), "sws_flags=+full_chroma_int;%s,format=%s", orientation_filters, av_get_pix_fmt_name(frame->format));
    ret = avfilter_graph_parse_ptr(graph, args, &inputs, &outputs, NULL);
    if (ret < 0)
        goto end;
    ret = avfilter_graph_config(graph, NULL);
    if (ret < 0)
        goto end;

    ret = av_buffersrc_add_frame_flags(buffersrc_ctx, frame, AV_BUFFERSRC_FLAG_KEEP_REF);
    if (ret < 0)
        goto end;
    ret = av_buffersrc_add_frame(buffersrc_ctx, NULL);
    if (ret < 0)
        goto end;
    filtered = av_frame_alloc();
    if (!filtered) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    ret = av_buffersink_get_frame(buffersink_ctx, filtered);
    if (ret < 0)
        goto end;

    /* The same pixels, in another orientation */
    av_frame_remove_side_data(filtered, AV_FRAME_DATA_DISPLAYMATRIX);
    filtered->color_primaries = frame->color_primaries;
    filtered->color_trc = frame->color_trc;
    filtered->colorspace = frame->colorspace;
    filtered->color_range = frame->color_range;
    av_frame_free(framep);
    *framep = filtered;
    filtered = NULL;

end:
    av_frame_free(&filtered);
    avfilter_inout_free(&inputs);
    avfilter_inout_free(&outputs);
    avfilter_graph_free(&graph);
    return ret;
}

static bool frame_is_premultiplied(const AVFrame *frame)
{
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(60, 11, 100)
    return frame->alpha_mode == AVALPHA_MODE_PREMULTIPLIED;
#else
    return false;
#endif
}

/* swscale changes pixel layouts, but does not associate or unassociate alpha. */
static void convert_alpha(AVFrame *dst, const AVFrame *src, bool unpremultiply)
{
    const bool swap_rb = src->format != dst->format;
    for (int y = 0; y < src->height; y++) {
        const uint8_t *s = src->data[0] + (ptrdiff_t)y * src->linesize[0];
        uint8_t *d = dst->data[0] + (ptrdiff_t)y * dst->linesize[0];
        for (int x = 0; x < src->width; x++, s += 4, d += 4) {
            const uint32_t a = s[3];
            if (a == 255 && !swap_rb) {
                if (d != s)
                    memcpy(d, s, 4);
                continue;
            }
            if (a == 0) {
                memset(d, 0, 4);
                continue;
            }
            for (int c = 0; c < 3; c++) {
                const uint32_t v = s[swap_rb && c != 1 ? 2 - c : c];
                const uint32_t color = unpremultiply ? (v * 255 + a / 2) / a : (v * a + 127) / 255;
                d[c] = (uint8_t)FFMIN(color, 255);
            }
            d[3] = (uint8_t)a;
        }
    }
}

static bool matching_colorants(cmsHPROFILE a, cmsHPROFILE b)
{
    const cmsTagSignature tags[] = {
        cmsSigRedColorantTag, cmsSigGreenColorantTag, cmsSigBlueColorantTag, cmsSigMediaWhitePointTag,
    };
    for (size_t i = 0; i < FF_ARRAY_ELEMS(tags); i++) {
        const cmsCIEXYZ *ca = cmsReadTag(a, tags[i]);
        const cmsCIEXYZ *cb = cmsReadTag(b, tags[i]);
        /* Allow rounding differences in the stored D50 colorants. */
        if (!ca || !cb || fabs(ca->X - cb->X) > 0.001 ||
            fabs(ca->Y - cb->Y) > 0.001 || fabs(ca->Z - cb->Z) > 0.001)
            return false;
    }
    return true;
}

static cmsHPROFILE create_profile(cmsContext ctx, enum AVColorPrimaries primaries, cmsToneCurve *curve)
{
    const AVColorPrimariesDesc *desc = av_csp_primaries_desc_from_id(primaries);
    if (!desc)
        return NULL;
    const cmsCIExyY white = {av_q2d(desc->wp.x), av_q2d(desc->wp.y), 1.0};
    const cmsCIExyYTRIPLE colors = {
        {av_q2d(desc->prim.r.x), av_q2d(desc->prim.r.y), 1.0},
        {av_q2d(desc->prim.g.x), av_q2d(desc->prim.g.y), 1.0},
        {av_q2d(desc->prim.b.x), av_q2d(desc->prim.b.y), 1.0},
    };
    cmsToneCurve *curves[] = {curve, curve, curve};
    return cmsCreateRGBProfileTHR(ctx, &white, &colors, curves);
}

static bool has_srgb_transfer(cmsHPROFILE profile, const cmsToneCurve *srgb)
{
    const cmsTagSignature tags[] = {cmsSigRedTRCTag, cmsSigGreenTRCTag, cmsSigBlueTRCTag};
    for (size_t i = 0; i < FF_ARRAY_ELEMS(tags); i++) {
        const cmsToneCurve *curve = cmsReadTag(profile, tags[i]);
        if (!curve)
            return false;
        for (int j = 0; j < 256; j++) {
            const float x = (float)j / 255.f;
            if (fabsf(cmsEvalToneCurveFloat(curve, x) - cmsEvalToneCurveFloat(srgb, x)) > 0.001f)
                return false;
        }
    }
    return true;
}

/*
 * FFmpeg may lack LittleCMS support. It also needs the chad tag to recover
 * the original white point, which Android's profiles omit. Compare the
 * colorants in the ICC D50 space (https://www.color.org/whyd50/).
 */
static void get_colors(const struct nmd_frame *decoded, struct nmd_image *dst)
{
    const AVFrame *frame = decoded->internal;
    const AVFrameSideData *icc = av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE);
    dst->color_primaries = decoded->color_primaries;
    dst->color_trc = decoded->color_trc;
    if (!icc || (frame->color_primaries != AVCOL_PRI_UNSPECIFIED && frame->color_trc != AVCOL_TRC_UNSPECIFIED))
        return;

    dst->color_primaries = NMD_COL_PRI_UNSPECIFIED;
    dst->color_trc = NMD_COL_TRC_UNSPECIFIED;
    if (icc->size > UINT32_MAX)
        return;
    cmsContext ctx = cmsCreateContext(NULL, NULL);
    if (!ctx)
        return;
    cmsHPROFILE profile = cmsOpenProfileFromMemTHR(ctx, icc->data, (cmsUInt32Number)icc->size);
    cmsHPROFILE srgb = cmsCreate_sRGBProfileTHR(ctx);
    if (!profile || !srgb || !cmsIsMatrixShaper(profile) ||
        cmsIsCLUT(profile, INTENT_RELATIVE_COLORIMETRIC, LCMS_USED_AS_INPUT))
        goto end;
    cmsToneCurve *curve = cmsReadTag(srgb, cmsSigRedTRCTag);
    if (!curve || (frame->color_trc == AVCOL_TRC_UNSPECIFIED && !has_srgb_transfer(profile, curve)))
        goto end;
    cmsHPROFILE p3 = create_profile(ctx, AVCOL_PRI_SMPTE432, curve);
    if (matching_colorants(profile, srgb))
        dst->color_primaries = NMD_COL_PRI_BT709;
    else if (p3 && matching_colorants(profile, p3))
        dst->color_primaries = NMD_COL_PRI_SMPTE432;
    if (p3)
        cmsCloseProfile(p3);
    if (dst->color_primaries != NMD_COL_PRI_UNSPECIFIED)
        dst->color_trc = frame->color_trc == AVCOL_TRC_UNSPECIFIED ? NMD_COL_TRC_IEC61966_2_1 : decoded->color_trc;
end:
    if (srgb)
        cmsCloseProfile(srgb);
    if (profile)
        cmsCloseProfile(profile);
    cmsDeleteContext(ctx);
}

int nmd_image_decode(const char *filename, struct nmd_image *dst, enum nmd_image_filter filter)
{
    if (!filename)
        return NMD_ERR_GENERIC;

    if (!check_image(dst))
        return NMD_ERR_GENERIC;

    if (filter < 0 || filter >= FF_ARRAY_ELEMS(scale_filters))
        return NMD_ERR_GENERIC;

    struct nmd_frame *decoded = NULL;
    int ret = nmdi_get_image_frame(filename, 0, &decoded);
    if (ret == NMD_ERR_GENERIC) {
        /* FFmpeg can reject otherwise decodable pixels when parsing their ICC profile. */
        nmd_frame_releasep(&decoded);
        ret = nmdi_get_image_frame(filename, 1, &decoded);
    }
    if (ret < 0)
        return ret;

    if (!decoded)
        return NMD_ERR_GENERIC;

    AVFrame *rgba = NULL;
    AVFrame *scaled = NULL;
    const AVFrame *src = decoded->internal;
    int transpose;
    const char *orientation_filters = get_orientation_filters(src, &transpose);
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src->format);
    const bool has_alpha = desc->flags & AV_PIX_FMT_FLAG_ALPHA;
    const bool premultiplied = frame_is_premultiplied(src);
    const bool dst_premultiplied = dst->alpha_mode == NMD_IMAGE_ALPHA_PREMULTIPLIED;
    const int scaled_width = transpose ? dst->height : dst->width;
    const int scaled_height = transpose ? dst->width : dst->height;
    const bool resizing = src->width != scaled_width || src->height != scaled_height;
    /* Filter associated colors, then unassociate them for straight-alpha output. */
    const bool scale_premultiplied = dst_premultiplied || (resizing && dst->alpha_mode == NMD_IMAGE_ALPHA_STRAIGHT);
    if (has_alpha && premultiplied != scale_premultiplied) {
        rgba = alloc_frame(src->width, src->height, AV_PIX_FMT_RGBA);
        if (!rgba) {
            ret = AVERROR(ENOMEM);
            goto end;
        }
        if (src->format == AV_PIX_FMT_RGBA || src->format == AV_PIX_FMT_BGRA) {
            convert_alpha(rgba, src, premultiplied);
        } else {
            ret = scale_frame(rgba, src, SWS_POINT);
            if (ret < 0)
                goto end;
            convert_alpha(rgba, rgba, premultiplied);
        }
        src = rgba;
    }

    AVFrame output = {
        .data = {dst->data},
        .linesize = {dst->stride},
        .width = dst->width,
        .height = dst->height,
        .format = nmdi_pix_fmts_nmd2ff(dst->pix_fmt),
    };
    if (orientation_filters) {
        scaled = alloc_frame(scaled_width, scaled_height, output.format);
        if (!scaled) {
            ret = AVERROR(ENOMEM);
            goto end;
        }
        ret = scale_frame(scaled, src, scale_filters[filter]);
        if (ret < 0)
            goto end;
        ret = apply_orientation(&scaled, orientation_filters);
        if (ret < 0)
            goto end;
        if (scaled->width != dst->width || scaled->height != dst->height) {
            ret = AVERROR_BUG;
            goto end;
        }
        av_image_copy_plane(dst->data, dst->stride, scaled->data[0], scaled->linesize[0],
                            dst->width * 4, dst->height);
    } else {
        ret = scale_frame(&output, src, scale_filters[filter]);
        if (ret < 0)
            goto end;
    }
    if (has_alpha && scale_premultiplied && !dst_premultiplied)
        convert_alpha(&output, &output, true);
    if (dst->alpha_mode == NMD_IMAGE_ALPHA_OPAQUE) {
        for (int y = 0; y < dst->height; y++)
            for (int x = 0; x < dst->width; x++)
                dst->data[(size_t)y * dst->stride + 4 * x + 3] = 255;
    }
    get_colors(decoded, dst);

end:
    av_frame_free(&scaled);
    av_frame_free(&rgba);
    nmd_frame_releasep(&decoded);
    return nmd_ret_from_av(ret);
}

static bool supported_color(const AVFrame *frame, bool skip_icc_profiles)
{
    if (frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67)
        return false;

    const AVFrameSideData *icc = av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE);
    if (icc && (icc->size < 128 || memcmp(icc->data + 16, "RGB ", 4)))
        return false;
    if (icc && !skip_icc_profiles)
        return true;

    /* Unmapped PNG gamma survives only in metadata, which the encoder cannot write. */
    const AVDictionaryEntry *gamma = av_dict_get(frame->metadata, "gamma", NULL, 0);
    if (gamma && frame->color_trc == AVCOL_TRC_UNSPECIFIED)
        return false;

    return true;
}

static enum AVPixelFormat jpeg_pixel_format(enum AVPixelFormat source)
{
    switch (source) {
    case AV_PIX_FMT_YUV422P:
    case AV_PIX_FMT_YUVJ422P:
        return AV_PIX_FMT_YUVJ422P;
    case AV_PIX_FMT_YUV444P:
    case AV_PIX_FMT_YUVJ444P:
    case AV_PIX_FMT_YUV440P:
    case AV_PIX_FMT_YUVJ440P:
    case AV_PIX_FMT_YUV411P:
        return AV_PIX_FMT_YUVJ444P;
    default:
        return AV_PIX_FMT_YUVJ420P;
    }
}

/* Leave out a profile the decoder had to skip: the output would not decode with it either. */
static int copy_color_props(AVFrame *dst, const AVFrame *src, bool skip_icc_profiles)
{
    dst->color_primaries = src->color_primaries;
    dst->color_trc = src->color_trc;
    const AVFrameSideData *icc = av_frame_get_side_data(src, AV_FRAME_DATA_ICC_PROFILE);
    if (!icc || skip_icc_profiles) {
        /* A PNG may have cHRM or gAMA alone; Android's decoder assumes sRGB for the other. */
        if (dst->color_primaries == AVCOL_PRI_UNSPECIFIED && dst->color_trc != AVCOL_TRC_UNSPECIFIED)
            dst->color_primaries = AVCOL_PRI_BT709;
        if (dst->color_trc == AVCOL_TRC_UNSPECIFIED && dst->color_primaries != AVCOL_PRI_UNSPECIFIED)
            dst->color_trc = AVCOL_TRC_IEC61966_2_1;
        return 0;
    }
    AVBufferRef *buffer = av_buffer_ref(icc->buf);
    if (!buffer)
        return AVERROR(ENOMEM);
    if (!av_frame_new_side_data_from_buf(dst, AV_FRAME_DATA_ICC_PROFILE, buffer)) {
        av_buffer_unref(&buffer);
        return AVERROR(ENOMEM);
    }
    return 0;
}

/* JPEG cannot store color tags and Android ignores the cICP chunk of PNG images. */
static int attach_profile(AVFrame *frame)
{
    if (av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE) ||
        (frame->color_primaries == AVCOL_PRI_UNSPECIFIED && frame->color_trc == AVCOL_TRC_UNSPECIFIED) ||
        (frame->color_primaries == AVCOL_PRI_BT709 && frame->color_trc == AVCOL_TRC_IEC61966_2_1))
        return 0;

    cmsContext ctx = cmsCreateContext(NULL, NULL);
    if (!ctx)
        return AVERROR(ENOMEM);
    int ret = AVERROR(ENOSYS);
    cmsHPROFILE profile = NULL;
    if (frame->color_trc == AVCOL_TRC_IEC61966_2_1) {
        cmsHPROFILE srgb = cmsCreate_sRGBProfileTHR(ctx);
        if (!srgb)
            goto end;
        cmsToneCurve *curve = cmsReadTag(srgb, cmsSigRedTRCTag);
        if (curve)
            profile = create_profile(ctx, frame->color_primaries, curve);
        cmsCloseProfile(srgb);
    } else {
        const av_csp_trc_function encode = av_csp_trc_func_from_id(frame->color_trc);
        if (!encode)
            goto end;
        float samples[4096];
        for (size_t i = 0; i < FF_ARRAY_ELEMS(samples); i++)
            samples[i] = (float)encode((double)i / (FF_ARRAY_ELEMS(samples) - 1));
        cmsToneCurve *forward = cmsBuildTabulatedToneCurveFloat(ctx, FF_ARRAY_ELEMS(samples), samples);
        if (!forward)
            goto end;
        cmsToneCurve *curve = cmsReverseToneCurveEx(FF_ARRAY_ELEMS(samples), forward);
        cmsFreeToneCurve(forward);
        if (curve) {
            profile = create_profile(ctx, frame->color_primaries, curve);
            cmsFreeToneCurve(curve);
        }
    }
    cmsUInt32Number size = 0;
    if (!profile || !cmsSaveProfileToMem(profile, NULL, &size))
        goto end;
    AVFrameSideData *sd = av_frame_new_side_data(frame, AV_FRAME_DATA_ICC_PROFILE, size);
    if (!sd) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    if (cmsSaveProfileToMem(profile, sd->data, &size))
        ret = 0;
end:
    if (profile)
        cmsCloseProfile(profile);
    cmsDeleteContext(ctx);
    return ret;
}

static int encode_frame(AVFrame *frame, enum nmd_image_format format, struct nmd_image_data **outputp)
{
    const bool jpeg = format == NMD_IMAGE_FORMAT_JPEG;
    const AVCodec *codec = avcodec_find_encoder(jpeg ? AV_CODEC_ID_MJPEG : AV_CODEC_ID_PNG);
    if (!codec)
        return AVERROR_ENCODER_NOT_FOUND;
    int ret = AVERROR(ENOMEM);
    AVCodecContext *avctx = avcodec_alloc_context3(codec);
    AVPacket *pkt = NULL;
    if (!avctx)
        goto end;
    avctx->width = frame->width;
    avctx->height = frame->height;
    avctx->pix_fmt = frame->format;
    avctx->time_base = (AVRational){1, 1};
    avctx->color_range = frame->color_range;
    avctx->colorspace = frame->colorspace;
    avctx->color_primaries = frame->color_primaries;
    avctx->color_trc = frame->color_trc;
    ret = attach_profile(frame);
    if (ret < 0)
        goto end;
    if (jpeg) {
        /* Calibrated against Android JPEG quality 95; qscale 2 loses fine detail. */
        avctx->flags |= AV_CODEC_FLAG_QSCALE;
        avctx->global_quality = FF_QP2LAMBDA;
        avctx->qmin = 1;
        frame->quality = avctx->global_quality;
    } else {
        /* Favor encoding speed over file size. */
        avctx->compression_level = 1;
        ret = av_opt_set(avctx->priv_data, "pred", "sub", 0);
        if (ret < 0)
            goto end;
    }
    ret = avcodec_open2(avctx, codec, NULL);
    if (ret < 0)
        goto end;
    pkt = av_packet_alloc();
    if (!pkt) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    ret = avcodec_send_frame(avctx, frame);
    if (ret >= 0)
        ret = avcodec_send_frame(avctx, NULL);
    if (ret >= 0)
        ret = avcodec_receive_packet(avctx, pkt);
    if (ret < 0)
        goto end;
    struct nmd_image_data *output = av_mallocz(sizeof(*output));
    if (!output) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    output->internal = pkt;
    output->data = pkt->data;
    output->size = (size_t)pkt->size;
    pkt = NULL;
    *outputp = output;
end:
    av_packet_free(&pkt);
    avcodec_free_context(&avctx);
    return ret;
}

static void borrowed_buffer_free(void *opaque, uint8_t *data)
{
    /* The caller owns the pixels; all references are released before returning. */
}

int nmd_image_encode(const struct nmd_image *src, enum nmd_image_format format, struct nmd_image_data **outputp)
{
    if (!outputp || *outputp)
        return NMD_ERR_GENERIC;

    if (!check_image(src))
        return NMD_ERR_GENERIC;

    if (!check_format(format))
        return NMD_ERR_GENERIC;

    if (!check_color(src->color_primaries, src->color_trc))
        return NMD_ERR_GENERIC;

    int ret = AVERROR(ENOMEM);
    AVFrame *input = av_frame_alloc();
    AVFrame *straight = NULL;
    AVFrame *converted = NULL;

    if (!input)
        goto end;

    const bool opaque_hint = src->alpha_mode == NMD_IMAGE_ALPHA_OPAQUE;
    input->format = opaque_hint ? (src->pix_fmt == NMD_PIXFMT_RGBA ? AV_PIX_FMT_RGB0 : AV_PIX_FMT_BGR0) : nmdi_pix_fmts_nmd2ff(src->pix_fmt);
    input->width = src->width;
    input->height = src->height;
    input->data[0] = src->data;
    input->linesize[0] = src->stride;
    input->colorspace = AVCOL_SPC_RGB;
    input->color_range = AVCOL_RANGE_JPEG;
    input->color_primaries = src->color_primaries;
    input->color_trc = src->color_trc;
    input->buf[0] = av_buffer_create(src->data, src->data_size, borrowed_buffer_free, NULL, AV_BUFFER_FLAG_READONLY);

    if (!input->buf[0])
        goto end;

    /* JPEG drops the alpha channel: the color values are encoded as they are. */
    const bool alpha = format == NMD_IMAGE_FORMAT_PNG && !opaque_hint;
    AVFrame *frame = input;
    if (alpha && src->alpha_mode == NMD_IMAGE_ALPHA_PREMULTIPLIED) {
        straight = alloc_frame(src->width, src->height, AV_PIX_FMT_RGBA);
        if (!straight)
            goto end;
        convert_alpha(straight, input, true);
        frame = straight;
    }
    const enum AVPixelFormat pixel_fmt = format == NMD_IMAGE_FORMAT_JPEG ? AV_PIX_FMT_YUVJ420P
                                      : alpha ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;
    if (frame->format != pixel_fmt) {
        converted = alloc_frame(src->width, src->height, pixel_fmt);
        if (!converted)
            goto end;
        if (frame == input) {
            /* swscale may read beyond a plane. Copy the read-only borrowed buffer
             * into an FFmpeg allocation, which supplies the required padding. */
            ret = av_frame_make_writable(frame);
            if (ret < 0)
                goto end;
        }
        ret = scale_frame(converted, frame, SWS_POINT);
        if (ret < 0)
            goto end;
        frame = converted;
    }
    frame->color_primaries = input->color_primaries;
    frame->color_trc = input->color_trc;
    ret = encode_frame(frame, format, outputp);
end:
    av_frame_free(&converted);
    av_frame_free(&straight);
    av_frame_free(&input);
    return nmd_ret_from_av(ret);
}

int nmd_image_resize(const char *filename, int width, int height, enum nmd_image_filter filter,
                     enum nmd_image_format format, struct nmd_image_data **outputp)
{
    if (!filename)
        return NMD_ERR_GENERIC;

    const int max_width = INT_MAX / 4;
    if (width <= 0 || width > max_width)
        return NMD_ERR_GENERIC;

    if (height <= 0)
        return NMD_ERR_GENERIC;

    if (filter < 0 || filter >= FF_ARRAY_ELEMS(scale_filters))
        return NMD_ERR_GENERIC;

    if (!check_format(format))
        return NMD_ERR_GENERIC;

    if (!outputp || *outputp)
        return NMD_ERR_GENERIC;

    struct nmd_frame *decoded = NULL;
    int skip_icc_profiles = 0;
    int ret = nmdi_get_image_frame(filename, skip_icc_profiles, &decoded);
    if (ret == NMD_ERR_GENERIC) {
        /* FFmpeg can reject otherwise decodable pixels when parsing their ICC profile. */
        nmd_frame_releasep(&decoded);
        skip_icc_profiles = 1;
        ret = nmdi_get_image_frame(filename, skip_icc_profiles, &decoded);
    }
    if (ret < 0)
        return ret;
    if (!decoded)
        return NMD_ERR_GENERIC;
    const AVFrame *src = decoded->internal;
    AVFrame *rgba = NULL;
    AVFrame *resized = NULL;
    int transpose;
    const char *orientation_filters = get_orientation_filters(src, &transpose);
    if (!supported_color(src, skip_icc_profiles)) {
        ret = AVERROR(EINVAL);
        goto end;
    }
    /* JPEG drops the alpha channel: the color values are resized as they are. */
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src->format);
    const bool alpha = format == NMD_IMAGE_FORMAT_PNG && (desc->flags & AV_PIX_FMT_FLAG_ALPHA);
    const enum AVPixelFormat pixel_fmt = format == NMD_IMAGE_FORMAT_JPEG ? jpeg_pixel_format(src->format)
                                      : alpha ? AV_PIX_FMT_RGBA : AV_PIX_FMT_RGB24;
    const bool premultiplied = frame_is_premultiplied(src);
    if (alpha) {
        rgba = alloc_frame(src->width, src->height, AV_PIX_FMT_RGBA);
        if (!rgba) {
            ret = AVERROR(ENOMEM);
            goto end;
        }
        const bool packed_rgba = src->format == AV_PIX_FMT_RGBA || src->format == AV_PIX_FMT_BGRA;
        if (!premultiplied && packed_rgba) {
            convert_alpha(rgba, src, false);
        } else {
            ret = scale_frame(rgba, src, SWS_POINT);
            if (ret < 0)
                goto end;
            if (!premultiplied)
                convert_alpha(rgba, rgba, false);
        }
        src = rgba;
    }
    resized = alloc_frame(transpose ? height : width, transpose ? width : height, pixel_fmt);
    if (!resized) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    ret = scale_frame(resized, src, scale_filters[filter]);
    if (ret < 0)
        goto end;
    if (alpha)
        convert_alpha(resized, resized, true);
    if (orientation_filters) {
        ret = apply_orientation(&resized, orientation_filters);
        if (ret < 0)
            goto end;
    }
    ret = copy_color_props(resized, decoded->internal, skip_icc_profiles);
    if (ret >= 0)
        ret = encode_frame(resized, format, outputp);
end:
    av_frame_free(&resized);
    av_frame_free(&rgba);
    nmd_frame_releasep(&decoded);
    return nmd_ret_from_av(ret);
}

void nmd_image_data_freep(struct nmd_image_data **outputp)
{
    if (!outputp || !*outputp)
        return;
    AVPacket *pkt = (*outputp)->internal;
    av_packet_free(&pkt);
    av_freep(outputp);
}
