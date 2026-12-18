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


#include <string.h>

#include <libavcodec/avcodec.h>
#include <libavutil/avassert.h>
#include <libavutil/avstring.h>
#include <libavutil/opt.h>
#include <libavutil/threadmessage.h>
#include <libavutil/time.h>
#include <libavutil/timestamp.h>

#include "internal.h"
#include "async.h"
#include "log.h"
#include "loop.h"
#include "libnopeutil/pthread_compat.h"
#include "libnopeutil/thread.h"

#include "mod_demuxing.h"
#include "mod_decoding.h"
#include "mod_filtering.h"
#include "platform_image.h"

struct async_context {
    void *log_ctx;
    const char *filename;
    const struct nmdi_opts *o;

    struct demuxing_ctx  *demuxer;
    struct decoding_ctx  *decoder;
    struct filtering_ctx *filterer;

    pthread_t demuxer_tid;
    pthread_t decoder_tid;
    pthread_t filterer_tid;
    pthread_t control_tid;

    int demuxer_started;
    int decoder_started;
    int filterer_started;
    int control_started;

    AVThreadMessageQueue *src_queue;        // user     <-> demuxer
    AVThreadMessageQueue *pkt_queue;        // demuxer  <-> decoder
    AVThreadMessageQueue *frames_queue;     // decoder  <-> filterer
    AVThreadMessageQueue *sink_queue;       // filterer <-> user

    AVThreadMessageQueue *ctl_in_queue;
    AVThreadMessageQueue *ctl_out_queue;

    int thread_stack_size;

    int64_t request_seek;
    int64_t seek_target;    // latest accepted seek in media time, including the initial start_time seek
    int64_t pass_number;    // pass number from the latest MSG_PASS consumed from sink_queue; 0 if none

    struct media_info info;
    struct nmdi_pass_timeline pass_timeline;
    int has_info;

    int modules_initialized;

    AVFrame *image;
    struct media_info image_info;
    struct nmdi_pass_timeline image_pass_timeline;

    int need_sync;

    int playing;

    struct nmdi_loop loop;
    int loop_initialized;
};

/* Send a message to the control input and fetch from the output until we get
 * it back */
static int send_wait_ctl_message(struct async_context *actx,
                                 struct message *msg)
{
    const int message_type = msg->type;
    const char *msg_type_str = nmdi_async_get_msg_type_string(message_type);
    TRACE(actx, "--> send %s", msg_type_str);
    int ret = av_thread_message_queue_send(actx->ctl_in_queue, msg, 0);
    if (ret < 0) {
        TRACE(actx, "couldn't send %s: %s", msg_type_str, av_err2str(ret));
        return ret;
    }
    TRACE(actx, "wait %s", msg_type_str);
    memset(msg, 0, sizeof(*msg));
    for (;;) {
        ret = av_thread_message_queue_recv(actx->ctl_out_queue, msg, 0);
        if (ret < 0 || msg->type == message_type)
            break;
        nmdi_msg_free_data(msg);
    }
    if (ret < 0)
        TRACE(actx, "couldn't get %s: %s", msg_type_str, av_err2str(ret));
    else
        TRACE(actx, "got %s", msg_type_str);
    return ret;
}

/* There might be some actions still processing in the control thread, so we
 * send a sync message to make sure every actions have been processed */
static int sync_control_thread(struct async_context *actx)
{
    if (actx->need_sync) {
        TRACE(actx, "need sync");
        struct message sync_msg = { .type = MSG_SYNC };
        int ret = send_wait_ctl_message(actx, &sync_msg);
        if (ret < 0)
            return ret;
        actx->need_sync = 0;
    } else {
        TRACE(actx, "no need to sync");
    }
    return 0;
}

static int fetch_mod_info(struct async_context *actx)
{
    TRACE(actx, "fetch module info");
    if (actx->has_info)
        return 0;

    int ret = sync_control_thread(actx);
    if (ret < 0)
        return ret;

    struct message msg = { .type = MSG_INFO };
    ret = send_wait_ctl_message(actx, &msg);
    if (ret < 0)
        return ret;
    av_assert0(msg.type == MSG_INFO);
    actx->info = msg.info.info;
    actx->pass_timeline = msg.info.pass_timeline;
    TRACE(actx, "info fetched: %dx%d duration=%s",
          actx->info.width, actx->info.height,
          PTS2TIMESTR(actx->info.duration));
    actx->has_info = 1;
    return 0;
}

struct async_context *nmdi_async_alloc_context(void)
{
    struct async_context *actx = av_mallocz(sizeof(*actx));
    if (!actx)
        return NULL;
    return actx;
}

