/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2023 Nope Forge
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

#include <math.h>
#include <string.h>

#include <nopegpu/nopegpu.h>

#include "gaussian_blur.h"
#include "image.h"
#include "internal.h"
#include "log.h"
#include "pipeline.h"
#include "rtt.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/utils.h"

/* GLSL shaders */
#include "blur_gaussian_vert.h"
#include "blur_gaussian_frag.h"

/* A kernel of radius r needs r paired fetches and one unpaired fetch */
#define MAX_FETCHES (NGLI_GAUSSIAN_BLUR_MAX_RADIUS + 1)

struct pass_data {
    float direction[2];
    int32_t linear;
    int32_t nb_weights;
    float weights[2 * MAX_FETCHES]; /* offset and weight of each fetch */
};

struct gaussian_blur {
    struct ngl_ctx *ctx;
    struct image_resource *src;
    struct image_resource *tmp_image;
    enum ngpu_format tmp_format;
    enum ngpu_wrap tmp_wrap;
    struct rtt_ctx *tmp;
    int linear;

    struct ngpu_block_desc block_desc;
    size_t block_size;
    int32_t block_index;
    uint8_t *staging[2];

    struct ngpu_pgcraft *crafter;
    struct ngli_pipeline *pipelines[2];
};

struct gaussian_blur *ngli_gaussian_blur_create(struct ngl_ctx *ctx)
{
    struct gaussian_blur *s = ngli_calloc(1, sizeof(*s));
    if (!s)
        return NULL;
    s->ctx = ctx;
    return s;
}

static int init_pipeline(struct gaussian_blur *s, struct ngli_pipeline *pipeline, enum ngpu_format format)
{
    const struct ngpu_rendertarget_layout layout = {
        .nb_colors = 1,
        .colors[0].format = format,
    };
    const struct ngli_pipeline_params params = {
        .type     = NGPU_PIPELINE_TYPE_GRAPHICS,
        .graphics = {
            .topology     = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .state        = NGPU_GRAPHICS_STATE_DEFAULTS,
            .rt_layout    = layout,
            .vertex_state = ngpu_pgcraft_get_vertex_state(s->crafter),
        },
        .program       = ngpu_pgcraft_get_program(s->crafter),
        .layout_desc   = ngpu_pgcraft_get_bindgroup_layout_desc(s->crafter),
        .texture_infos = ngpu_pgcraft_get_texture_infos(s->crafter),
    };
    return ngli_pipeline_init(pipeline, &params);
}

int ngli_gaussian_blur_init(struct gaussian_blur *s, struct image_resource *src, enum ngpu_wrap tmp_wrap,
                            enum ngpu_format tmp_format, enum ngpu_format dst_format, int linear)
{
    struct ngpu_ctx *gpu_ctx = s->ctx->gpu_ctx;

    s->src = ngli_image_resource_ref(src);
    s->tmp_image = ngli_image_resource_create();
    if (!s->tmp_image)
        return NGL_ERROR_MEMORY;
    s->tmp_format = tmp_format;
    s->tmp_wrap = tmp_wrap;
    s->linear = linear;

