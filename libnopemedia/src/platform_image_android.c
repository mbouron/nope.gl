/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#include <dlfcn.h>
#include <errno.h>
#include <stdbool.h>
#include <string.h>

#include <android/api-level.h>
#include <android/bitmap.h>
#include <android/data_space.h>
#include <android/imagedecoder.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libavutil/mem.h>
#include <libavutil/pixdesc.h>

#include "log.h"
#include "platform_image.h"

struct image_ctx {
    void *log_ctx;
    AImageDecoder *decoder;
    void *libjnigraphics_handle;

    int (*AImageDecoder_createFromBuffer)(const void *buffer, size_t length, AImageDecoder **out_decoder);
    void (*AImageDecoder_delete)(AImageDecoder *decoder);
    const AImageDecoderHeaderInfo *(*AImageDecoder_getHeaderInfo)(const AImageDecoder *decoder);
    int32_t (*AImageDecoderHeaderInfo_getWidth)(const AImageDecoderHeaderInfo *info);
    int32_t (*AImageDecoderHeaderInfo_getHeight)(const AImageDecoderHeaderInfo *info);
    int32_t (*AImageDecoderHeaderInfo_getDataSpace)(const AImageDecoderHeaderInfo *info);
    int (*AImageDecoder_setAndroidBitmapFormat)(AImageDecoder *decoder, int32_t format);
    int (*AImageDecoder_setUnpremultipliedRequired)(AImageDecoder *decoder, bool required);
    int (*AImageDecoder_decodeImage)(AImageDecoder *decoder, void *pixels, size_t stride, size_t size);
};

#define NDK_LOAD_FUNC(handle, name) do {          \
    s->name = dlsym(handle, #name);               \
    if (!s->name) {                               \
        LOG(s, INFO, "missing %s symbol", #name); \
        goto done;                                \
    }                                             \
} while (0)

static int load_image_api(struct image_ctx *s)
{
    s->libjnigraphics_handle = dlopen("libjnigraphics.so", RTLD_NOW);
    if (!s->libjnigraphics_handle) {
        LOG(s, INFO, "could not open libjnigraphics.so");
        return AVERROR(ENOSYS);
    }

    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoder_createFromBuffer);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoder_delete);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoder_getHeaderInfo);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoderHeaderInfo_getWidth);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoderHeaderInfo_getHeight);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoderHeaderInfo_getDataSpace);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoder_setAndroidBitmapFormat);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoder_setUnpremultipliedRequired);
    NDK_LOAD_FUNC(s->libjnigraphics_handle, AImageDecoder_decodeImage);

    return 0;

done:
    dlclose(s->libjnigraphics_handle);
    s->libjnigraphics_handle = NULL;
    return AVERROR(ENOSYS);
}

int nmdi_platform_image_is_available(void)
{
    /* AImageDecoder is available since Android 11 (API level 30). */
    return android_get_device_api_level() >= 30;
}

/* Colors the file describes, as FFmpeg reads them */
struct file_colors {
    enum AVColorPrimaries primaries;
    enum AVColorTransferCharacteristic trc;
    AVBufferRef *icc;
};

struct reader {
    const uint8_t *data;
    size_t size;
    size_t pos;
};

static int read_data(void *opaque, uint8_t *buf, int buf_size)
{
    struct reader *r = opaque;
    const size_t size = FFMIN((size_t)buf_size, r->size - r->pos);
    if (!size)
        return AVERROR_EOF;
    memcpy(buf, r->data + r->pos, size);
    r->pos += size;
    return (int)size;
}

static int64_t seek_data(void *opaque, int64_t offset, int whence)
{
    struct reader *r = opaque;
    if (whence == AVSEEK_SIZE)
        return (int64_t)r->size;
    whence &= ~AVSEEK_FORCE;
    const int64_t pos = whence == SEEK_SET ? offset
                      : whence == SEEK_CUR ? (int64_t)r->pos + offset
                      : whence == SEEK_END ? (int64_t)r->size + offset
                      : -1;
    if (pos < 0 || pos > (int64_t)r->size)
        return AVERROR(EINVAL);
    r->pos = (size_t)pos;
    return pos;
}

/*
 * Codec parameters and coded side data of the primary image: a tile of the
 * default grid, otherwise the default stream
 */