static int64_t get_duration(struct async_context *actx)
{
    int64_t playback_start, playback_end;
    nmdi_loop_get_playback_range(&actx->loop, &playback_start, &playback_end);
    const int64_t duration = actx->info.duration;
    if (playback_end <= 0)
        return duration == AV_NOPTS_VALUE ? 0 : duration;
    return duration == AV_NOPTS_VALUE ? playback_end : FFMIN(duration, playback_end);
}

int nmdi_async_fetch_info(struct async_context *actx, struct nmd_info *info)
{
    int ret = fetch_mod_info(actx);
    if (ret < 0)
        return ret;
    info->width    = actx->info.width;
    info->height   = actx->info.height;
    info->duration = get_duration(actx) * av_q2d(AV_TIME_BASE_Q);
    info->is_image = actx->info.is_image;
    info->timebase[0] = actx->info.timebase.num;
    info->timebase[1] = actx->info.timebase.den;
    info->sample_aspect_ratio[0] = actx->info.sample_aspect_ratio.num;
    info->sample_aspect_ratio[1] = actx->info.sample_aspect_ratio.den;
    return 0;
}

void nmdi_async_set_playback_range(struct async_context *actx, int64_t start, int64_t end)
{
    nmdi_loop_set_playback_range(&actx->loop, start, end);
}

int64_t nmdi_async_get_playback_stopped_at(struct async_context *actx)
{
    return nmdi_loop_get_playback_stopped_at(&actx->loop);
}

void nmdi_async_clear_playback_stopped_at(struct async_context *actx)
{
    nmdi_loop_set_playback_stopped_at(&actx->loop, AV_NOPTS_VALUE);
}

int64_t nmdi_async_set_loop(struct async_context *actx, int64_t start, int64_t end)
{
    return nmdi_loop_set(&actx->loop, start, end);
}

int nmdi_async_get_pass(struct async_context *actx, int64_t pass_number, struct nmdi_pass *dst)
{
    return nmdi_loop_get_pass(&actx->loop, pass_number, dst);
}

void nmdi_async_release_pass_history(struct async_context *actx, int64_t pass_number)
{
    nmdi_loop_release_pass_history(&actx->loop, pass_number);
}

int nmdi_async_get_empty_pass(struct async_context *actx, struct nmdi_pass *dst)
{
    return nmdi_loop_get_empty_pass(&actx->loop, dst);
}

int nmdi_async_get_pass_timeline(struct async_context *actx, struct nmdi_pass_timeline *timeline)
{
    int ret = fetch_mod_info(actx);
    if (ret < 0)
        return ret;
    *timeline = actx->pass_timeline;
    return 0;
}

int nmdi_async_pop_frame(struct async_context *actx, AVFrame **framep)
{
    int ret;

    *framep = NULL;

    ret = sync_control_thread(actx);
    if (ret < 0)
        return ret;

    if (!actx->playing) {
        TRACE(actx, "not playing, start modules");
        ret = nmdi_async_start(actx);
        if (ret < 0)
            return ret;
        ret = sync_control_thread(actx);
        if (ret < 0)
            return ret;
    }

    TRACE(actx, "fetching a frame from the sink");
    struct message msg;
    ret = av_thread_message_queue_recv(actx->sink_queue, &msg, 0);
    if (ret < 0) {
        TRACE(actx, "couldn't fetch frame from sink because %s", av_err2str(ret));
        av_thread_message_queue_set_err_send(actx->sink_queue, ret);
        return ret;
    }
    if (msg.type == MSG_FRAME) {
        *framep = msg.frame.frame;
        return 0;
    }
    av_assert0(msg.type == MSG_PASS);
    actx->pass_number = msg.pass.number;
    TRACE(actx, "loop pass %" PRId64 " starts", actx->pass_number);
    return NMDI_RET_END_OF_PASS;
}

int64_t nmdi_async_get_pass_number(const struct async_context *actx)
{
    return actx->pass_number;
}

int nmdi_async_get_seek_target(struct async_context *actx, int64_t *target)
{
    int ret = sync_control_thread(actx);
    if (ret < 0)
        return ret;
    *target = actx->seek_target;
    return 0;
}