    ngpu_block_desc_init(gpu_ctx, &s->block_desc, NGPU_BLOCK_LAYOUT_STD140);
    int ret;
    if ((ret = ngpu_block_desc_add_field(&s->block_desc, "direction", NGPU_TYPE_VEC2, 0)) < 0 ||
        (ret = ngpu_block_desc_add_field(&s->block_desc, "linear", NGPU_TYPE_I32, 0)) < 0 ||
        (ret = ngpu_block_desc_add_field(&s->block_desc, "nb_weights", NGPU_TYPE_I32, 0)) < 0 ||
        (ret = ngpu_block_desc_add_field(&s->block_desc, "weights", NGPU_TYPE_VEC2, MAX_FETCHES)) < 0)
        return ret;
    s->block_size = ngpu_block_desc_get_size(&s->block_desc, 0);
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->staging); i++) {
        s->staging[i] = ngli_calloc(1, s->block_size);
        if (!s->staging[i])
            return NGL_ERROR_MEMORY;
    }

    const struct ngpu_pgcraft_iovar vert_out_vars[] = {
        {.name = "tex_coord", .type = NGPU_TYPE_VEC2},
    };
    const struct ngpu_pgcraft_texture textures[] = {
        {
            .name      = "tex",
            .type      = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .precision = NGPU_PRECISION_HIGH,
            .stage     = NGPU_PROGRAM_STAGE_FRAG,
        },
    };
    const struct ngpu_pgcraft_block blocks[] = {
        {
            .name  = "pass",
            .type  = NGPU_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .stage = NGPU_PROGRAM_STAGE_FRAG,
            .block = &s->block_desc,
        },
    };
    const struct ngpu_pgcraft_params crafter_params = {
        .program_label    = "nopegl/gaussian-blur",
        .vert_base        = blur_gaussian_vert,
        .frag_base        = blur_gaussian_frag,
        .textures         = textures,
        .nb_textures      = NGLI_ARRAY_SIZE(textures),
        .blocks           = blocks,
        .nb_blocks        = NGLI_ARRAY_SIZE(blocks),
        .vert_out_vars    = vert_out_vars,
        .nb_vert_out_vars = NGLI_ARRAY_SIZE(vert_out_vars),
    };
    s->crafter = ngpu_pgcraft_create(gpu_ctx);
    if (!s->crafter)
        return NGL_ERROR_MEMORY;
    ret = ngpu_pgcraft_craft(s->crafter, &crafter_params);
    if (ret < 0)
        return ret;
    s->block_index = ngpu_pgcraft_get_block_index(s->crafter, "pass", NGPU_PROGRAM_STAGE_FRAG);

    const enum ngpu_format formats[] = {tmp_format, dst_format};
    struct image_resource *sources[] = {s->src, s->tmp_image};
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->pipelines); i++) {
        s->pipelines[i] = ngli_pipeline_create(gpu_ctx);
        if (!s->pipelines[i])
            return NGL_ERROR_MEMORY;
        if ((ret = init_pipeline(s, s->pipelines[i], formats[i])) < 0)
            return ret;
        ret = ngli_pipeline_set_image_source(s->pipelines[i], 0, sources[i]);
        if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
            return ret;
    }
    return 0;
}

#define O(i) (2 * (i))
#define W(i) (2 * (i) + 1)

/*
 * Weights of the interval [-radius, radius], as the integral of the Gaussian
 * over each texel (error function), which does not undersample small
 * standard deviations (< 0.8), fetched in pairs with the bilinear filtering:
 * radius + 1 fetches instead of 2 * radius + 1.
 * See:
 * - https://en.wikipedia.org/wiki/Error_function#Applications
 * - https://bartwronski.com/2021/10/31/practical-gaussian-filter-binomial-filter-and-small-sigma-gaussians
 */
static void set_kernel(struct pass_data *dst, float sigma, int32_t radius)
{
    float weights[2 * NGLI_GAUSSIAN_BLUR_MAX_RADIUS + 1];
    size_t nb_weights = 0;
    float sum = 0.f;
    const float sig = sigma * sqrtf(2.f);
    for (int32_t i = -radius; i <= radius; i++) {
        const float p1 = erff(((float)i - 0.5f) / sig);
        const float p2 = erff(((float)i + 0.5f) / sig);
        const float w = (p2 - p1) / 2.f;
        weights[nb_weights++] = w;
        sum += w;
    }
    for (size_t i = 0; i < nb_weights; i++)
        weights[i] /= sum;

    dst->nb_weights = 0;
    for (int32_t i = -radius; i < radius; i += 2) {
        const float w0 = weights[i + radius + 0];
        const float w1 = weights[i + radius + 1];
        const float w = w0 + w1;
        dst->weights[O(dst->nb_weights)] = w > 0.f ? (float)i + w1 / w : (float)i;
        dst->weights[W(dst->nb_weights)] = w;
        dst->nb_weights++;
    }
    dst->weights[O(dst->nb_weights)] = (float)radius;
    dst->weights[W(dst->nb_weights)] = weights[radius + radius];
    dst->nb_weights++;
}

int ngli_gaussian_blur_set_kernels(struct gaussian_blur *s, const float *sigma, const int32_t *radius)
{
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->staging); i++) {
        if (!(sigma[i] > 0.f) || radius[i] < 0 || radius[i] > NGLI_GAUSSIAN_BLUR_MAX_RADIUS)
            return NGL_ERROR_INVALID_ARG;
        struct pass_data data = {
            .direction = {i == 0 ? 1.f : 0.f, i == 0 ? 0.f : 1.f},
            .linear    = s->linear,
        };
        set_kernel(&data, sigma[i], radius[i]);

        const struct ngpu_block_field *fields = s->block_desc.fields;
        uint8_t *staging = s->staging[i];
        memset(staging, 0, s->block_size);
        ngpu_block_field_copy(&fields[0], staging + fields[0].offset, (const uint8_t *)data.direction);
        ngpu_block_field_copy(&fields[1], staging + fields[1].offset, (const uint8_t *)&data.linear);
        ngpu_block_field_copy(&fields[2], staging + fields[2].offset, (const uint8_t *)&data.nb_weights);
        ngpu_block_field_copy_count(&fields[3], staging + fields[3].offset, (const uint8_t *)data.weights, 0);
    }
    return 0;
}

