/*
 * This file is part of nope.media.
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

#include <limits.h>
#include <stdbool.h>
#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/buffer.h>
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

static bool valid_format(enum nmd_image_format format)
{
    return format == NMD_IMAGE_FORMAT_AUTO ||
           format == NMD_IMAGE_FORMAT_PNG ||
           format == NMD_IMAGE_FORMAT_JPEG;
}

static int image_error(int ret)
{
    return ret >= 0 ? NMD_RET_SUCCESS : ret == AVERROR(ENOMEM) ? NMD_ERR_MEMORY : NMD_ERR_GENERIC;
}

static bool valid_image(const struct nmd_image *image)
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

static enum AVPixelFormat pixel_format(const struct nmd_image *image)
{
    return image->pix_fmt == NMD_PIXFMT_RGBA ? AV_PIX_FMT_RGBA : AV_PIX_FMT_BGRA;
}

static AVFrame *alloc_frame(int width, int height, enum AVPixelFormat format)
{
    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return NULL;
    frame->width = width;
    frame->height = height;
    frame->format = format;
    frame->colorspace = av_pix_fmt_desc_get(format)->flags & AV_PIX_FMT_FLAG_RGB ? AVCOL_SPC_RGB : AVCOL_SPC_SMPTE170M;
    frame->color_range = AVCOL_RANGE_JPEG;
    if (av_frame_get_buffer(frame, 0) < 0)
        av_frame_free(&frame);
    return frame;
}

/* Use the legacy scaler interface to support the library's minimum FFmpeg version. */
static int scale_frame(AVFrame *dst, const AVFrame *src, int flags)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src->format);
    /* swscale's unscaled copy also copies row padding, which belongs to the caller. */
    if (src->width == dst->width && src->height == dst->height && src->format == dst->format &&
        ((desc->flags & AV_PIX_FMT_FLAG_RGB) ||
         (src->color_range == dst->color_range && src->colorspace == dst->colorspace))) {
        av_image_copy(dst->data, dst->linesize, (const uint8_t **)src->data, src->linesize,
                      src->format, src->width, src->height);
        return dst->height;
    }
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
        ret = sws_scale(sws, (const uint8_t *const *)src->data, src->linesize, 0, src->height,
                        dst->data, dst->linesize);
        if (ret >= 0 && ret != dst->height)
            ret = AVERROR(EINVAL);
    }
    sws_freeContext(sws);
    return ret;
}

