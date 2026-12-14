/*
 * Copyright 2024 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#ifndef NODE_MEDIA_H
#define NODE_MEDIA_H

#include "config.h"

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <nopemedia/nopemedia.h>

#include "timerange.h"
#include "utils/job_queue.h"

struct duration_job {
    struct nmd_ctx *player;
    int ret;
    double duration;
};

struct image_job {
    struct nmd_ctx *player;
    struct nmd_frame *frame;
    struct ngli_fence fence;
};

struct release_job {
    struct release_job *next;
    struct ngli_fence fence;
    struct nmd_ctx *player;
    struct image_job *image_job;
};

struct media_priv {
    struct nmd_ctx *player;
    struct nmd_frame *frame;
    int last_frame_ret;
    bool has_info;
    bool is_image;
    bool image_update_pending;
    struct image_job *image_job;
    double start_time;
    double end_time;
    double duration;
    double timebase;
    struct ngli_timerange loop_range;
    struct ngli_timerange loop_inputs[2];
    struct ngli_timerange next_loop_range;
    struct duration_job duration_job;
    struct ngli_fence duration_fence;
    struct release_job *release_jobs;
};

#endif