/* Radius derived from a relative Gaussian weight of 1e-3, capped at the supported maximum */
int32_t ngli_gaussian_blur_get_radius(float sigma)
{
    const double radius = ceil((double)sigma * sqrt(-2.0 * log(1e-3)) - 1.0);
    return (int32_t)NGLI_CLAMP(radius, 0.0, (double)NGLI_GAUSSIAN_BLUR_MAX_RADIUS);
}

static int resize_tmp(struct gaussian_blur *s, uint32_t width, uint32_t height)
{
    if (s->tmp) {
        uint32_t current_width, current_height;
        ngli_rtt_get_dimensions(s->tmp, &current_width, &current_height);
        if (current_width == width && current_height == height)
            return 0;
    }

    struct rtt_ctx *tmp = ngli_rtt_create(s->ctx);
    if (!tmp)
        return NGL_ERROR_MEMORY;
    const struct ngpu_texture_params params = {
        .type       = NGPU_TEXTURE_TYPE_2D,
        .format     = s->tmp_format,
        .width      = width,
        .height     = height,
        .min_filter = NGPU_FILTER_LINEAR,
        .mag_filter = NGPU_FILTER_LINEAR,
        .wrap_s     = s->tmp_wrap,
        .wrap_t     = s->tmp_wrap,
        .usage      = NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT | NGPU_TEXTURE_USAGE_SAMPLED_BIT,
    };
    int ret = ngli_rtt_from_texture_params(tmp, &params);
    if (ret < 0) {
        ngli_rtt_freep(&tmp);
        return ret;
    }

    ngli_image_resource_set(s->tmp_image, NULL);
    ngli_rtt_freep(&s->tmp);
    s->tmp = tmp;
    ngli_image_resource_set(s->tmp_image, ngli_rtt_get_image(s->tmp, 0));
    return 0;
}

int ngli_gaussian_blur_draw(struct gaussian_blur *s, struct rtt_ctx *dst)
{
    struct ngl_ctx *ctx = s->ctx;

    /* Keep both kernels in source texels; resize only in the vertical pass. */
    const struct ngli_image *src = ngli_image_resource_get(s->src);
    const struct ngli_image_params *params = ngli_image_get_params(src);
    int ret = resize_tmp(s, params->width, params->height);
    if (ret < 0)
        return ret;

    const struct pipeline_execution execution = {.staging = ctx->current_staging_buffer};
    struct rtt_ctx *targets[] = {s->tmp, dst};
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(targets); i++) {
        const size_t offset = ngpu_staging_buffer_push(ctx->current_staging_buffer, s->staging[i], s->block_size);
        struct ngpu_buffer *buffer = ngpu_staging_buffer_get_buffer(ctx->current_staging_buffer);
        ngli_pipeline_update_buffer(s->pipelines[i], s->block_index, buffer, offset, s->block_size);

        ngli_rtt_begin(targets[i]);
        ngpu_ctx_begin_render_pass(ctx->gpu_ctx, ctx->current_rendertarget);
        ret = ngli_pipeline_draw(s->pipelines[i], &execution, 3, 1, 0);
        ngli_rtt_end(targets[i]);
        if (ret < 0)
            return ret;
    }
    return 0;
}

void ngli_gaussian_blur_release(struct gaussian_blur *s)
{
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->pipelines); i++)
        ngli_pipeline_discard_resources(s->pipelines[i]);
    ngli_image_resource_set(s->tmp_image, NULL);
    ngli_rtt_freep(&s->tmp);
}

void ngli_gaussian_blur_freep(struct gaussian_blur **sp)
{
    struct gaussian_blur *s = *sp;
    if (!s)
        return;
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->pipelines); i++)
        ngli_pipeline_freep(&s->pipelines[i]);
    ngpu_pgcraft_freep(&s->crafter);
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(s->staging); i++)
        ngli_freep(&s->staging[i]);
    ngpu_block_desc_reset(&s->block_desc);
    ngli_image_resource_set(s->tmp_image, NULL);
    ngli_rtt_freep(&s->tmp);
    ngli_image_resource_unrefp(&s->tmp_image);
    ngli_image_resource_unrefp(&s->src);
    ngli_freep(sp);
}