/* swscale changes pixel layouts, but does not associate or unassociate alpha. */
static void convert_alpha(AVFrame *dst, const AVFrame *src, bool unpremultiply)
{
    const bool swap_rb = src->format == AV_PIX_FMT_BGRA;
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

int nmd_image_decode(const char *filename, struct nmd_image *dst, enum nmd_image_filter filter)
{
    if (!filename || !valid_image(dst) || filter < 0 || filter >= FF_ARRAY_ELEMS(scale_filters))
        return NMD_ERR_GENERIC;

    struct nmd_frame *decoded = NULL;
    int ret = nmdi_get_image_frame(filename, &decoded);
    if (ret < 0)
        return ret;
    if (!decoded)
        return NMD_ERR_GENERIC;

    AVFrame *rgba = NULL;
    const AVFrame *src = decoded->internal;
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(src->format);
    bool premultiplied = false;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(60, 11, 100)
    premultiplied = src->alpha_mode == AVALPHA_MODE_PREMULTIPLIED;
#endif
    if ((desc->flags & AV_PIX_FMT_FLAG_ALPHA) &&
        premultiplied != (dst->alpha_mode == NMD_IMAGE_ALPHA_PREMULTIPLIED)) {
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
        .format = pixel_format(dst),
    };
    ret = scale_frame(&output, src, scale_filters[filter]);
    if (ret < 0)
        goto end;
    if (dst->alpha_mode == NMD_IMAGE_ALPHA_OPAQUE) {
        for (int y = 0; y < dst->height; y++)
            for (int x = 0; x < dst->width; x++)
                dst->data[(size_t)y * dst->stride + 4 * x + 3] = 255;
    }
    dst->color_primaries = decoded->color_primaries;
    dst->color_trc = decoded->color_trc;

end:
    av_frame_free(&rgba);
    nmd_frame_releasep(&decoded);
    return image_error(ret);
}

/* Inspect alpha in its original precision, without allocating an RGB image. */
static bool frame_is_opaque(const AVFrame *frame)
{
    const AVPixFmtDescriptor *desc = av_pix_fmt_desc_get(frame->format);
    if (!(desc->flags & AV_PIX_FMT_FLAG_ALPHA))
        return true;
    if (desc->flags & AV_PIX_FMT_FLAG_PAL) {
        for (int y = 0; y < frame->height; y++) {
            const uint8_t *row = frame->data[0] + (ptrdiff_t)y * frame->linesize[0];
            for (int x = 0; x < frame->width; x++) {
                uint32_t color;
                memcpy(&color, frame->data[1] + 4 * row[x], sizeof(color));
                if (color >> 24 != 255)
                    return false;
            }
        }
        return true;
    }
    const int component = desc->nb_components - 1;
    const int depth = desc->comp[component].depth;
    const uint32_t opaque = desc->flags & AV_PIX_FMT_FLAG_FLOAT ? (depth == 16 ? 0x3c00U : 0x3f800000U)
                          : UINT32_MAX >> (32 - depth);
    uint32_t alpha[1024];
    for (int y = 0; y < frame->height; y++) {
        for (int x = 0; x < frame->width;) {
            const int count = FFMIN(frame->width - x, FF_ARRAY_ELEMS(alpha));
            av_read_image_line2(alpha, (const uint8_t **)frame->data, frame->linesize,
                                desc, x, y, component, count, 0, sizeof(*alpha));
            for (int i = 0; i < count; i++)
                if (alpha[i] != opaque)
                    return false;
            x += count;
        }
    }
    return true;
}

/* JPEG can carry ICC, but has no representation for PNG's CICP/gamma tags. */
static bool jpeg_color_tags(const AVFrame *frame)
{
    return av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE) ||
           ((frame->color_primaries == AVCOL_PRI_UNSPECIFIED || frame->color_primaries == AVCOL_PRI_BT709) &&
            (frame->color_trc == AVCOL_TRC_UNSPECIFIED || frame->color_trc == AVCOL_TRC_IEC61966_2_1));
}

