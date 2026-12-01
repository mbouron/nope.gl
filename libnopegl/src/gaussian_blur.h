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

#ifndef GAUSSIAN_BLUR_H
#define GAUSSIAN_BLUR_H

#include <stdint.h>

#include <nopegpu/nopegpu.h>

struct ngl_ctx;
struct image_resource;
struct rtt_ctx;

/* Largest kernel radius, in texels */
#define NGLI_GAUSSIAN_BLUR_MAX_RADIUS 126

/* Separable Gaussian blur of an image into a render target: a horizontal pass, then a vertical one */
struct gaussian_blur;

struct gaussian_blur *ngli_gaussian_blur_create(struct ngl_ctx *ctx);

/*
 * The source is sampled through its resource; the render target of the
 * vertical pass has the format dst_format, the intermediate texture the
 * format tmp_format and the wrap mode tmp_wrap. With linear, the colors are
 * blurred in linear light.
 */
int ngli_gaussian_blur_init(struct gaussian_blur *s, struct image_resource *src, enum ngpu_wrap tmp_wrap,
                            enum ngpu_format tmp_format, enum ngpu_format dst_format, int linear);

/* Kernel of each pass (horizontal, vertical): the standard deviation and the radius in texels */
int ngli_gaussian_blur_set_kernels(struct gaussian_blur *s, const float *sigma, const int32_t *radius);

/* Radius covering the Gaussian of standard deviation sigma in texels, at most the largest one */
int32_t ngli_gaussian_blur_get_radius(float sigma);

/* Blur through an intermediate texture at the source size, then render to the destination size */
int ngli_gaussian_blur_draw(struct gaussian_blur *s, struct rtt_ctx *dst);

/* Release the intermediate texture and the resources of the pipelines */
void ngli_gaussian_blur_release(struct gaussian_blur *s);

void ngli_gaussian_blur_freep(struct gaussian_blur **sp);

#endif
