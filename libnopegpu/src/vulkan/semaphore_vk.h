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

#ifndef NGPU_SEMAPHORE_VK_H
#define NGPU_SEMAPHORE_VK_H

#include <vulkan/vulkan.h>

#include "libnopeutil/refcount.h"

struct ngpu_ctx;

struct ngpu_semaphore_vk {
    struct npriv_rc rc;
    struct ngpu_ctx *gpu_ctx;
    VkSemaphore sem;
};

NPRIV_RC_CHECK_STRUCT(ngpu_semaphore_vk);

struct ngpu_semaphore_vk *ngpu_semaphore_vk_create(struct ngpu_ctx *gpu_ctx);
int ngpu_semaphore_vk_init_from_sync_file(struct ngpu_semaphore_vk *s, int fence_fd);
struct ngpu_semaphore_vk *ngpu_semaphore_vk_ref(struct ngpu_semaphore_vk *s);
void ngpu_semaphore_vk_unrefp(struct ngpu_semaphore_vk **sp);

#endif
