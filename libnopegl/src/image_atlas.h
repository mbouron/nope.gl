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

#ifndef IMAGE_ATLAS_H
#define IMAGE_ATLAS_H

#include <stdint.h>

struct ngl_ctx;
struct ngpu_texture;

/* Images packed in rows, without their pixels */
struct image_atlas_packer {
    uint32_t x, y; /* next position in the current row */
    uint32_t row_height;
};

/*
 * Premultiplied RGBA images packed in rows into a mipmapped texture. Each
 * image keeps a transparent border around it, so that the smaller levels do
 * not mix the images. The layers of an image, sampled at the same position,
 * are side by side.
 */
struct image_atlas {
    struct ngl_ctx *ctx;
    uint8_t *pixels; /* IMAGE_ATLAS_WIDTH texels per row */
    uint32_t height; /* rows allocated */
    struct image_atlas_packer packer;
    struct ngpu_texture *texture;
    uint32_t texture_height;
    int changed; /* since the upload */
};

void ngli_image_atlas_init(struct image_atlas *s, struct ngl_ctx *ctx);

/* Remove the images, keeping the allocations */
void ngli_image_atlas_clear(struct image_atlas *s);

/*
 * Add an image of nb_layers layers one after the other in pixels, rect
 * receiving the position of the first in texels (x0, y0, x1, y1).
 * Return NGL_ERROR_LIMIT_EXCEEDED when the atlas is full.
 */
int ngli_image_atlas_add(struct image_atlas *s, const uint8_t *pixels, uint32_t width, uint32_t height,
                         uint32_t nb_layers, uint32_t *rect);

/* Whether an image fits in the texture uploaded, without growing it */
int ngli_image_atlas_fits(const struct image_atlas *s, uint32_t width, uint32_t height, uint32_t nb_layers);

/* Upload the images and their mipmaps if they changed, within the frame */
int ngli_image_atlas_finalize(struct image_atlas *s);

/* Texture coordinates of an image (u0, v0, u1, v1), of its first layer */
void ngli_image_atlas_get_uv(const struct image_atlas *s, const uint32_t *rect, float *uv);

/* Distance between the layers of an image along u */
float ngli_image_atlas_get_layer_offset(const struct image_atlas *s, const uint32_t *rect);

struct ngpu_texture *ngli_image_atlas_get_texture(const struct image_atlas *s);

void ngli_image_atlas_reset(struct image_atlas *s);

/* Pack an image as ngli_image_atlas_add() does, NGL_ERROR_LIMIT_EXCEEDED when the atlas is full */
int ngli_image_atlas_packer_add(struct image_atlas_packer *s, uint32_t width, uint32_t height, uint32_t nb_layers);

/* Height of the texture of the images packed */
uint32_t ngli_image_atlas_packer_get_texture_height(const struct image_atlas_packer *s);

#endif
