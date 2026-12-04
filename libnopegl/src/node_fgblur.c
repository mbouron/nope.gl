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
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include <nopegpu/nopegpu.h>

#include "internal.h"
#include "libnopeutil/bits.h"
#include "libnopeutil/utils.h"
#include "log.h"
#include "node_texture.h"
#include "node_uniform.h"
#include "nopegl/nopegl.h"
#include "pipeline.h"
#include "rtt.h"

/* GLSL shaders */
#include "blur_common_vert.h"
#include "blur_downsample_frag.h"
#include "blur_upsample_frag.h"
#include "blur_interpolate_frag.h"

#define _CONSTANT_TO_STR(v) #v
#define CONSTANT_TO_STR(v) _CONSTANT_TO_STR(v)

#define MAX_MIP_LEVELS 16

#define DWS_NAME "nopegl/fast-gaussian-blur-dws"
#define UPS_NAME "nopegl/fast-gaussian-blur-ups"

struct down_up_data_block {
    float offset;
    float _pad[3];
};

struct interpolate_block {
    float lod;
    float _pad[3];
};

struct fgblur_opts {
    struct ngl_node *source;
    struct ngl_node *destination;
    struct ngl_node *blurriness_node;
    float blurriness;
};

struct fgblur_priv {
    struct image_resource *pass_input;
    struct image_resource *interpolate_inputs[2];
    float diagonal;
    uint32_t max_lod;
    float blurriness;

    /* Intermediates Mips used by the blur passses */
    struct ngpu_rendertarget_layout mip_layout;

    struct rtt_ctx *mip;
    struct rtt_ctx *mips[MAX_MIP_LEVELS];

    struct ngpu_block_desc down_up_block_desc;
    size_t down_up_block_size;
    int32_t down_up_block_index_dws;
    int32_t down_up_block_index_ups;

    /* Downsampling pass */
    struct {
        struct ngpu_pgcraft *crafter;
        struct ngli_pipeline *pl;
    } dws;

    /* Upsampling pass */
    struct {
        struct ngpu_pgcraft *crafter;
        struct ngli_pipeline *pl;
    } ups;

    /* Render target (destination) used by the interpolate pass */
    int dst_is_resizable;
    struct ngpu_rendertarget_layout dst_layout;
    struct rtt_ctx *dst_rtt_ctx;

    /* Interpolate pass */
    struct {
        struct ngpu_block_desc block_desc;
        size_t block_size;
        int32_t block_index;
        struct ngpu_pgcraft *crafter;
        struct ngli_pipeline *pl;
    } interpolate;
};

#define OFFSET(x) offsetof(struct fgblur_opts, x)
static const struct node_param fgblur_params[] = {
    {"source",            NGLI_PARAM_TYPE_NODE, OFFSET(source),
                          .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                          .flags=NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                          .desc=NGLI_DOCSTRING("source to use for the blur")},
    {"destination",       NGLI_PARAM_TYPE_NODE, OFFSET(destination),
                          .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                          .flags=NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                          .desc=NGLI_DOCSTRING("destination to use for the blur")},
    {"blurriness",        NGLI_PARAM_TYPE_F32, OFFSET(blurriness_node), {.f32=0.03f},
                          .flags=NGLI_PARAM_FLAG_ALLOW_NODE,
                          .desc=NGLI_DOCSTRING("amount of blurriness in the range [0,1]")},
    {NULL}
};

static int setup_down_up_pipeline(struct ngl_ctx *ctx,
                                  struct ngpu_pgcraft *crafter,
                                  const char *name,
                                  const char *frag_base,
                                  struct ngli_pipeline *pipeline,
                                  const struct ngpu_rendertarget_layout *layout,
                                  struct ngpu_block_desc *block_desc)
{
    const struct ngpu_pgcraft_iovar vert_out_vars[] = {
        {.name = "tex_coord", .type = NGPU_TYPE_VEC2},
    };