int nmdi_async_seek(struct async_context *actx, int64_t ts)
{
    TRACE(actx, "--> send seek msg @ %s", PTS2TIMESTR(ts));
    nmdi_loop_set_playback_stopped_at(&actx->loop, AV_NOPTS_VALUE);
    actx->pass_number = 0;
    struct message msg = {
        .type = MSG_SEEK,
        .seek.ts = ts,
    };
    int ret = av_thread_message_queue_send(actx->ctl_in_queue, &msg, 0);
    if (ret < 0) {
        av_thread_message_queue_set_err_recv(actx->ctl_in_queue, ret);
        return ret;
    }
    actx->need_sync = 1;
    return 0;
}

int nmdi_async_start(struct async_context *actx)
{
    TRACE(actx, "--> send start msg");
    struct message msg = { .type = MSG_START };
    int ret = av_thread_message_queue_send(actx->ctl_in_queue, &msg, 0);
    if (ret < 0) {
        av_thread_message_queue_set_err_recv(actx->ctl_in_queue, ret);
        return ret;
    }
    actx->need_sync = 1;
    return 0;
}

int nmdi_async_stop(struct async_context *actx)
{
    TRACE(actx, "--> send stop msg");
    nmdi_loop_set_playback_stopped_at(&actx->loop, AV_NOPTS_VALUE);
    actx->pass_number = 0;
    struct message msg = { .type = MSG_STOP };
    int ret = av_thread_message_queue_send(actx->ctl_in_queue, &msg, 0);
    if (ret < 0) {
        av_thread_message_queue_set_err_recv(actx->ctl_in_queue, ret);
        return ret;
    }
    actx->need_sync = 1;
    return 0;
}

static AVRational get_sample_aspect_ratio(const AVStream *st)
{
    const AVRational container = st->sample_aspect_ratio;
    if (container.num > 0 && container.den > 0)
        return container;
    const AVRational codec = st->codecpar->sample_aspect_ratio;
    if (codec.num > 0 && codec.den > 0)
        return codec;
    return av_make_q(0, 1);
}

static void fill_info(const struct async_context *actx, struct media_info *info)
{
    const AVStream *st = nmdi_demuxing_get_stream(actx->demuxer);
    const int is_image = nmdi_demuxing_is_image(actx->demuxer);
    *info = (struct media_info){
        .width    = st->codecpar->width,
        .height   = st->codecpar->height,
        .duration = nmdi_demuxing_probe_duration(actx->demuxer),
        .is_image = is_image,
        .timebase = st->time_base,
        .sample_aspect_ratio = is_image ? av_make_q(0, 1) : get_sample_aspect_ratio(st),
    };

    if (!info->timebase.num || !info->timebase.den) {
        LOG(actx, WARNING, "Invalid timebase %d/%d, assuming 1/1",
            info->timebase.num, info->timebase.den);
        info->timebase = av_make_q(1, 1);
    }
}

/* Orientation of a still image: EXIF orientation (JPEG, PNG, WebP), HEIF transformations */
static const int32_t *get_display_matrix(const AVFrame *frame, const AVStream *st)
{
    const AVFrameSideData *sd = av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX);
    if (sd && sd->size >= 9 * sizeof(int32_t))
        return (const int32_t *)sd->data;
    const AVPacketSideData *psd = av_packet_side_data_get(st->codecpar->coded_side_data,
                                                          st->codecpar->nb_coded_side_data,
                                                          AV_PKT_DATA_DISPLAYMATRIX);
    if (psd && psd->size >= 9 * sizeof(int32_t))
        return (const int32_t *)psd->data;
    return NULL;
}

/* Attach the display matrix of the stream (HEIF transformations) to the frame */
static int set_display_matrix(AVFrame *frame, const int32_t *matrix)
{
    if (av_frame_get_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX))
        return 0;
    AVFrameSideData *sd = av_frame_new_side_data(frame, AV_FRAME_DATA_DISPLAYMATRIX, 9 * sizeof(int32_t));
    if (!sd)
        return AVERROR(ENOMEM);
    memcpy(sd->data, matrix, 9 * sizeof(int32_t));
    return 0;
}

/*
 * Decode, apply orientation (unless skip_orientation is set), filter and
 * keep a still image on the control thread: the modules are released
 * afterwards, no thread nor decoder remains for an image.
 */
