/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#include <errno.h>
#include <string.h>

#include <libavformat/avformat.h>
#include <libavutil/bprint.h>
#include <libavutil/intreadwrite.h>

#include "internal.h"
#include "log.h"
#include "mod_filtering.h"
#include "platform_image.h"
#ifdef __ANDROID__
#include "android_asset.h"
#endif

struct platform_image_ctx {
    void *log_ctx;
    const char *filename;
};

/* The input of the demuxer, see nmdi_demuxing_init() */
static int open_input(const struct platform_image_ctx *s, AVIOContext **pbp)
{
    const char *filename = s->filename;
#ifdef __ANDROID__
    const size_t asset_prefix_len = strlen(NMDI_ANDROID_ASSET_PREFIX);
    if (!strncmp(filename, NMDI_ANDROID_ASSET_PREFIX, asset_prefix_len))
        return nmdi_android_asset_open(s->log_ctx, filename + asset_prefix_len, pbp);
#endif

    AVDictionary *opts = NULL;
    int ret = nmdi_set_input_options(&filename, &opts);
    if (ret < 0)
        return ret;
    ret = avio_open2(pbp, filename, AVIO_FLAG_READ, NULL, &opts);
    av_dict_free(&opts);
    return ret;
}

static void close_input(const struct platform_image_ctx *s, AVIOContext **pbp)
{
#ifdef __ANDROID__
    if (!strncmp(s->filename, NMDI_ANDROID_ASSET_PREFIX, strlen(NMDI_ANDROID_ASSET_PREFIX))) {
        nmdi_android_asset_close(pbp);
        return;
    }
#endif
    avio_closep(pbp);
}

/*
 * Read a HEIF or AVIF file after probing the container and checking its file
 * type box. Return AVERROR(ENOSYS) for other media or unreadable files.
 */
static int read_image_file(struct platform_image_ctx *s, AVBPrint *data)
{
    AVIOContext *pb = NULL;
    int ret = open_input(s, &pb);
    if (ret < 0)
        return AVERROR(ENOSYS);

    const AVInputFormat *format = NULL;
    ret = av_probe_input_buffer2(pb, &format, s->filename, NULL, 0, 0);
    if (ret < 0 || format != av_find_input_format("mov")) {
        ret = ret == AVERROR(ENOMEM) ? ret : AVERROR(ENOSYS);
        goto end;
    }

    /* Box header followed by the major brand and minor version. */
    uint8_t ftyp[24];
    int header_size = 8;
    int ftyp_len = 16;
    ret = avio_read(pb, ftyp, ftyp_len);
    if (ret != ftyp_len || memcmp(ftyp + 4, "ftyp", 4)) {
        ret = AVERROR(ENOSYS);
        goto end;
    }
    uint64_t ftyp_size = AV_RB32(ftyp);
    if (ftyp_size == 1) {
        ftyp_size = AV_RB64(ftyp + 8);
        header_size = 16;
        ret = avio_read(pb, ftyp + ftyp_len, 8);
        ftyp_len += 8;
        if (ret != 8 || ftyp_size < (uint64_t)ftyp_len) {
            ret = AVERROR(ENOSYS);
            goto end;
        }
    }
    if ((ftyp_size && (ftyp_size < (uint64_t)ftyp_len || (ftyp_size - header_size) % 4)) ||
        !nmdi_is_image_brand((const char *)ftyp + header_size)) {
        ret = AVERROR(ENOSYS);
        goto end;
    }

    av_bprint_init(data, 0, AV_BPRINT_SIZE_UNLIMITED);
    av_bprint_append_data(data, (const char *)ftyp, ftyp_len);
    ret = avio_read_to_bprint(pb, data, SIZE_MAX);
    if (ret >= 0 && !av_bprint_is_complete(data))
        ret = AVERROR(ENOMEM);
    if (ret >= 0 && (ftyp_size > data->len || (!ftyp_size && (data->len - header_size) % 4)))
        ret = AVERROR_INVALIDDATA;
    if (ret < 0)
        av_bprint_finalize(data, NULL);

end:
    close_input(s, &pb);
    return ret < 0 ? ret : 0;
}

/*
 * HEIF and AVIF still image decoded by the platform image decoder (see
 * platform_image.h), without the demuxer and decoder: AVERROR(ENOSYS) for
 * another media. A platform decoder failure must not fall back to FFmpeg.
 */
int nmdi_platform_image_decode_file(void *log_ctx, const char *filename, const struct nmdi_opts *o,
                                   AVFrame **framep, struct media_info *info)
{
    if (o->avselect != NMD_SELECT_VIDEO || o->stream_idx >= 0 || !nmdi_platform_image_is_available())
        return AVERROR(ENOSYS);

    /* Reopening a descriptor after probing would lose the bytes buffered by AVIO. */
    if (!strncmp(filename, "fd:", 3) || !strncmp(filename, "pipe:", 5))
        return AVERROR(ENOSYS);

    struct platform_image_ctx s = {.log_ctx = log_ctx, .filename = filename};
    struct filtering_ctx *filterer = NULL;
    AVCodecParameters *par = NULL;
    AVFrame *frame = NULL;

    AVBPrint data;
    int ret = read_image_file(&s, &data);
    if (ret < 0)
        return ret;
    ret = nmdi_platform_image_decode_buffer(log_ctx, (const uint8_t *)data.str, data.len, &frame);
    av_bprint_finalize(&data, NULL);
    if (ret < 0) {
        LOG(&s, ERROR, "Unable to decode the image with the platform image decoder: %s", av_err2str(ret));
        return ret == AVERROR(ENOSYS) ? AVERROR_DECODER_NOT_FOUND : ret;
    }

    /* Orientation is applied, report the dimensions before the user filters */
    *info = (struct media_info){
        .width    = frame->width,
        .height   = frame->height,
        .duration = AV_NOPTS_VALUE,
        .is_image = 1,
        .timebase = AV_TIME_BASE_Q,
        .sample_aspect_ratio = av_make_q(0, 1),
    };

    par = avcodec_parameters_alloc();
    filterer = nmdi_filtering_alloc();
    if (!par || !filterer) {
        ret = AVERROR(ENOMEM);
        goto end;
    }
    par->codec_type = AVMEDIA_TYPE_VIDEO;
    par->format = frame->format;
    par->width = frame->width;
    par->height = frame->height;
    par->sample_aspect_ratio = av_make_q(1, 1);

    ret = nmdi_filtering_init_image(log_ctx, filterer, par, AV_TIME_BASE_Q, o);
    if (ret < 0)
        goto end;
    ret = nmdi_filtering_filter_image(filterer, NULL, 0, &frame);
    if (ret < 0)
        goto end;

    *framep = frame;
    frame = NULL;

end:
    av_frame_free(&frame);
    avcodec_parameters_free(&par);
    nmdi_filtering_free(&filterer);
    return ret;
}