    const struct ngpu_pgcraft_texture textures[] = {
        {
            .name        = "tex",
            .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .precision   = NGPU_PRECISION_HIGH,
            .stage       = NGPU_PROGRAM_STAGE_FRAG,
        },
    };

    const struct ngpu_pgcraft_block blocks[] = {
        {
            .name          = "data",
            .instance_name = "",
            .type          = NGPU_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .stage         = NGPU_PROGRAM_STAGE_FRAG,
            .block         = block_desc,
        }
    };

    const struct ngpu_pgcraft_params crafter_params = {
        .program_label    = name,
        .vert_base        = blur_common_vert,
        .frag_base        = frag_base,
        .textures         = textures,
        .nb_textures      = NGLI_ARRAY_SIZE(textures),
        .blocks           = blocks,
        .nb_blocks        = NGLI_ARRAY_SIZE(blocks),
        .vert_out_vars    = vert_out_vars,
        .nb_vert_out_vars = NGLI_ARRAY_SIZE(vert_out_vars),
    };

    int ret = ngpu_pgcraft_craft(crafter, &crafter_params);
    if (ret < 0)
        return ret;

    const struct ngli_pipeline_params params = {
        .type         = NGPU_PIPELINE_TYPE_GRAPHICS,
        .graphics     = {
            .topology = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .state    = NGPU_GRAPHICS_STATE_DEFAULTS,
            .rt_layout    = *layout,
            .vertex_state = ngpu_pgcraft_get_vertex_state(crafter),
        },
        .program          = ngpu_pgcraft_get_program(crafter),
        .layout_desc      = ngpu_pgcraft_get_bindgroup_layout_desc(crafter),
        .texture_infos    = ngpu_pgcraft_get_texture_infos(crafter),
    };

    ret = ngli_pipeline_init(pipeline, &params);
    if (ret < 0)
        return ret;

    return 0;
}

static int setup_interpolate_pipeline(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct fgblur_priv *s = node->priv_data;

    const struct ngpu_pgcraft_iovar vert_out_vars[] = {
        {.name = "tex_coord", .type = NGPU_TYPE_VEC2},
    };

    struct ngpu_pgcraft_texture interpolate_textures[] = {
        {
            .name        = "tex0",
            .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .precision   = NGPU_PRECISION_HIGH,
            .stage       = NGPU_PROGRAM_STAGE_FRAG,
        }, {
            .name        = "tex1",
            .type        = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .precision   = NGPU_PRECISION_HIGH,
            .stage       = NGPU_PROGRAM_STAGE_FRAG,
        },
    };

    ngpu_block_desc_init(gpu_ctx, &s->interpolate.block_desc, NGPU_BLOCK_LAYOUT_STD140);
    ngpu_block_desc_add_field(&s->interpolate.block_desc, "lod", NGPU_TYPE_F32, 0);
    s->interpolate.block_size = ngpu_block_desc_get_size(&s->interpolate.block_desc, 0);
    ngli_assert(s->interpolate.block_size == sizeof(struct interpolate_block));

    const struct ngpu_pgcraft_block crafter_blocks[] = {
        {
            .name          = "interpolate",
            .type          = NGPU_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .stage         = NGPU_PROGRAM_STAGE_FRAG,
            .block         = &s->interpolate.block_desc,
        }
    };

    const struct ngpu_pgcraft_params crafter_params = {
        .program_label    = "nopegl/fast-gaussian-blur-interpolate",
        .vert_base        = blur_common_vert,
        .frag_base        = blur_interpolate_frag,
        .textures         = interpolate_textures,
        .nb_textures      = NGLI_ARRAY_SIZE(interpolate_textures),
        .blocks           = crafter_blocks,
        .nb_blocks        = NGLI_ARRAY_SIZE(crafter_blocks),
        .vert_out_vars    = vert_out_vars,
        .nb_vert_out_vars = NGLI_ARRAY_SIZE(vert_out_vars),
    };

    int ret = ngpu_pgcraft_craft(s->interpolate.crafter, &crafter_params);
    if (ret < 0)
        return ret;

    s->interpolate.block_index = ngpu_pgcraft_get_block_index(s->interpolate.crafter, "interpolate", NGPU_PROGRAM_STAGE_FRAG);

    const struct ngli_pipeline_params params = {
        .type         = NGPU_PIPELINE_TYPE_GRAPHICS,
        .graphics     = {
            .topology = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .state    = NGPU_GRAPHICS_STATE_DEFAULTS,
            .rt_layout    = s->dst_layout,
            .vertex_state = ngpu_pgcraft_get_vertex_state(s->interpolate.crafter),
        },
        .program          = ngpu_pgcraft_get_program(s->interpolate.crafter),
        .layout_desc      = ngpu_pgcraft_get_bindgroup_layout_desc(s->interpolate.crafter),
        .texture_infos    = ngpu_pgcraft_get_texture_infos(s->interpolate.crafter),
    };

    ret = ngli_pipeline_init(s->interpolate.pl, &params);
    if (ret < 0)
        return ret;

    return 0;
}

