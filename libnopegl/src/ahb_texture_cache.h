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

#ifndef AHB_TEXTURE_CACHE_H
#define AHB_TEXTURE_CACHE_H

#include <android/hardware_buffer.h>
#include <stdint.h>

#include "libnopeutil/darray.h"

struct android_ctx;
struct ngpu_texture;
struct ngpu_ycbcr_sampler_vk;

struct ahb_texture {
    AHardwareBuffer *buffer;
    struct ngpu_texture *texture;
    struct ngpu_ycbcr_sampler_vk *ycbcr_sampler;
    uint64_t last_map_index;
};

enum ahb_texture_cache_type {
    AHB_TEXTURE_CACHE_CUSTOMTEXTURE,
    AHB_TEXTURE_CACHE_MEDIACODEC,
};

struct ahb_texture_cache {
    enum ahb_texture_cache_type type;
    struct android_ctx *android_ctx;
    NPRIV_DARRAY(struct ahb_texture) entries;
    uint64_t map_index;
};

void ngli_ahb_texture_cache_init(struct ahb_texture_cache *s,
                                 struct android_ctx *android_ctx,
                                 enum ahb_texture_cache_type type);

const struct ahb_texture *ngli_ahb_texture_cache_get(struct ahb_texture_cache *s,
                                                     const AHardwareBuffer *buffer);

int ngli_ahb_texture_cache_add(struct ahb_texture_cache *s,
                               struct ahb_texture entry);

#endif