static int decode_image(struct async_context *actx)
{
    AVFrame *frame = NULL;
    AVPacket *pkt = av_packet_alloc();
    if (!pkt)
        return AVERROR(ENOMEM);

    int ret;
    for (;;) {
        ret = nmdi_demuxing_read_packet(actx->demuxer, pkt);
        if (ret < 0)
            break;
        ret = nmdi_decoding_decode_image(actx->decoder, pkt, &frame);
        av_packet_unref(pkt);
        if (ret < 0 || frame)
            break;
    }
    av_packet_free(&pkt);

    if (ret == AVERROR_EOF)
        ret = nmdi_decoding_decode_image(actx->decoder, NULL, &frame);
    if (ret >= 0 && !frame)
        ret = AVERROR_INVALIDDATA;
    if (ret < 0) {
        LOG(actx, ERROR, "Unable to decode the image: %s", av_err2str(ret));
        return ret == AVERROR_EOF ? AVERROR_INVALIDDATA : ret;
    }

    /*
     * The media dimensions include orientation, before the user filters. With
     * skip_orientation, the frame keeps its display matrix instead.
     */
    const int32_t *matrix = get_display_matrix(frame, nmdi_demuxing_get_stream(actx->demuxer));
    int transpose = 0;
    const char *orientation_filters = NULL;
    if (matrix && actx->o->skip_orientation) {
        ret = set_display_matrix(frame, matrix);
        if (ret < 0) {
            av_frame_free(&frame);
            return ret;
        }
    } else if (matrix) {
        orientation_filters = nmdi_get_orientation_filters(matrix, &transpose);
    }
    fill_info(actx, &actx->image_info);
    actx->image_info.width = transpose ? frame->height : frame->width;
    actx->image_info.height = transpose ? frame->width : frame->height;
    actx->image_pass_timeline = *nmdi_demuxing_get_pass_timeline(actx->demuxer);

    ret = nmdi_filtering_filter_image(actx->filterer, orientation_filters, transpose, &frame);
    if (ret < 0) {
        av_frame_free(&frame);
        return ret;
    }
    actx->image = frame;

    nmdi_demuxing_free(&actx->demuxer);
    nmdi_decoding_free(&actx->decoder);
    nmdi_filtering_free(&actx->filterer);
    return 0;
}

static int initialize_modules_once(struct async_context *actx,
                                   const struct nmdi_opts *opts)
{
    int ret;

    if (actx->modules_initialized)
        return 0;

    av_assert0(!actx->demuxer && !actx->decoder && !actx->filterer);

#if HAVE_PLATFORM_IMAGE
    ret = nmdi_platform_image_decode_file(actx->log_ctx, actx->filename, opts,
                                         &actx->image, &actx->image_info);
    if (ret >= 0) {
        /* Unknown timeline, as without a duration: an image does not loop */
        actx->image_pass_timeline = (struct nmdi_pass_timeline){0};
        actx->modules_initialized = 1;
        return 0;
    }
    if (ret != AVERROR(ENOSYS))
        return ret;
#endif

    TRACE(actx, "alloc modules");
    actx->demuxer  = nmdi_demuxing_alloc();
    actx->decoder  = nmdi_decoding_alloc();
    actx->filterer = nmdi_filtering_alloc();
    if (!actx->demuxer || !actx->decoder || !actx->filterer)
        return AVERROR(ENOMEM);

    TRACE(actx, "initialize modules");

    ret = nmdi_demuxing_init(actx->log_ctx,
                             actx->demuxer,
                             actx->src_queue, actx->pkt_queue,
                             actx->filename, &actx->loop, opts);
    if (ret < 0)
        return ret;

    const int is_image = nmdi_demuxing_is_image(actx->demuxer);
    ret = nmdi_decoding_init(actx->log_ctx,
                             actx->decoder,
                             actx->pkt_queue, actx->frames_queue,
                             is_image,
                             nmdi_demuxing_get_stream(actx->demuxer),
                             nmdi_demuxing_get_pass_timeline(actx->demuxer),
                             &actx->loop, opts);
    if (ret < 0)
        return ret;

    /* Image orientation is handled by decode_image() */
    const double rotation = is_image ? 0.0 : nmdi_demuxing_probe_rotation(actx->demuxer);
    ret = nmdi_filtering_init(actx->log_ctx,
                              actx->filterer,
                              actx->frames_queue, actx->sink_queue,
                              nmdi_demuxing_get_stream(actx->demuxer),
                              nmdi_decoding_get_avctx(actx->decoder),
                              rotation,
                              &actx->loop, opts);
    if (ret < 0)
        return ret;

    if (is_image) {
        ret = decode_image(actx);
        if (ret < 0)
            return ret;
    }

    actx->modules_initialized = 1;
    return 0;
}

static int alloc_msg_queue(AVThreadMessageQueue **q, int n)
{
    int ret = av_thread_message_queue_alloc(q, n, sizeof(struct message));
    if (ret < 0)
        return ret;
    av_thread_message_queue_set_free_func(*q, nmdi_msg_free_data);
    return 0;
}