static int fgblur_init(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct fgblur_priv *s = node->priv_data;
    const struct fgblur_opts *o = node->opts;

    s->pass_input = ngli_image_resource_create();
    if (!s->pass_input)
        return NGL_ERROR_MEMORY;
    s->interpolate_inputs[0] = ngli_image_resource_create();
    if (!s->interpolate_inputs[0])
        return NGL_ERROR_MEMORY;
    s->interpolate_inputs[1] = ngli_image_resource_create();
    if (!s->interpolate_inputs[1])
        return NGL_ERROR_MEMORY;

    /* Disable direct rendering */
    struct texture_info *src_info = o->source->priv_data;
    src_info->supported_image_layouts = NGLI_IMAGE_LAYOUT_DEFAULT_BIT;

    /* Override texture params */
    src_info->params.min_filter = NGPU_FILTER_LINEAR;
    src_info->params.mag_filter = NGPU_FILTER_LINEAR;
    src_info->params.wrap_s     = NGPU_WRAP_MIRRORED_REPEAT,
    src_info->params.wrap_t     = NGPU_WRAP_MIRRORED_REPEAT,

    s->mip_layout.colors[s->mip_layout.nb_colors].format = src_info->params.format;
    s->mip_layout.nb_colors++;

    struct texture_info *dst_info = o->destination->priv_data;
    dst_info->params.usage |= NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;

    s->dst_is_resizable = (dst_info->params.width == 0 && dst_info->params.height == 0);

    int ret = ngli_rtt_check_dimensions(gpu_ctx, dst_info->params.width, dst_info->params.height);
    if (ret < 0)
        return ret;

    s->dst_layout.colors[0].format = dst_info->params.format;
    s->dst_layout.nb_colors = 1;

    ngpu_block_desc_init(gpu_ctx, &s->down_up_block_desc, NGPU_BLOCK_LAYOUT_STD140);
    ngpu_block_desc_add_field(&s->down_up_block_desc, "offset", NGPU_TYPE_F32, 0);
    s->down_up_block_size = ngpu_block_desc_get_size(&s->down_up_block_desc, 0);
    ngli_assert(s->down_up_block_size == sizeof(struct down_up_data_block));

    s->dws.crafter = ngpu_pgcraft_create(gpu_ctx);
    s->ups.crafter = ngpu_pgcraft_create(gpu_ctx);
    s->interpolate.crafter = ngpu_pgcraft_create(gpu_ctx);
    if (!s->dws.crafter || !s->ups.crafter || !s->interpolate.crafter)
        return NGL_ERROR_MEMORY;

    s->dws.pl = ngli_pipeline_create(gpu_ctx);
    s->ups.pl = ngli_pipeline_create(gpu_ctx);
    s->interpolate.pl = ngli_pipeline_create(gpu_ctx);
    if (!s->dws.pl || !s->ups.pl || !s->interpolate.pl)
        return NGL_ERROR_MEMORY;

    if ((ret = setup_down_up_pipeline(ctx, s->dws.crafter, DWS_NAME, blur_downsample_frag, s->dws.pl, &s->mip_layout, &s->down_up_block_desc)) < 0 ||
        (ret = setup_down_up_pipeline(ctx, s->ups.crafter, UPS_NAME, blur_upsample_frag, s->ups.pl, &s->mip_layout, &s->down_up_block_desc)) < 0)
        return ret;

    s->down_up_block_index_dws = ngpu_pgcraft_get_block_index(s->dws.crafter, "data", NGPU_PROGRAM_STAGE_FRAG);
    s->down_up_block_index_ups = ngpu_pgcraft_get_block_index(s->ups.crafter, "data", NGPU_PROGRAM_STAGE_FRAG);

    ret = setup_interpolate_pipeline(node);
    if (ret < 0)
        return ret;

    ret = ngli_pipeline_set_image_source(s->dws.pl, 0, s->pass_input);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    ret = ngli_pipeline_set_image_source(s->ups.pl, 0, s->pass_input);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    ret = ngli_pipeline_set_image_source(s->interpolate.pl, 0, s->interpolate_inputs[0]);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    ret = ngli_pipeline_set_image_source(s->interpolate.pl, 1, s->interpolate_inputs[1]);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    return 0;
}

