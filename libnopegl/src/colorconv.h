/*
 * Copyright 2019-2022 GoPro Inc.
 * Copyright 2019-2022 Clément Bœsch <u pkh.me>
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

#ifndef COLORCONV_H
#define COLORCONV_H

#include "image.h"
#include "params.h"

#define NGLI_COLORCONV_SPACE_SRGB   0
#define NGLI_COLORCONV_SPACE_HSL    1
#define NGLI_COLORCONV_SPACE_HSV    2

extern const struct param_choices ngli_colorconv_colorspace_choices;

struct ngli_mat4 ngli_colorconv_get_ycbcr_to_rgb_color_matrix(const struct color_info *info, int depth, float scale);
struct ngli_mat4 ngli_colorconv_get_mapping_color_matrix(const struct color_info *info, int dst_primaries);
struct ngli_mat4 ngli_colorconv_get_primaries_color_matrix(int src_primaries, int dst_primaries);
bool ngli_colorconv_has_mapping(const struct color_info *info, int dst_primaries);

#define NGLI_COLORMAP_CURVE_SIZE 1024

struct ngli_colormap {
    struct ngli_mat4 matrix; // linear RGB to linear BT.709
    float curves[NGLI_COLORMAP_CURVE_SIZE][4]; // decoding curves of R, G and B, A unused
};

void ngli_colorconv_get_colormap(const struct color_info *info, struct ngli_colormap *colormap);
bool ngli_colormap_is_srgb(const struct ngli_colormap *colormap);

void ngli_colorconv_srgb2linear(float *dst, const float *srgb);
void ngli_colorconv_hsl2linear(float *dst, const float *hsl);
void ngli_colorconv_hsv2linear(float *dst, const float *hsv);

void ngli_colorconv_hsl2srgb(float *dst, const float *hsl);
void ngli_colorconv_hsv2srgb(float *dst, const float *hsv);

void ngli_colorconv_linear2srgb(float *dst, const float *rgb);

#endif
