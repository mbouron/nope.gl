/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * Licensed to the Apache Software Foundation (ASF) under one
 * or more contributor license agreements. See the NOTICE file
 * distributed with this work for additional information
 * regarding copyright ownership. The ASF licenses this file
 * to you under the Apache License, Version 2.0 (the
 * "License"); you may not use this file except in compliance
 * with the License. You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing,
 * software distributed under the License is distributed on an
 * "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
 * KIND, either express or implied. See the License for the
 * specific language governing permissions and limitations
 * under the License.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <nopegl/nopegl.h>

#include "libnopeutil/pthread_compat.h"

#define CHECK(expr) do {                                                  \
    if (!(expr)) {                                                        \
        fprintf(stderr, "%s:%d: %s failed\n", __FILE__, __LINE__, #expr); \
        return -1;                                                        \
    }                                                                     \
} while (0)

struct consumer {
    pthread_mutex_t lock;
    pthread_cond_t cond;
    int ready;
    int resized;
    int valid;
    struct ngl_frame *frame;
    struct ngpu_texture *texture;
    struct ngpu_fence *fence;
};

static void *consume_frame(void *arg)
{
    struct consumer *s = arg;
    s->valid = 1;
    for (;;) {
        /* Read while the producer resizes, including its failure cleanup. */
        s->valid &= ngl_frame_get_texture(s->frame) == s->texture &&
                    ngl_frame_get_signal_fence(s->frame) == s->fence;

        pthread_mutex_lock(&s->lock);
        if (!s->ready) {
            s->ready = 1;
            pthread_cond_signal(&s->cond);
        }
        const int resized = s->resized;
        pthread_mutex_unlock(&s->lock);
        if (resized)
            break;
    }

    s->valid &= ngl_frame_get_texture(s->frame) == s->texture &&
                ngl_frame_get_signal_fence(s->frame) == s->fence;
    ngl_frame_release(s->frame, NULL);
    return NULL;
}

static int test_resize(enum ngl_backend_type backend, int fail, int recover)
{
    struct ngl_ctx *ctx = ngl_create();
    CHECK(ctx);
    const struct ngl_config config = {
        .backend = backend,
        .offscreen = 1,
        .width = 16,
        .height = 16,
    };
    CHECK(ngl_configure(ctx, &config) == 0);

    struct ngl_node *root = ngl_node_create(NGL_NODE_GROUP);
    struct ngl_scene *scene = ngl_scene_create();
    CHECK(root && scene);
    const struct ngl_scene_params params = ngl_scene_default_params(root);
    CHECK(ngl_scene_init(scene, &params) == 0);
    CHECK(ngl_set_scene(ctx, scene) == 0);
    ngl_scene_unrefp(&scene);

    struct ngl_draw_output output = {0};
    CHECK(ngl_draw(ctx, 0.0, &output) == 0);
    CHECK(output.frame);
    struct ngpu_texture *texture = ngl_frame_get_texture(output.frame);
    struct ngpu_fence *fence = ngl_frame_get_signal_fence(output.frame);
    CHECK(texture && fence);

    struct consumer consumer = {
        .frame = output.frame,
        .texture = texture,
        .fence = fence,
    };
    CHECK(pthread_mutex_init(&consumer.lock, NULL) == 0);
    CHECK(pthread_cond_init(&consumer.cond, NULL) == 0);
    pthread_t thread;
    CHECK(pthread_create(&thread, NULL, consume_frame, &consumer) == 0);
    pthread_mutex_lock(&consumer.lock);
    while (!consumer.ready)
        pthread_cond_wait(&consumer.cond, &consumer.lock);
    pthread_mutex_unlock(&consumer.lock);

    const uint32_t size = fail ? UINT32_MAX : 32;
    const int ret = ngl_resize(ctx, size, size);
    CHECK(fail ? ret < 0 : ret == 0);

    /* A resize failure must not end the consumer's frame lifetime. */
    CHECK(ngl_frame_get_texture(output.frame) == texture);
    CHECK(ngl_frame_get_signal_fence(output.frame) == fence);
    CHECK(ngl_configure(ctx, &config) == NGL_ERROR_BUSY);
    CHECK(ngl_frame_get_texture(output.frame) == texture);
    CHECK(fail ? ngl_draw(ctx, 1.0, NULL) == NGL_ERROR_INVALID_USAGE
               : ngl_draw(ctx, 1.0, NULL) == 0);
    pthread_mutex_lock(&consumer.lock);
    consumer.resized = 1;
    pthread_mutex_unlock(&consumer.lock);
    CHECK(pthread_join(thread, NULL) == 0);
    CHECK(consumer.valid);
    pthread_cond_destroy(&consumer.cond);
    pthread_mutex_destroy(&consumer.lock);

    if (recover) {
        CHECK(ngl_configure(ctx, &config) == 0);
        CHECK(ngl_get_scene_root(ctx) == root);
        CHECK(ngl_draw(ctx, 2.0, &output) == 0);
        CHECK(ngl_frame_get_texture(output.frame));
        ngl_frame_release(output.frame, NULL);
    }

    ngl_freep(&ctx);
    CHECK(!ctx);
    ngl_node_unrefp(&root);
    return 0;
}

int main(int argc, char **argv)
{
    CHECK(argc == 2);
    const char *names[] = {"opengl", "opengles", "vulkan"};
    const enum ngl_backend_type backends[] = {
        NGL_BACKEND_OPENGL, NGL_BACKEND_OPENGLES, NGL_BACKEND_VULKAN,
    };
    for (size_t i = 0; i < sizeof(backends) / sizeof(*backends); i++) {
        if (strcmp(argv[1], names[i]))
            continue;
        ngl_log_set_min_level(NGL_LOG_ERROR);
        CHECK(test_resize(backends[i], 0, 1) == 0);
        CHECK(test_resize(backends[i], 1, 1) == 0);
        CHECK(test_resize(backends[i], 1, 0) == 0);
        return 0;
    }
    fprintf(stderr, "unknown backend: %s\n", argv[1]);
    return 1;
}