#define MODULE_THREAD_FUNC(name, action)                                        \
static void *name##_thread(void *arg)                                           \
{                                                                               \
    struct async_context *actx = arg;                                           \
    nmdi_thread_set_name("nmd/" AV_STRINGIFY(name));                            \
    TRACE(actx, "[>] " AV_STRINGIFY(action) " thread starting");                \
    nmdi_##action##_run(actx->name);                                            \
    TRACE(actx, "[<] " AV_STRINGIFY(action) " thread ending");                  \
    return NULL;                                                                \
}

#define START_MODULE_THREAD(name) do {                                          \
    if (actx->name##_started) {                                                 \
        TRACE(actx, "not starting " AV_STRINGIFY(name)                          \
              " thread: already running");                                      \
    } else {                                                                    \
        pthread_attr_t attr;                                                    \
        pthread_attr_t *attrp = NULL;                                           \
        if (actx->thread_stack_size > 0) {                                      \
            pthread_attr_init(&attr);                                           \
            if (ENABLE_DBG) {                                                   \
                size_t stack_size;                                              \
                pthread_attr_getstacksize(&attr, &stack_size);                  \
                TRACE(actx, "stack size before: %d", (int)stack_size);          \
                pthread_attr_setstacksize(&attr, actx->thread_stack_size);      \
                stack_size = 0;                                                 \
                pthread_attr_getstacksize(&attr, &stack_size);                  \
                TRACE(actx, "stack size after: %d", (int)stack_size);           \
            } else {                                                            \
                pthread_attr_setstacksize(&attr, actx->thread_stack_size);      \
            }                                                                   \
            attrp = &attr;                                                      \
        }                                                                       \
        int pthread_ret = pthread_create(&actx->name##_tid, attrp,              \
                                         name##_thread, actx);                  \
        if (attrp)                                                              \
            pthread_attr_destroy(attrp);                                        \
        if (pthread_ret) {                                                      \
            const int err = AVERROR(pthread_ret);                               \
            LOG(actx, ERROR, "Unable to start " AV_STRINGIFY(name)              \
                " thread: %s", av_err2str(err));                                \
        } else                                                                  \
            actx->name##_started = 1;                                           \
    }                                                                           \
} while (0)

#define JOIN_MODULE_THREAD(name) do {                                           \
    if (!actx->name##_started) {                                                \
        TRACE(actx, "not joining " AV_STRINGIFY(name) " thread: not running");  \
    } else {                                                                    \
        TRACE(actx, "joining " AV_STRINGIFY(name) " thread");                   \
        int ret = pthread_join(actx->name##_tid, NULL);                         \
        if (ret)                                                                \
            LOG(actx, ERROR, "Unable to join " AV_STRINGIFY(name) ": %s",       \
                av_err2str(AVERROR(ret)));                                      \
        TRACE(actx, AV_STRINGIFY(name) " thread joined");                       \
        actx->name##_started = 0;                                               \
    }                                                                           \
} while (0)

MODULE_THREAD_FUNC(demuxer,  demuxing)
MODULE_THREAD_FUNC(decoder,  decoding)
MODULE_THREAD_FUNC(filterer, filtering)

static int is_seek_possible(const struct async_context *actx)
{
    return nmdi_demuxing_probe_duration(actx->demuxer) != AV_NOPTS_VALUE;
}

