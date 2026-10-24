/*
 * Copyright 2018-2022 GoPro Inc.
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

#ifndef HWCONV_H
#define HWCONV_H

#include <stdbool.h>
#include <nopegpu/nopegpu.h>

#include "colorconv.h"
#include "image.h"
#include "pipeline.h"

struct ngl_ctx;

enum hwconv_type {
    HWCONV_TYPE_DEFAULT,
    HWCONV_TYPE_HLG,
    HWCONV_TYPE_PQ,
    HWCONV_TYPE_COLORMAP,
};

struct hwconv {
    struct ngl_ctx *ctx;
    struct ngli_image_params src_params;
    enum hwconv_type type;

    struct ngpu_rendertarget *rt;
    struct ngpu_pgcraft *crafter;
    struct ngli_pipeline *pipeline;
    struct image_resource *input_image;
    struct ngpu_block_desc block_desc;
    int32_t block_index; // conversion parameters (HLG, PQ, colormap), -1 if none
    struct ngpu_texture *curves;
    struct ngli_mat4 colormap_matrix;
};

bool ngli_hwconv_is_layout_supported(enum ngli_image_layout layout);

int ngli_hwconv_init(struct hwconv *hwconv, struct ngl_ctx *ctx,
                     const struct ngli_image *dst_image,
                     const struct ngli_image_params *src_params,
                     const struct ngli_colormap *colormap);

int ngli_hwconv_convert_image(struct hwconv *hwconv, const struct ngli_image *image);
void ngli_hwconv_reset(struct hwconv *texconv);

#endif
