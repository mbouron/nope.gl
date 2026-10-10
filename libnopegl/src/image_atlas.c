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

#include <string.h>

#include <nopegpu/nopegpu.h>

#include "image_atlas.h"
#include "internal.h"
#include "log.h"
#include "nopegl/nopegl.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

#define IMAGE_ATLAS_WIDTH 2048
#define IMAGE_ATLAS_MAX_HEIGHT 4096
/* Transparent texels around each image: the levels up to 1/8 keep them apart */
#define IMAGE_ATLAS_PADDING 8
/* Distance between the layers of an image: a multiple of 8 texels, for the same filtering up to 1/8 */
#define IMAGE_ATLAS_LAYER_ALIGN 8

void ngli_image_atlas_init(struct image_atlas *s, struct ngl_ctx *ctx)
{
    memset(s, 0, sizeof(*s));
    s->ctx = ctx;
}

void ngli_image_atlas_clear(struct image_atlas *s)
{
    if (s->pixels)
        memset(s->pixels, 0, (size_t)IMAGE_ATLAS_WIDTH * s->height * 4);
    s->packer = (struct image_atlas_packer){0};
    s->changed = 1;
}

/* Rows of pixels, the new ones transparent */
static int resize(struct image_atlas *s, uint32_t height)
{
    if (height == s->height)
        return 0;
    uint8_t *pixels = ngli_realloc(s->pixels, (size_t)IMAGE_ATLAS_WIDTH * height, 4);
    if (!pixels)
        return NGL_ERROR_MEMORY;
    if (height > s->height)
        memset(pixels + (size_t)IMAGE_ATLAS_WIDTH * s->height * 4, 0,
               (size_t)IMAGE_ATLAS_WIDTH * (height - s->height) * 4);
    s->pixels = pixels;
    s->height = height;
    return 0;
}

static int grow(struct image_atlas *s, uint32_t height)
{
    if (height <= s->height)
        return 0;
    uint32_t new_height = s->height ? s->height : 256;
    while (new_height < height)
        new_height *= 2;
    return resize(s, new_height);
}

static uint32_t get_layer_stride(uint32_t width)
{
    return NGLI_ALIGN(width + 2 * IMAGE_ATLAS_PADDING, IMAGE_ATLAS_LAYER_ALIGN);
}

static uint32_t get_cell_width(uint32_t width, uint32_t nb_layers)
{
    return (nb_layers - 1) * get_layer_stride(width) + width + 2 * IMAGE_ATLAS_PADDING;
}

/* Position of the cell of an image, packed in rows */
static int pack(struct image_atlas_packer *s, uint32_t width, uint32_t height, uint32_t nb_layers, uint32_t *pos)
{
    const uint32_t cell_w = get_cell_width(width, nb_layers);
    const uint32_t cell_h = height + 2 * IMAGE_ATLAS_PADDING;
    if (cell_w > IMAGE_ATLAS_WIDTH)
        return NGL_ERROR_LIMIT_EXCEEDED;
    if (s->x + cell_w > IMAGE_ATLAS_WIDTH) {
        s->x = 0;
        s->y += s->row_height;
        s->row_height = 0;
    }
    if (s->y + cell_h > IMAGE_ATLAS_MAX_HEIGHT)
        return NGL_ERROR_LIMIT_EXCEEDED;
    pos[0] = s->x;
    pos[1] = s->y;
    s->x += cell_w;
    s->row_height = NGLI_MAX(s->row_height, cell_h);
    return 0;
}

int ngli_image_atlas_add(struct image_atlas *s, const uint8_t *pixels, uint32_t width, uint32_t height,
                         uint32_t nb_layers, uint32_t *rect)
{
    uint32_t pos[2];
    int ret = pack(&s->packer, width, height, nb_layers, pos);
    if (ret < 0)
        return ret;
    ret = grow(s, s->packer.y + s->packer.row_height);
    if (ret < 0)
        return ret;

    const uint32_t x0 = pos[0] + IMAGE_ATLAS_PADDING;
    const uint32_t y0 = pos[1] + IMAGE_ATLAS_PADDING;
    for (uint32_t i = 0; i < nb_layers; i++) {
        const uint8_t *layer = pixels + (size_t)i * width * height * 4;
        const uint32_t x = x0 + i * get_layer_stride(width);
        for (uint32_t y = 0; y < height; y++)
            memcpy(s->pixels + ((size_t)(y0 + y) * IMAGE_ATLAS_WIDTH + x) * 4, layer + (size_t)y * width * 4,
                   (size_t)width * 4);
    }
    rect[0] = x0;
    rect[1] = y0;
    rect[2] = x0 + width;
    rect[3] = y0 + height;
    s->changed = 1;
    return 0;
}