static int op_start(struct async_context *actx)
{
    struct message msg;
    int64_t seek_to = AV_NOPTS_VALUE;
    const struct nmdi_opts *o = actx->o;

    TRACE(actx, "exec");

    int ret = initialize_modules_once(actx, o);
    if (ret < 0) {
        LOG(actx, ERROR, "initializing modules failed with %s", av_err2str(ret));
        return ret;
    }

    if (actx->image) {
        AVFrame *frame = av_frame_clone(actx->image);
        if (!frame)
            return AVERROR(ENOMEM);
        msg = (struct message){.type = MSG_FRAME, .frame.frame = frame};
        ret = av_thread_message_queue_send(actx->sink_queue, &msg, 0);
        if (ret < 0) {
            av_frame_free(&frame);
            return ret;
        }
        av_thread_message_queue_set_err_recv(actx->sink_queue, AVERROR_EOF);
        actx->request_seek = AV_NOPTS_VALUE;
        actx->seek_target = AV_NOPTS_VALUE;
        actx->playing = 1;
        return 0;
    }

    int64_t playback_start, playback_end;
    nmdi_loop_get_playback_range(&actx->loop, &playback_start, &playback_end);
    if (actx->request_seek != AV_NOPTS_VALUE) {
        TRACE(actx, "request seek is set to %s", PTS2TIMESTR(actx->request_seek));
        seek_to = actx->request_seek;
    } else if (playback_start) {
        TRACE(actx, "playback start is set to %s", PTS2TIMESTR(playback_start));
        seek_to = playback_start;
    }

    if (seek_to != AV_NOPTS_VALUE && !is_seek_possible(actx)) {
        LOG(actx, ERROR, "can not seek into media, ignoring seek");
        seek_to = AV_NOPTS_VALUE;
    }
    actx->seek_target = seek_to;

    if (seek_to != AV_NOPTS_VALUE) {
        TRACE(actx, "seek to: %s", PTS2TIMESTR(seek_to));

        msg = (struct message){
            .type = MSG_SEEK,
            .seek.ts = seek_to,
        };

        // Queue a seek request which we will pull out after the demuxer is started
        ret = av_thread_message_queue_send(actx->src_queue, &msg, 0);
        if (ret < 0) {
            LOG(actx, ERROR, "Unable to queue a seek message to the demuxer, shouldn't happen!");
            av_thread_message_queue_set_err_recv(actx->src_queue, ret);
            return ret;
        }
    }

    actx->request_seek = AV_NOPTS_VALUE;

    START_MODULE_THREAD(demuxer);
    START_MODULE_THREAD(decoder);
    START_MODULE_THREAD(filterer);
    if (!actx->demuxer_started ||
        !actx->decoder_started ||
        !actx->filterer_started)
        return AVERROR(ENOMEM);

    actx->playing = 1;

    if (seek_to != AV_NOPTS_VALUE) {
        TRACE(actx, "wait for seek (to %s) to come back", PTS2TIMESTR(seek_to));
        memset(&msg, 0, sizeof(msg));
        do {
            ret = av_thread_message_queue_recv(actx->sink_queue, &msg, 0);
            if (ret < 0) {
                av_thread_message_queue_set_err_send(actx->sink_queue, ret);
                return ret;
            }
            nmdi_msg_free_data(&msg);
        } while (msg.type != MSG_SEEK);
    }

    return 0;
}

static int op_info(struct async_context *actx, struct message *msg)
{
    const struct nmdi_opts *o = actx->o;

    // We need the demuxer to be initialized to be able to call demuxing_*()
    int ret = initialize_modules_once(actx, o);
    if (ret < 0) {
        LOG(actx, ERROR, "initializing modules failed with %s", av_err2str(ret));
        return ret;
    }

    if (actx->image) {
        msg->info.info = actx->image_info;
        msg->info.pass_timeline = actx->image_pass_timeline;
        return 0;
    }

    fill_info(actx, &msg->info.info);
    msg->info.pass_timeline = *nmdi_demuxing_get_pass_timeline(actx->demuxer);

    return 0;
}

static void kill_join_reset_workers(struct async_context *actx)
{
    TRACE(actx, "prevent modules from feeding and reading from the queues");
    av_thread_message_queue_set_err_send(actx->src_queue,    AVERROR_EXIT);
    av_thread_message_queue_set_err_send(actx->pkt_queue,    AVERROR_EXIT);
    av_thread_message_queue_set_err_send(actx->frames_queue, AVERROR_EXIT);
    av_thread_message_queue_set_err_send(actx->sink_queue,   AVERROR_EXIT);
    av_thread_message_queue_set_err_recv(actx->src_queue,    AVERROR_EXIT);
    av_thread_message_queue_set_err_recv(actx->pkt_queue,    AVERROR_EXIT);
    av_thread_message_queue_set_err_recv(actx->frames_queue, AVERROR_EXIT);
    av_thread_message_queue_set_err_recv(actx->sink_queue,   AVERROR_EXIT);

    // they won't fill the queues anymore, so we can empty them
    av_thread_message_flush(actx->src_queue);
    av_thread_message_flush(actx->pkt_queue);
    av_thread_message_flush(actx->frames_queue);
    av_thread_message_flush(actx->sink_queue);

    // now that we are sure the threads modules will stop by themselves, we can
    // join them
    TRACE(actx, "waiting for modules to end");
    JOIN_MODULE_THREAD(filterer);
    JOIN_MODULE_THREAD(decoder);
    JOIN_MODULE_THREAD(demuxer);

    // every worker ended, reset queues states
    av_thread_message_queue_set_err_send(actx->src_queue,    0);
    av_thread_message_queue_set_err_send(actx->pkt_queue,    0);
    av_thread_message_queue_set_err_send(actx->frames_queue, 0);
    av_thread_message_queue_set_err_send(actx->sink_queue,   0);
    av_thread_message_queue_set_err_recv(actx->src_queue,    0);
    av_thread_message_queue_set_err_recv(actx->pkt_queue,    0);
    av_thread_message_queue_set_err_recv(actx->frames_queue, 0);
    av_thread_message_queue_set_err_recv(actx->sink_queue,   0);
}