static int resize(struct ngl_node *node)
{
    int ret = 0;
    struct ngl_ctx *ctx = node->ctx;
    struct fgblur_priv *s = node->priv_data;
    const struct fgblur_opts *o = node->opts;

    ngli_node_pre_draw(o->source);
    ngli_node_draw(o->source);

    struct texture_info *src_info = o->source->priv_data;
    const uint32_t width = ngli_image_get_params(src_info->image)->width;
    const uint32_t height = ngli_image_get_params(src_info->image)->height;
    if (s->mip) {
        uint32_t current_width, current_height;
        ngli_rtt_get_dimensions(s->mip, &current_width, &current_height);
        if (current_width == width && current_height == height)
            return 0;
    }

    /* Assert that the source texture format does not change */
    ngli_assert(src_info->params.format == s->mip_layout.colors[0].format);

    /* Assert that the destination texture format does not change */
    struct texture_info *dst_info = o->destination->priv_data;
    ngli_assert(dst_info->params.format == s->dst_layout.colors[0].format);

    struct ngpu_texture_params texture_params = (struct ngpu_texture_params) {
        .type          = NGPU_TEXTURE_TYPE_2D,
        .format        = src_info->params.format,
        .width         = width,
        .height        = height,
        .min_filter    = NGPU_FILTER_LINEAR,
        .mag_filter    = NGPU_FILTER_LINEAR,
        .wrap_s        = NGPU_WRAP_MIRRORED_REPEAT,
        .wrap_t        = NGPU_WRAP_MIRRORED_REPEAT,
        .usage         = NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT |
                         NGPU_TEXTURE_USAGE_SAMPLED_BIT,
    };

    struct rtt_ctx *mip = NULL;
    struct rtt_ctx *mips[MAX_MIP_LEVELS] = {0};

    struct ngpu_texture *dst = NULL;
    struct ngli_image *dst_image = NULL;
    struct rtt_ctx *dst_rtt_ctx = NULL;

    mip = ngli_rtt_create(ctx);
    if (!mip)
        return NGL_ERROR_MEMORY;

    ret = ngli_rtt_from_texture_params(mip, &texture_params);
    if (ret < 0)
        goto fail;

    uint32_t mip_width = width;
    uint32_t mip_height = height;
    for (size_t i = 0; i < MAX_MIP_LEVELS; i++) {
        mips[i] = ngli_rtt_create(ctx);
        if (!mips[i]) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }

        texture_params.width = mip_width;
        texture_params.height = mip_height;
        ret = ngli_rtt_from_texture_params(mips[i], &texture_params);
        if (ret < 0)
            goto fail;

        mip_width = NGLI_MAX(mip_width >> 1, 1);
        mip_height = NGLI_MAX(mip_height >> 1, 1);
    }

    dst = dst_info->texture;
    if (s->dst_is_resizable) {
        dst = ngpu_texture_create(ctx->gpu_ctx);
        if (!dst) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }

        struct ngpu_texture_params params = dst_info->params;
        params.width = width;
        params.height = height;
        ret = ngpu_texture_init(dst, &params);
        if (ret < 0)
            goto fail;
    }

    dst_rtt_ctx = ngli_rtt_create(ctx);
    if (!dst_rtt_ctx) {
        ret = NGL_ERROR_MEMORY;
        goto fail;
    }

    const struct rtt_params rtt_params = (struct rtt_params) {
        .width  = ngpu_texture_get_params(dst)->width,
        .height = ngpu_texture_get_params(dst)->height,
        .nb_colors = 1,
        .colors[0] = {
            .attachment = dst,
            .load_op = NGPU_LOAD_OP_CLEAR,
            .store_op = NGPU_STORE_OP_STORE,
        },
    };

    ret = ngli_rtt_init(dst_rtt_ctx, &rtt_params);
    if (ret < 0)
        goto fail;

    if (s->dst_is_resizable) {
        struct ngli_image_params image_params = *ngli_image_get_params(dst_info->image);
        image_params.width = ngpu_texture_get_params(dst)->width;
        image_params.height = ngpu_texture_get_params(dst)->height;
        image_params.planes[0] = dst;
        dst_image = ngli_image_create(&image_params);
        if (!dst_image) {
            ret = NGL_ERROR_MEMORY;
            goto fail;
        }
    }

    ngli_rtt_freep(&s->mip);
    s->mip = mip;

    for (size_t i = 0; i < MAX_MIP_LEVELS; i++) {
        ngli_rtt_freep(&s->mips[i]);
        s->mips[i] = mips[i];
    }

    if (s->dst_is_resizable) {
        struct ngpu_texture *old_texture = dst_info->texture;
        dst_info->texture = dst;
        ngli_image_unrefp(&dst_info->image);
        dst_info->image = dst_image;
        ngli_image_resource_set(dst_info->resource, dst_info->image);
        ngpu_texture_freep(&old_texture);
    }

    ngli_rtt_freep(&s->dst_rtt_ctx);
    s->dst_rtt_ctx = dst_rtt_ctx;

    s->diagonal = hypotf((float)width, (float)height);

    uint32_t nb_mips = ngli_log2(NGLI_MAX(width, height)) + 1;
    uint32_t max_lod = nb_mips - 1;

    /*
     * For a given lod, we need to generate mips[lod] and mips[lod+1], hence,
     * we need to make sure we do not exceed MAX_MIP_LEVELS - 2.
     */
    s->max_lod = NGLI_MIN(max_lod, MAX_MIP_LEVELS - 2);

    return 0;