static const AVCodecParameters *get_primary_image(const AVFormatContext *fmt_ctx,
                                                  const AVPacketSideData **sdp, int *nb_sdp)
{
#if LIBAVFORMAT_VERSION_MAJOR >= 61
    for (unsigned i = 0; i < fmt_ctx->nb_stream_groups; i++) {
        const AVStreamGroup *group = fmt_ctx->stream_groups[i];
        if (group->type != AV_STREAM_GROUP_PARAMS_TILE_GRID || !(group->disposition & AV_DISPOSITION_DEFAULT))
            continue;
        /* FFmpeg 9.1 moved the streams and side data of the groups */
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(63, 10, 100)
        for (unsigned j = 0; j < group->nb_entries; j++) {
            if (group->entries[j]->type != AV_STREAM_GROUP_ENTRY_STREAM)
                continue;
            *sdp = group->coded_side_data;
            *nb_sdp = group->nb_coded_side_data;
            return group->entries[j]->stream->codecpar;
        }
#else
        if (group->nb_streams) {
#if LIBAVFORMAT_VERSION_INT >= AV_VERSION_INT(61, 9, 100)
            *sdp = group->params.tile_grid->coded_side_data;
            *nb_sdp = group->params.tile_grid->nb_coded_side_data;
#endif
            return group->streams[0]->codecpar;
        }
#endif
    }
#endif
    for (unsigned i = 0; i < fmt_ctx->nb_streams; i++) {
        const AVStream *st = fmt_ctx->streams[i];
        if (st->codecpar->codec_type == AVMEDIA_TYPE_VIDEO && (st->disposition & AV_DISPOSITION_DEFAULT)) {
            *sdp = NULL;
            *nb_sdp = 0;
            return st->codecpar;
        }
    }
    return NULL;
}

/*
 * Read the colors of the file with FFmpeg (without decoding): Android reports
 * the color space of an ICC profile, but the nclx color tags only for HDR
 * (e.g. it reports a Display P3 nclx as sRGB)
 */
static int probe_file_colors(struct image_ctx *s, const uint8_t *data, size_t size, struct file_colors *colors)
{
    *colors = (struct file_colors){
        .primaries = AVCOL_PRI_UNSPECIFIED,
        .trc       = AVCOL_TRC_UNSPECIFIED,
    };

    struct reader reader = {.data = data, .size = size};
    const int buffer_size = 4096;
    uint8_t *buffer = av_malloc(buffer_size);
    AVIOContext *pb = buffer ? avio_alloc_context(buffer, buffer_size, 0, &reader, read_data, NULL, seek_data) : NULL;
    AVFormatContext *fmt_ctx = pb ? avformat_alloc_context() : NULL;
    if (!fmt_ctx) {
        if (pb)
            av_freep(&pb->buffer);
        else
            av_free(buffer);
        avio_context_free(&pb);
        return AVERROR(ENOMEM);
    }
    fmt_ctx->pb = pb;
    fmt_ctx->flags |= AVFMT_FLAG_CUSTOM_IO;

    /* The input is freed on failure */
    int ret = avformat_open_input(&fmt_ctx, NULL, NULL, NULL);
    if (ret < 0) {
        LOG(s, WARNING, "unable to read the colors of the file: %s", av_err2str(ret));
        goto end;
    }

    const AVPacketSideData *sd = NULL;
    int nb_sd = 0;
    const AVCodecParameters *par = get_primary_image(fmt_ctx, &sd, &nb_sd);
    if (!par) {
        LOG(s, WARNING, "unable to find the primary image to read its colors");
        goto end;
    }
    colors->primaries = par->color_primaries;
    colors->trc = par->color_trc;

    const AVPacketSideData *icc = av_packet_side_data_get(sd, nb_sd, AV_PKT_DATA_ICC_PROFILE);
    if (!icc)
        icc = av_packet_side_data_get(par->coded_side_data, par->nb_coded_side_data, AV_PKT_DATA_ICC_PROFILE);
    if (icc && icc->size) {
        colors->icc = av_buffer_alloc(icc->size);
        if (!colors->icc) {
            ret = AVERROR(ENOMEM);
            goto end;
        }
        memcpy(colors->icc->data, icc->data, icc->size);
    }

end:
    avformat_close_input(&fmt_ctx);
    av_freep(&pb->buffer);
    avio_context_free(&pb);
    return ret == AVERROR(ENOMEM) ? ret : 0;
}

/*
 * Describe the colors of the decoded pixels, which are those of the file: the
 * decoder does not convert them by default, and ignores the color space
 * requested for HEIF and AVIF (Android 17)
 */