/* Forward the message to the modules if they are running, otherwise memorize
 * it for next time we start them */
static int op_seek(struct async_context *actx, struct message *seek_msg)
{
    const struct nmdi_opts *o = actx->o;

    TRACE(actx, "exec");

    // We need the demuxer to be initialized to be able to call demuxing_*()
    int ret = initialize_modules_once(actx, o);
    if (ret < 0) {
        LOG(actx, ERROR, "initializing modules failed with %s", av_err2str(ret));
        return ret;
    }

    if (actx->image || !is_seek_possible(actx)) {
        TRACE(actx, "can not seek into media, ignoring seek");
        return 0;
    }

    actx->request_seek = seek_msg->seek.ts;
    actx->seek_target = actx->request_seek;

    if (!actx->playing)
        return 0;

    ret = av_thread_message_queue_send(actx->src_queue, seek_msg, 0);
    if (ret < 0) {
        /* If this errors out, it means the modules ended by themselves (no
         * stop requested by the user), so we delay the seek, reset the workers
         * and start them again */
        kill_join_reset_workers(actx);
        return op_start(actx);
    }

    // We were able to send a seek request, now we wait for it to return
    memset(seek_msg, 0, sizeof(*seek_msg));
    for (;;) {
        TRACE(actx, "seek request sent, wait for its return");
        ret = av_thread_message_queue_recv(actx->sink_queue, seek_msg, 0);
        if (ret < 0) {
            TRACE(actx, "unable to get request seek back");
            kill_join_reset_workers(actx);
            return op_start(actx);
        }
        nmdi_msg_free_data(seek_msg);
        if (seek_msg->type == MSG_SEEK)
            break;
    }

    return 0;
}

static void op_stop(struct async_context *actx)
{
    TRACE(actx, "exec");

    kill_join_reset_workers(actx);

    nmdi_demuxing_free(&actx->demuxer);
    nmdi_decoding_free(&actx->decoder);
    nmdi_filtering_free(&actx->filterer);
    av_frame_free(&actx->image);

    actx->modules_initialized = 0;
    actx->playing = 0;
    actx->request_seek = AV_NOPTS_VALUE;
    actx->seek_target = AV_NOPTS_VALUE;
}

static void *control_thread(void *arg)
{
    int ret = 0;
    struct async_context *actx = arg;

    LOG(actx, INFO, "starting");

    nmdi_thread_set_name("nmd/control");

    for (;;) {
        struct message msg;
        ret = av_thread_message_queue_recv(actx->ctl_in_queue, &msg, 0);
        if (ret < 0) {
            if (ret != AVERROR_EXIT) {
                LOG(actx, ERROR, "Unable to pull a message "
                    "from the async queue: %s", av_err2str(ret));
                continue;
            }
            break;
        }

        enum msg_type type = msg.type;
        TRACE(actx, "--- handling OP %s", nmdi_async_get_msg_type_string(type));

        switch (type) {
        case MSG_SEEK:
            ret = op_seek(actx, &msg);
            break;
        case MSG_START:
            // XXX: fetch info first?
            if (!actx->playing)
                ret = op_start(actx);
            break;
        case MSG_STOP:
            if (actx->playing)
                op_stop(actx);
            /* A seek can be pending even if playback has not started. */
            actx->request_seek = AV_NOPTS_VALUE;
            actx->seek_target = AV_NOPTS_VALUE;
            break;
        case MSG_INFO:
            ret = op_info(actx, &msg);
            break;
        case MSG_SYNC:
            break;
        default:
            av_assert0(0);
        }

        TRACE(actx, "<-- OP %s processed", nmdi_async_get_msg_type_string(type));

        if (ret < 0) {
            LOG(actx, ERROR, "Unable to honor %s message: %s",
                nmdi_async_get_msg_type_string(type), av_err2str(ret));
            nmdi_msg_free_data(&msg);
            break;
        }

        // Forward the message to the out queue now that it has been processed
        // if it's a sync OP
        if (type == MSG_INFO || type == MSG_SYNC) {
            TRACE(actx, "forward %s to control out queue",
                  nmdi_async_get_msg_type_string(type));
            ret = av_thread_message_queue_send(actx->ctl_out_queue, &msg, 0);
            if (ret < 0) {
                // shouldn't happen
                LOG(actx, ERROR, "Unable to forward %s message to the output async queue: %s",
                    nmdi_async_get_msg_type_string(type), av_err2str(ret));
                nmdi_msg_free_data(&msg);
            }
        }
    }

    if (ret < 0) {
        av_thread_message_queue_set_err_send(actx->ctl_in_queue, ret);
        av_thread_message_queue_set_err_recv(actx->ctl_out_queue, ret);
    }
    TRACE(actx, "control thread ending");
    op_stop(actx);

    return NULL;
}