fail:
    ngli_image_unrefp(&dst_image);
    ngli_rtt_freep(&mip);
    for (size_t i = 0; i < MAX_MIP_LEVELS; i++)
        ngli_rtt_freep(&mips[i]);

    ngli_rtt_freep(&dst_rtt_ctx);
    if (s->dst_is_resizable)
        ngpu_texture_freep(&dst);

    LOG(ERROR, "failed to resize blur: %ux%u", width, height);
    return ret;
}

static int execute_down_up_pass(struct ngl_ctx *ctx, struct fgblur_priv *s,
                                 struct rtt_ctx *rtt_ctx,
                                 struct ngli_pipeline *pipeline,
                                 const struct ngli_image *image)
{
    const struct pipeline_execution execution = {.staging = ctx->current_staging_buffer};

    ngli_rtt_begin(rtt_ctx);
    ngpu_ctx_begin_render_pass(ctx->gpu_ctx, ctx->current_rendertarget);
    ngli_image_resource_set(s->pass_input, image);
    int ret = ngli_pipeline_draw(pipeline, &execution, 3, 1, 0);
    ngli_image_resource_set(s->pass_input, NULL);
    ngli_rtt_end(rtt_ctx);
    return ret;
}

/*
 * Compute the lod level from the radius.
 *
 * The formula used below is the result of a logarithmic fit to a serie of
 * points (x, y) where x represents the blur radius and y the associated lod
 * level of each generated mip.
 *
 * To generate the serie of points, we measured for each lod level the blur
 * radius by comparing visually the corresponding mip and the output of a
 * gaussian blur performed by GIMP at different radii. For reference here are
 * the list of points:
 *   (4.45, 1), (12.92, 2), (22.97, 3), (50, 4), (100, 5)
 * which can be approximated by:
 *   1.34508f * logf(0.406057f * radius) for x > 5.17925
 *   radius / 5.17925 for x <= 5.17925
 *
 * While far from perfect, this approximation is considered good enough for now
 * as it provides close enough results to a regular gaussian blur.
 */