int ngli_image_atlas_fits(const struct image_atlas *s, uint32_t width, uint32_t height, uint32_t nb_layers)
{
    struct image_atlas_packer packer = s->packer;
    int ret = ngli_image_atlas_packer_add(&packer, width, height, nb_layers);
    if (ret < 0)
        return 0;
    return ngli_image_atlas_packer_get_texture_height(&packer) <= s->texture_height;
}

int ngli_image_atlas_finalize(struct image_atlas *s)
{
    if (s->texture && !s->changed)
        return 0;

    /* The pixels follow the texture, shrinking with it */
    const uint32_t height = ngli_image_atlas_packer_get_texture_height(&s->packer);
    int ret = resize(s, height);
    if (ret < 0)
        return ret;

    if (!s->texture || s->texture_height != height) {
        ngpu_texture_freep(&s->texture);
        s->texture = ngpu_texture_create(s->ctx->gpu_ctx);
        if (!s->texture)
            return NGL_ERROR_MEMORY;
        const struct ngpu_texture_params params = {
            .type          = NGPU_TEXTURE_TYPE_2D,
            .format        = NGPU_FORMAT_R8G8B8A8_UNORM,
            .width         = IMAGE_ATLAS_WIDTH,
            .height        = height,
            .min_filter    = NGPU_FILTER_LINEAR,
            .mag_filter    = NGPU_FILTER_LINEAR,
            .mipmap_filter = NGPU_MIPMAP_FILTER_LINEAR,
            .wrap_s        = NGPU_WRAP_CLAMP_TO_EDGE,
            .wrap_t        = NGPU_WRAP_CLAMP_TO_EDGE,
            .usage         = NGPU_TEXTURE_USAGE_TRANSFER_SRC_BIT | NGPU_TEXTURE_USAGE_TRANSFER_DST_BIT |
                             NGPU_TEXTURE_USAGE_SAMPLED_BIT,
        };
        if ((ret = ngpu_texture_init(s->texture, &params)) < 0)
            return ret;
        s->texture_height = height;
    }
    if ((ret = ngpu_texture_upload(s->texture, s->pixels, IMAGE_ATLAS_WIDTH)) < 0)
        return ret;
    ngpu_ctx_generate_texture_mipmap(s->ctx->gpu_ctx, s->texture);
    s->changed = 0;
    return 0;
}

void ngli_image_atlas_get_uv(const struct image_atlas *s, const uint32_t *rect, float *uv)
{
    uv[0] = (float)rect[0] / IMAGE_ATLAS_WIDTH;
    uv[1] = (float)rect[1] / (float)s->texture_height;
    uv[2] = (float)rect[2] / IMAGE_ATLAS_WIDTH;
    uv[3] = (float)rect[3] / (float)s->texture_height;
}

float ngli_image_atlas_get_layer_offset(const struct image_atlas *s, const uint32_t *rect)
{
    return (float)get_layer_stride(rect[2] - rect[0]) / IMAGE_ATLAS_WIDTH;
}

struct ngpu_texture *ngli_image_atlas_get_texture(const struct image_atlas *s)
{
    return s->texture;
}

void ngli_image_atlas_reset(struct image_atlas *s)
{
    ngpu_texture_freep(&s->texture);
    ngli_freep(&s->pixels);
    memset(s, 0, sizeof(*s));
}

int ngli_image_atlas_packer_add(struct image_atlas_packer *s, uint32_t width, uint32_t height, uint32_t nb_layers)
{
    uint32_t pos[2];
    return pack(s, width, height, nb_layers, pos);
}

uint32_t ngli_image_atlas_packer_get_texture_height(const struct image_atlas_packer *s)
{
    /* A transparent texel without image: the texture is always bound */
    uint32_t height = 1;
    while (height < s->y + s->row_height)
        height *= 2;
    return height;
}