int nmdi_async_init(struct async_context *actx, void *log_ctx,
                    const char *filename, const struct nmdi_opts *o)
{
    int ret;

    av_assert0(!actx->control_started);

    actx->log_ctx = log_ctx;
    actx->filename = filename;
    actx->o = o;
    actx->thread_stack_size = o->thread_stack_size;
    actx->request_seek = AV_NOPTS_VALUE;
    actx->seek_target = AV_NOPTS_VALUE;

    ret = nmdi_loop_init(&actx->loop);
    if (ret < 0)
        return ret;
    actx->loop_initialized = 1;
    nmdi_loop_set_playback_range(&actx->loop, o->start_time64, o->end_time64);

    TRACE(actx, "alloc modules queues");
    if ((ret = alloc_msg_queue(&actx->src_queue,    1))                 < 0 ||
        (ret = alloc_msg_queue(&actx->pkt_queue,    o->max_nb_packets)) < 0 ||
        (ret = alloc_msg_queue(&actx->frames_queue, o->max_nb_frames))  < 0 ||
        (ret = alloc_msg_queue(&actx->sink_queue,   o->max_nb_sink))    < 0)
        return ret;

    TRACE(actx, "allocate async queues");
    if ((ret = alloc_msg_queue(&actx->ctl_in_queue,  5)) < 0 ||
        (ret = alloc_msg_queue(&actx->ctl_out_queue, 5)) < 0)
        return ret;

    START_MODULE_THREAD(control);
    if (!actx->control_started)
        return AVERROR(ENOMEM); // XXX

    return 0;
}

const char *nmdi_async_get_msg_type_string(enum msg_type type)
{
    static const char * const s[NB_MSG] = {
        [MSG_FRAME]  = "frame",
        [MSG_PACKET] = "packet",
        [MSG_SEEK]   = "seek",
        [MSG_INFO]   = "info",
        [MSG_START]  = "start",
        [MSG_STOP]   = "stop",
        [MSG_SYNC]   = "sync",
        [MSG_LOOP]   = "loop",
        [MSG_PASS]   = "pass",
    };
    return s[type];
}

static void control_quit(struct async_context *actx)
{
    int stop_ret = nmdi_async_stop(actx);
    if (stop_ret >= 0)
        stop_ret = sync_control_thread(actx);
    if (stop_ret < 0)
        TRACE(actx, "unable to stop control thread cleanly: %s", av_err2str(stop_ret));
    av_thread_message_queue_set_err_send(actx->ctl_in_queue,  AVERROR_EXIT);
    av_thread_message_queue_set_err_send(actx->ctl_out_queue, AVERROR_EXIT);
    av_thread_message_queue_set_err_recv(actx->ctl_in_queue,  AVERROR_EXIT);
    av_thread_message_queue_set_err_recv(actx->ctl_out_queue, AVERROR_EXIT);
    av_thread_message_flush(actx->ctl_in_queue);
    av_thread_message_flush(actx->ctl_out_queue);
    JOIN_MODULE_THREAD(control);
}

int nmdi_nmdi_async_started(struct async_context *actx)
{
    int ret = sync_control_thread(actx);
    if (ret < 0)
        return ret;
    return actx->playing;
}

void nmdi_async_free(struct async_context **actxp)
{
    struct async_context *actx = *actxp;

    if (!actx)
        return;

    control_quit(actx);

    av_thread_message_queue_free(&actx->src_queue);
    av_thread_message_queue_free(&actx->pkt_queue);
    av_thread_message_queue_free(&actx->frames_queue);
    av_thread_message_queue_free(&actx->sink_queue);

    av_thread_message_queue_free(&actx->ctl_in_queue);
    av_thread_message_queue_free(&actx->ctl_out_queue);

    if (actx->loop_initialized)
        nmdi_loop_uninit(&actx->loop);

    TRACE(actx, "free done");

    av_freep(actxp);
}