static float compute_lod(float radius)
{
    const float k = 5.17925f;
    if (radius <= k)
        return radius / k;
    return 1.34508f * logf(0.406057f * radius);
}

static void fgblur_pre_draw(struct ngl_node *node)
{
    const struct pipeline_execution execution = {.staging = node->ctx->current_staging_buffer};

    struct ngl_ctx *ctx = node->ctx;
    struct fgblur_priv *s = node->priv_data;
    const struct fgblur_opts *o = node->opts;

    int ret = resize(node);
    if (ret < 0)
        return;

    const float blurriness_raw = *(float *)ngli_node_get_data_ptr(o->blurriness_node, &o->blurriness);
    const float blurriness = NGLI_CLAMP(blurriness_raw, 0.f, 1.f);
    const float radius = blurriness * s->diagonal / 2.f;
    const float lod = NGLI_MIN(compute_lod(radius), (float)s->max_lod);
    const int32_t lod_i = (int32_t)lod;
    const float lod_f = lod - (float)lod_i;

    /* Push down/up data block to the staging buffer */
    const struct down_up_data_block down_up_data = {.offset = 1.f};
    const size_t down_up_offset = ngpu_staging_buffer_push(ctx->current_staging_buffer, &down_up_data, sizeof(down_up_data));
    struct ngpu_buffer *buffer = ngpu_staging_buffer_get_buffer(ctx->current_staging_buffer);
    ngli_pipeline_update_buffer(s->dws.pl, s->down_up_block_index_dws,
                                buffer, down_up_offset, sizeof(down_up_data));
    ngli_pipeline_update_buffer(s->ups.pl, s->down_up_block_index_ups,
                                buffer, down_up_offset, sizeof(down_up_data));

    /* Downsample source to mips[1] */
    struct texture_info *src_info = o->source->priv_data;
    const struct ngli_image *src_image = src_info->image;
    const struct ngli_image *mip = src_image;
    ret = execute_down_up_pass(ctx, s, s->mips[1], s->dws.pl, mip);
    if (ret < 0)
        return;

    /* Downsample successively until mips[lod_i+1] is generated */
    for (int32_t i = 2; i <= lod_i + 1; i++) {
        ret = execute_down_up_pass(ctx, s, s->mips[i], s->dws.pl, ngli_rtt_get_image(s->mips[i - 1], 0));
        if (ret < 0)
            return;
    }

    /*
     * Upsample successively from mips[lod_i] back to full resolution and store
     * the result in mip. If lod == 0, we simply use the source.
     */
    if (lod_i > 0) {
        for (int32_t i = lod_i - 1; i > 0; i--) {
            ret = execute_down_up_pass(ctx, s, s->mips[i], s->ups.pl, ngli_rtt_get_image(s->mips[i + 1], 0));
            if (ret < 0)
                return;
        }
        ret = execute_down_up_pass(ctx, s, s->mip, s->ups.pl, ngli_rtt_get_image(s->mips[1], 0));
        if (ret < 0)
            return;
        mip = ngli_rtt_get_image(s->mip, 0);
    }

    /*
     * Upsample successively from mips[lod_i+1] back to full resolution and
     * store the result in mips[0]
     */
    for (int32_t i = lod_i; i >= 0; i--) {
        ret = execute_down_up_pass(ctx, s, s->mips[i], s->ups.pl, ngli_rtt_get_image(s->mips[i + 1], 0));
        if (ret < 0)
            return;
    }

    const struct interpolate_block interp_data = {.lod = lod_f};
    const size_t interp_offset = ngpu_staging_buffer_push(ctx->current_staging_buffer, &interp_data, sizeof(interp_data));
    buffer = ngpu_staging_buffer_get_buffer(ctx->current_staging_buffer);
    ngli_pipeline_update_buffer(s->interpolate.pl, s->interpolate.block_index,
                                buffer, interp_offset, sizeof(interp_data));

    /*
     * Interpolate the two blurred layers, source and mips[0], which
     * corresponds respectively to lod_i and lod_i+1.
     */
    ngli_rtt_begin(s->dst_rtt_ctx);
    ngpu_ctx_begin_render_pass(ctx->gpu_ctx, ctx->current_rendertarget);
    ngli_image_resource_set(s->interpolate_inputs[0], mip);
    ngli_image_resource_set(s->interpolate_inputs[1], ngli_rtt_get_image(s->mips[0], 0));
    ngli_pipeline_draw(s->interpolate.pl, &execution, 3, 1, 0);
    ngli_image_resource_set(s->interpolate_inputs[0], NULL);
    ngli_image_resource_set(s->interpolate_inputs[1], NULL);
    ngli_rtt_end(s->dst_rtt_ctx);

    /*
     * The downsample, upscample and interpolate passes do not deal with the
     * texture coordinates at all, thus we need to forward the source
     * coordinates matrix to the destination.
     */
    struct texture_info *dst_info = o->destination->priv_data;
    const struct ngli_mat4 *coordinates = &ngli_image_get_params(src_image)->coordinates_matrix;
    ngli_image_set_coordinates_matrix(dst_info->image, coordinates);
}

