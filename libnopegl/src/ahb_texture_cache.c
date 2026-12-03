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

#include "config.h"

#include <nopegpu/nopegpu.h>

#if defined(BACKEND_VK)
#include <nopegpu/nopegpu_vulkan.h>
#endif

#include "ahb_texture_cache.h"
#include "android_ctx.h"
#include "log.h"

static const size_t max_entries[] = {
    [AHB_TEXTURE_CACHE_CUSTOMTEXTURE] = 4,
    [AHB_TEXTURE_CACHE_MEDIACODEC]    = 64, /* Android BufferQueue limit */
};

static void reset_ahb_texture(void *user_arg, void *data)
{
    struct android_ctx *android_ctx = user_arg;
    struct ahb_texture *entry = data;
    ngpu_texture_freep(&entry->texture);
#if defined(BACKEND_VK)
    ngpu_ycbcr_sampler_vk_unrefp(&entry->ycbcr_sampler);
#endif
    android_ctx->AHardwareBuffer_release(entry->buffer);
}

void ngli_ahb_texture_cache_init(struct ahb_texture_cache *s, struct android_ctx *android_ctx,
                                 enum ahb_texture_cache_type type)
{
    s->type = type;
    s->android_ctx = android_ctx;
    npriv_darray_set_free_func(&s->entries, reset_ahb_texture, android_ctx);
}

static bool is_stale(const struct ahb_texture_cache *s, const struct ahb_texture *entry)
{
    return s->map_index - entry->last_map_index > max_entries[s->type];
}

static void evict_lru_ahb_texture(struct ahb_texture_cache *s)
{
    size_t lru_index = 0;
    for (size_t i = 1; i < s->entries.count; i++) {
        if (s->entries.data[i].last_map_index < s->entries.data[lru_index].last_map_index)
            lru_index = i;
    }
    npriv_darray_remove(&s->entries, lru_index);
}

const struct ahb_texture *ngli_ahb_texture_cache_get(struct ahb_texture_cache *s, const AHardwareBuffer *buffer)
{
    s->map_index++;
    npriv_darray_remove_if(&s->entries, is_stale, s);

    npriv_darray_foreach(entry, &s->entries) {
        if (entry->buffer == buffer) {
            entry->last_map_index = s->map_index;
            return entry;
        }
    }

    if (s->entries.count == max_entries[s->type]) {
        if (s->type == AHB_TEXTURE_CACHE_MEDIACODEC) {
            LOG(WARNING, "more than %zu buffers in the image reader queue", s->entries.count);
            npriv_darray_clear(&s->entries);
        } else {
            evict_lru_ahb_texture(s);
        }
    }
    return NULL;
}

int ngli_ahb_texture_cache_add(struct ahb_texture_cache *s, struct ahb_texture entry)
{
    /* Hold a buffer reference so its address remains a valid cache key. */
    s->android_ctx->AHardwareBuffer_acquire(entry.buffer);
    entry.last_map_index = s->map_index;
    if (npriv_darray_try_push(&s->entries, entry) < 0) {
        reset_ahb_texture(s->android_ctx, &entry);
        return NGL_ERROR_MEMORY;
    }
    return 0;
}