static bool supported_color(const AVFrame *frame)
{
    if (frame->color_trc == AVCOL_TRC_SMPTE2084 || frame->color_trc == AVCOL_TRC_ARIB_STD_B67)
        return false;
    const AVFrameSideData *icc = av_frame_get_side_data(frame, AV_FRAME_DATA_ICC_PROFILE);
    /* Unmapped PNG gamma survives only in metadata, which the encoder cannot write. */
    if (!icc && frame->color_trc == AVCOL_TRC_UNSPECIFIED && av_dict_get(frame->metadata, "gamma", NULL, 0))
        return false;
    return !icc || (icc->size >= 128 && !memcmp(icc->data + 16, "RGB ", 4));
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

static int copy_color_props(AVFrame *dst, const AVFrame *src)
{
    dst->color_primaries = src->color_primaries;
    dst->color_trc = src->color_trc;
    const AVFrameSideData *icc = av_frame_get_side_data(src, AV_FRAME_DATA_ICC_PROFILE);
    if (icc) {
        AVBufferRef *buffer = av_buffer_ref(icc->buf);
        if (!buffer)
            return AVERROR(ENOMEM);
        if (!av_frame_new_side_data_from_buf(dst, AV_FRAME_DATA_ICC_PROFILE, buffer)) {
            av_buffer_unref(&buffer);
            return AVERROR(ENOMEM);
        }
    }
    return 0;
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
    output->format = format;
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
    if (!outputp || *outputp || !valid_image(src) || !valid_format(format))
        return NMD_ERR_GENERIC;
    const bool srgb = src->color_trc == NMD_COL_TRC_IEC61966_2_1 && src->color_primaries == NMD_COL_PRI_BT709;
    const bool p3 = src->color_trc == NMD_COL_TRC_IEC61966_2_1 && src->color_primaries == NMD_COL_PRI_SMPTE432;
    const bool untagged = src->color_trc == NMD_COL_TRC_UNSPECIFIED && src->color_primaries == NMD_COL_PRI_UNSPECIFIED;
    if (!srgb && !p3 && !untagged)
        return NMD_ERR_GENERIC;

    int ret = AVERROR(ENOMEM);
    AVFrame *input = av_frame_alloc();
    AVFrame *straight = NULL;
    AVFrame *converted = NULL;
    if (!input)
        goto end;
    const bool opaque_hint = src->alpha_mode == NMD_IMAGE_ALPHA_OPAQUE;
    input->format = opaque_hint ? (src->pix_fmt == NMD_PIXFMT_RGBA ? AV_PIX_FMT_RGB0 : AV_PIX_FMT_BGR0) : pixel_format(src);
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
    const bool opaque = opaque_hint || (format != NMD_IMAGE_FORMAT_PNG && frame_is_opaque(input));
    if (format == NMD_IMAGE_FORMAT_AUTO)
        format = opaque && jpeg_color_tags(input) ? NMD_IMAGE_FORMAT_JPEG : NMD_IMAGE_FORMAT_PNG;
    if (format == NMD_IMAGE_FORMAT_JPEG && (!opaque || !jpeg_color_tags(input))) {
        ret = AVERROR(EINVAL);
        goto end;
    }
    AVFrame *frame = input;
    if (!opaque && src->alpha_mode == NMD_IMAGE_ALPHA_PREMULTIPLIED) {
        straight = alloc_frame(src->width, src->height, AV_PIX_FMT_RGBA);
        if (!straight)
            goto end;
        convert_alpha(straight, input, true);
        frame = straight;
    }
    const enum AVPixelFormat pixel_fmt = format == NMD_IMAGE_FORMAT_JPEG ? AV_PIX_FMT_YUVJ420P
                                      : opaque ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_RGBA;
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
    return image_error(ret);
}

int nmd_image_resize(const char *filename, int width, int height, enum nmd_image_filter filter,
                     enum nmd_image_format format, struct nmd_image_data **outputp)
{
    if (!filename || width <= 0 || width > INT_MAX / 4 || height <= 0 ||
        filter < 0 || filter >= FF_ARRAY_ELEMS(scale_filters) || !valid_format(format) || !outputp || *outputp)
        return NMD_ERR_GENERIC;
    struct nmd_frame *decoded = NULL;
    int ret = nmdi_get_image_frame(filename, &decoded);
    if (ret < 0)
        return ret;
    if (!decoded)
        return NMD_ERR_GENERIC;
    const AVFrame *src = decoded->internal;
    AVFrame *rgba = NULL;
    AVFrame *resized = NULL;
    if (!supported_color(src)) {
        ret = AVERROR(EINVAL);
        goto end;
    }
    const bool opaque = frame_is_opaque(src);
    if (format == NMD_IMAGE_FORMAT_AUTO)
        format = opaque && jpeg_color_tags(src) ? NMD_IMAGE_FORMAT_JPEG : NMD_IMAGE_FORMAT_PNG;
    if (format == NMD_IMAGE_FORMAT_JPEG && (!opaque || !jpeg_color_tags(src))) {
        ret = AVERROR(EINVAL);
        goto end;
    }
    const enum AVPixelFormat pixel_fmt = format == NMD_IMAGE_FORMAT_JPEG ? jpeg_pixel_format(src->format)
                                      : opaque ? AV_PIX_FMT_RGB24 : AV_PIX_FMT_RGBA;
    bool premultiplied = false;
#if LIBAVUTIL_VERSION_INT >= AV_VERSION_INT(60, 11, 100)
    premultiplied = src->alpha_mode == AVALPHA_MODE_PREMULTIPLIED;
#endif
    if (!opaque) {
        rgba = alloc_frame(src->width, src->height, AV_PIX_FMT_RGBA);
        if (!rgba) {
            ret = AVERROR(ENOMEM);
            goto end;
        }
        if (!premultiplied && (src->format == AV_PIX_FMT_RGBA || src->format == AV_PIX_FMT_BGRA)) {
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
    resized = alloc_frame(width, height, pixel_fmt);
    if (!resized) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    ret = scale_frame(resized, src, scale_filters[filter]);
    if (ret < 0)
        goto end;
    if (!opaque)
        convert_alpha(resized, resized, true);
    ret = copy_color_props(resized, decoded->internal);
    if (ret >= 0)
        ret = encode_frame(resized, format, outputp);
end:
    av_frame_free(&resized);
    av_frame_free(&rgba);
    nmd_frame_releasep(&decoded);
    return image_error(ret);
}

void nmd_image_data_freep(struct nmd_image_data **outputp)
{
    if (!outputp || !*outputp)
        return;
    AVPacket *pkt = (*outputp)->internal;
    av_packet_free(&pkt);
    av_freep(outputp);
}
