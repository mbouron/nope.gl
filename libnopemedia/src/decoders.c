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

#include "decoders.h"
#include "internal.h"
#include "log.h"

struct decoder_ctx *nmdi_decoder_alloc(void)
{
    struct decoder_ctx *ctx = av_mallocz(sizeof(*ctx));
    if (!ctx)
        return NULL;
    ctx->avctx = avcodec_alloc_context3(NULL);
    if (!ctx->avctx) {
        av_freep(&ctx);
        return NULL;
    }
    return ctx;
}

int nmdi_decoder_init(void *log_ctx,
                      struct decoder_ctx *ctx,
                      const struct decoder *dec,
                      const AVStream *stream,
                      int is_image,
                      struct decoding_ctx *decoding_ctx,
                      const struct nmdi_opts *opts)
{
    int ret;

    ctx->log_ctx = log_ctx;
    ctx->opaque = opts->opaque ? *(void **)opts->opaque : NULL;
    ctx->is_image = is_image;

    TRACE(ctx, "try to initialize private decoder");

    if (dec->priv_data_size) {
        ctx->priv_data = av_mallocz(dec->priv_data_size);
        if (!ctx->priv_data)
            return AVERROR(ENOMEM);
    }

    /* Copy the parameters because the stream may be freed after initialization */
    avcodec_parameters_to_context(ctx->avctx, stream->codecpar);
    ctx->st_timebase = stream->time_base;

    /*
     * Set a default channel layout if it is unspecified, so filters that rely
     * on it can operate properly. This notably allows the dynaudnorm filter to
     * work with WAV files.
     */
    AVChannelLayout *ch_layout = &ctx->avctx->ch_layout;
    if (ch_layout->order == AV_CHANNEL_ORDER_UNSPEC)
        av_channel_layout_default(ch_layout, ch_layout->nb_channels);

    ret = dec->init(ctx, opts);
    if (ret < 0) {
        if (dec->uninit)
            dec->uninit(ctx);
        av_freep(&ctx->priv_data);
        return ret;
    }

    ctx->dec = dec;
    ctx->decoding_ctx = decoding_ctx;
    return 0;
}

int nmdi_decoder_push_packet(struct decoder_ctx *ctx, const AVPacket *pkt)
{
    return ctx->dec->push_packet(ctx, pkt);
}

void nmdi_decoder_flush(struct decoder_ctx *ctx)
{
    TRACE(ctx, "flush");
    ctx->dec->flush(ctx);
}

void nmdi_decoder_free(struct decoder_ctx **ctxp)
{
    struct decoder_ctx *ctx = *ctxp;
    if (!ctx)
        return;
    if (ctx->dec && ctx->dec->uninit)
        ctx->dec->uninit(ctx);
    avcodec_free_context(&ctx->avctx);
    av_freep(&ctx->priv_data);
    av_freep(ctxp);
}