static int set_colors(struct image_ctx *s, AVFrame *frame, int32_t dataspace, const struct file_colors *colors)
{
    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    frame->color_primaries = AVCOL_PRI_UNSPECIFIED;
    frame->color_trc = AVCOL_TRC_UNSPECIFIED;

    /* The profile, as the FFmpeg decoders export it */
    if (colors->icc) {
        AVBufferRef *icc = av_buffer_ref(colors->icc);
        if (!icc)
            return AVERROR(ENOMEM);
        if (!av_frame_new_side_data_from_buf(frame, AV_FRAME_DATA_ICC_PROFILE, icc)) {
            av_buffer_unref(&icc);
            return AVERROR(ENOMEM);
        }
    }

    if (dataspace == ADATASPACE_DISPLAY_P3) {
        frame->color_primaries = AVCOL_PRI_SMPTE432;
        frame->color_trc = AVCOL_TRC_IEC61966_2_1;
    } else if (dataspace == ADATASPACE_SRGB && colors->icc) {
        frame->color_primaries = AVCOL_PRI_BT709;
        frame->color_trc = AVCOL_TRC_IEC61966_2_1;
    } else if (!colors->icc) {
        /* The nclx color tags, which Android reports as sRGB unless they are
         * HDR; sRGB for the unspecified ones, as Android assumes */
        frame->color_primaries = colors->primaries != AVCOL_PRI_UNSPECIFIED ? colors->primaries : AVCOL_PRI_BT709;
        frame->color_trc = colors->trc != AVCOL_TRC_UNSPECIFIED ? colors->trc : AVCOL_TRC_IEC61966_2_1;
    }
    /* Otherwise, the profile alone describes the colors (e.g. Adobe RGB, ProPhoto RGB) */

    LOG(s, DEBUG, "data space 0x%x, %s profile: primaries %s, transfer %s", dataspace,
        colors->icc ? "ICC" : "no", av_color_primaries_name(frame->color_primaries),
        av_color_transfer_name(frame->color_trc));
    return 0;
}

static int decode(struct image_ctx *s, const struct file_colors *colors, AVFrame **framep)
{
    /* The dimensions include orientation, which the decoder applies */
    const AImageDecoderHeaderInfo *info = s->AImageDecoder_getHeaderInfo(s->decoder);
    const int32_t width = s->AImageDecoderHeaderInfo_getWidth(info);
    const int32_t height = s->AImageDecoderHeaderInfo_getHeight(info);

    int ret = s->AImageDecoder_setAndroidBitmapFormat(s->decoder, ANDROID_BITMAP_FORMAT_RGBA_8888);
    if (ret != ANDROID_IMAGE_DECODER_SUCCESS) {
        LOG(s, ERROR, "unable to select the RGBA output: %d", ret);
        return AVERROR(ENOSYS);
    }

    ret = s->AImageDecoder_setUnpremultipliedRequired(s->decoder, true);
    if (ret != ANDROID_IMAGE_DECODER_SUCCESS) {
        LOG(s, ERROR, "unable to select the unpremultiplied output: %d", ret);
        return AVERROR(ENOSYS);
    }

    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return AVERROR(ENOMEM);
    frame->format = AV_PIX_FMT_RGBA;
    frame->width = width;
    frame->height = height;
    ret = av_frame_get_buffer(frame, 0);
    if (ret < 0) {
        av_frame_free(&frame);
        return ret;
    }

    const size_t stride = (size_t)frame->linesize[0];
    ret = s->AImageDecoder_decodeImage(s->decoder, frame->data[0], stride, stride * (size_t)height);
    if (ret != ANDROID_IMAGE_DECODER_SUCCESS) {
        LOG(s, ERROR, "unable to decode the image: %d", ret);
        av_frame_free(&frame);
        return AVERROR_INVALIDDATA;
    }

    ret = set_colors(s, frame, s->AImageDecoderHeaderInfo_getDataSpace(info), colors);
    if (ret < 0) {
        av_frame_free(&frame);
        return ret;
    }
    frame->pts = 0;
    *framep = frame;
    return 0;
}

int nmdi_platform_image_decode_buffer(void *log_ctx, const uint8_t *data, size_t size, AVFrame **framep)
{
    struct image_ctx s = {.log_ctx = log_ctx};
    int ret = load_image_api(&s);
    if (ret < 0)
        return ret;

    struct file_colors colors = {0};
    ret = s.AImageDecoder_createFromBuffer(data, size, &s.decoder);
    if (ret != ANDROID_IMAGE_DECODER_SUCCESS) {
        LOG(&s, INFO, "the image is not supported by the image decoder: %d", ret);
        ret = AVERROR(ENOSYS);
        goto end;
    }

    ret = probe_file_colors(&s, data, size, &colors);
    if (ret >= 0)
        ret = decode(&s, &colors, framep);

end:
    av_buffer_unref(&colors.icc);
    if (s.decoder)
        s.AImageDecoder_delete(s.decoder);
    dlclose(s.libjnigraphics_handle);
    return ret;
}