static void fgblur_release(struct ngl_node *node)
{
    struct fgblur_priv *s = node->priv_data;
    ngli_pipeline_discard_resources(s->dws.pl);
    ngli_pipeline_discard_resources(s->ups.pl);
    ngli_pipeline_discard_resources(s->interpolate.pl);

    ngli_rtt_freep(&s->mip);
    for (size_t i = 0; i < MAX_MIP_LEVELS; i++)
        ngli_rtt_freep(&s->mips[i]);

    ngli_rtt_freep(&s->dst_rtt_ctx);
}

static void fgblur_uninit(struct ngl_node *node)
{
    struct fgblur_priv *s = node->priv_data;

    ngli_pipeline_freep(&s->dws.pl);
    ngpu_pgcraft_freep(&s->dws.crafter);

    ngli_pipeline_freep(&s->ups.pl);
    ngpu_pgcraft_freep(&s->ups.crafter);

    ngpu_block_desc_reset(&s->down_up_block_desc);

    ngli_pipeline_freep(&s->interpolate.pl);
    ngpu_pgcraft_freep(&s->interpolate.crafter);
    ngpu_block_desc_reset(&s->interpolate.block_desc);
    ngli_image_resource_unrefp(&s->pass_input);
    ngli_image_resource_unrefp(&s->interpolate_inputs[0]);
    ngli_image_resource_unrefp(&s->interpolate_inputs[1]);
}

const struct node_class ngli_fgblur_class = {
    .id        = NGL_NODE_FASTGAUSSIANBLUR,
    .name      = "FastGaussianBlur",
    .init      = fgblur_init,
    .update    = ngli_node_update_children,
    .pre_draw  = fgblur_pre_draw,
    .release   = fgblur_release,
    .uninit    = fgblur_uninit,
    .opts_size = sizeof(struct fgblur_opts),
    .priv_size = sizeof(struct fgblur_priv),
    .params    = fgblur_params,
    .file      = __FILE__,
};
