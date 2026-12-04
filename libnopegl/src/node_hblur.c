/*
 * Copyright 2023-2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2023-2024 Nope Forge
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
#include "libnopeutil/utils.h"
#include "log.h"
#include "node_texture.h"
#include "node_uniform.h"
#include "nopegl/nopegl.h"
#include "pipeline.h"
#include "rtt.h"

/* GLSL shaders */
#include "blur_hexagonal_vert.h"
#include "blur_hexagonal_pass1_frag.h"
#include "blur_hexagonal_pass2_frag.h"

struct blur_params_block {
    int32_t radius;
    int32_t nb_samples;
    int32_t _pad[2];
};

struct hblur_opts {
    struct ngl_node *source;
    struct ngl_node *destination;
    struct ngl_node *blurriness_node;
    float blurriness;
    struct ngl_node *map;
};

struct hblur_priv {
    float diagonal;

    struct image_resource *image;
    struct image_resource *pass1_images[2];

    struct ngpu_texture *dummy_map;
    struct ngli_image *dummy_map_image;

    struct image_resource *map_image;

    struct ngpu_block_desc blur_block_desc;
    size_t blur_block_size;

    enum ngpu_format preferred_format;
    struct ngpu_texture *tex0;
    struct ngpu_texture *tex1;

    struct {
        struct ngpu_rendertarget_layout layout;
        struct rtt_ctx *rtt_ctx;
        struct ngpu_pgcraft *crafter;
        struct ngli_pipeline *pl;
        int32_t blur_block_index;
    } pass1;

    int dst_is_resizable;

    struct {
        struct ngpu_rendertarget_layout layout;
        struct rtt_ctx *rtt_ctx;
        struct ngpu_pgcraft *crafter;
        struct ngli_pipeline *pl;
        int32_t blur_block_index;
    } pass2;
};

#define OFFSET(x) offsetof(struct hblur_opts, x)
static const struct node_param hblur_params[] = {
    {"source",      NGLI_PARAM_TYPE_NODE, OFFSET(source),
                    .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                    .flags=NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                    .desc=NGLI_DOCSTRING("source to use for the blur")},
    {"destination", NGLI_PARAM_TYPE_NODE, OFFSET(destination),
                    .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                    .flags=NGLI_PARAM_FLAG_NON_NULL | NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                    .desc=NGLI_DOCSTRING("destination to use for the blur")},
    {"blurriness",  NGLI_PARAM_TYPE_F32, OFFSET(blurriness_node),
                    .flags=NGLI_PARAM_FLAG_ALLOW_NODE,
                    .desc=NGLI_DOCSTRING("amount of blurriness in the range [0,1]")},
    {"map",         NGLI_PARAM_TYPE_NODE, OFFSET(map),
                    .node_types=(const uint32_t[]){NGL_NODE_TEXTURE2D, NGLI_NODE_NONE},
                    .flags=NGLI_PARAM_FLAG_DOT_DISPLAY_FIELDNAME,
                    .desc=NGLI_DOCSTRING("blur map providing the CoC (circle of confusion) for each pixels (only the red channel is used)")},
    {NULL}
};

#define RENDER_TEXTURE_FEATURES (NGPU_FORMAT_FEATURE_SAMPLED_IMAGE_BIT |               \
                                 NGPU_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT | \
                                 NGPU_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)

static enum ngpu_format get_preferred_format(struct ngpu_ctx *gpu_ctx)
{
    static const enum ngpu_format formats[] = {
        NGPU_FORMAT_R32G32B32A32_SFLOAT,
        NGPU_FORMAT_R16G16B16A16_SFLOAT,
        NGPU_FORMAT_R8G8B8A8_UNORM,
    };
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(formats); i++) {
        const uint32_t features = ngpu_ctx_get_format_features(gpu_ctx, formats[i]);
        if (NGLI_HAS_ALL_FLAGS(features, RENDER_TEXTURE_FEATURES))
            return formats[i];
    }
    ngli_assert(0);
}

#define DUMMY_MAP_SIZE 2

static int setup_dummy_map(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hblur_priv *s = node->priv_data;

    s->dummy_map = ngpu_texture_create(gpu_ctx);
    if (!s->dummy_map)
        return NGL_ERROR_MEMORY;

    const struct ngpu_texture_params params = {
        .type    = NGPU_TEXTURE_TYPE_2D,
        .format  = NGPU_FORMAT_R8_UNORM,
        .width   = DUMMY_MAP_SIZE,
        .height  = DUMMY_MAP_SIZE,
        .usage   = NGPU_TEXTURE_USAGE_SAMPLED_BIT |
                   NGPU_TEXTURE_USAGE_TRANSFER_DST_BIT,
    };

    int ret = ngpu_texture_init(s->dummy_map, &params);
    if (ret < 0)
        return ret;

    uint8_t buf[DUMMY_MAP_SIZE*DUMMY_MAP_SIZE];
    memset(buf, 255, sizeof(buf));
    ret = ngpu_texture_upload(s->dummy_map, buf, 0);
    if (ret < 0)
        return ret;

    const struct ngli_image_params image_params = {
        .width                = DUMMY_MAP_SIZE,
        .height               = DUMMY_MAP_SIZE,
        .layout               = NGLI_IMAGE_LAYOUT_DEFAULT,
        .planes               = {s->dummy_map},
        .color_scale          = 1.f,
        .color_info           = {
            .space     = NMD_COL_SPC_BT709,
            .range     = NMD_COL_RNG_UNSPECIFIED,
            .primaries = NMD_COL_PRI_BT709,
            .transfer  = NMD_COL_TRC_IEC61966_2_1, // sRGB
        },
        .color_matrix         = {.m = NGLI_MAT4_IDENTITY},
        .mapping_color_matrix = {.m = NGLI_MAT4_IDENTITY},
        .coordinates_matrix   = {.m = NGLI_MAT4_IDENTITY},
    };
    s->dummy_map_image = ngli_image_create(&image_params);
    if (!s->dummy_map_image)
        return NGL_ERROR_MEMORY;
    ngli_image_resource_set(s->map_image, s->dummy_map_image);

    return 0;
}

static int setup_pass1_pipeline(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hblur_priv *s = node->priv_data;

    static const struct ngpu_pgcraft_iovar vert_out_vars[] = {
        {.name = "tex_coord", .type = NGPU_TYPE_VEC2},
        {.name = "map_coord", .type = NGPU_TYPE_VEC2},
    };

    static const struct ngpu_pgcraft_texture textures[] = {
        {
            .name      = "tex",
            .type      = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .stage     = NGPU_PROGRAM_STAGE_FRAG,
        }, {
            .name      = "map",
            .type      = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .stage     = NGPU_PROGRAM_STAGE_FRAG,
        }
    };

    const struct ngpu_pgcraft_block blocks[] = {
        {
            .name          = "blur",
            .type          = NGPU_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .stage         = NGPU_PROGRAM_STAGE_FRAG,
            .block         = &s->blur_block_desc,
        }
    };

    s->pass1.crafter = ngpu_pgcraft_create(gpu_ctx);
    if (!s->pass1.crafter)
        return NGL_ERROR_MEMORY;

    const struct ngpu_pgcraft_params crafter_params = {
        .program_label    = "nopegl/hexagonal-blur-pass1",
        .vert_base        = blur_hexagonal_vert,
        .frag_base        = blur_hexagonal_pass1_frag,
        .textures         = textures,
        .nb_textures      = NGLI_ARRAY_SIZE(textures),
        .blocks           = blocks,
        .nb_blocks        = NGLI_ARRAY_SIZE(blocks),
        .vert_out_vars    = vert_out_vars,
        .nb_vert_out_vars = NGLI_ARRAY_SIZE(vert_out_vars),
        .nb_frag_output   = 2,
    };

    int ret = ngpu_pgcraft_craft(s->pass1.crafter, &crafter_params);
    if (ret < 0)
        return ret;

    s->pass1.blur_block_index = ngpu_pgcraft_get_block_index(s->pass1.crafter, "blur", NGPU_PROGRAM_STAGE_FRAG);

    s->pass1.layout = (struct ngpu_rendertarget_layout) {
        .nb_colors        = 2,
        .colors[0].format = s->preferred_format,
        .colors[1].format = s->preferred_format,
    };

    const struct ngli_pipeline_params params = {
        .type         = NGPU_PIPELINE_TYPE_GRAPHICS,
        .graphics     = {
            .topology = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .state    = NGPU_GRAPHICS_STATE_DEFAULTS,
            .rt_layout    = s->pass1.layout,
            .vertex_state = ngpu_pgcraft_get_vertex_state(s->pass1.crafter),
        },
        .program          = ngpu_pgcraft_get_program(s->pass1.crafter),
        .layout_desc      = ngpu_pgcraft_get_bindgroup_layout_desc(s->pass1.crafter),
        .texture_infos    = ngpu_pgcraft_get_texture_infos(s->pass1.crafter),
    };

    s->pass1.pl = ngli_pipeline_create(gpu_ctx);
    if (!s->pass1.pl)
        return NGL_ERROR_MEMORY;

    ret = ngli_pipeline_init(s->pass1.pl, &params);
    if (ret < 0)
        return ret;

    ret = ngli_pipeline_set_image_source(s->pass1.pl, 0, s->image);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    ret = ngli_pipeline_set_image_source(s->pass1.pl, 1, s->map_image);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;

    return 0;
}

static int setup_pass2_pipeline(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hblur_priv *s = node->priv_data;

    static const struct ngpu_pgcraft_iovar vert_out_vars[] = {
        {.name = "tex_coord", .type = NGPU_TYPE_VEC2},
        {.name = "map_coord", .type = NGPU_TYPE_VEC2},
    };

    static const struct ngpu_pgcraft_texture textures[] = {
        {
            .name      = "tex0",
            .type      = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .stage     = NGPU_PROGRAM_STAGE_FRAG,
        }, {
            .name      = "tex1",
            .type      = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .stage     = NGPU_PROGRAM_STAGE_FRAG,
        }, {
            .name      = "map",
            .type      = NGPU_PGCRAFT_TEXTURE_TYPE_2D,
            .stage     = NGPU_PROGRAM_STAGE_FRAG,
        }
    };

    const struct ngpu_pgcraft_block crafter_blocks[] = {
        {
            .name          = "blur",
            .type          = NGPU_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .stage         = NGPU_PROGRAM_STAGE_FRAG,
            .block         = &s->blur_block_desc,
        },
    };

    const struct ngpu_pgcraft_params crafter_params = {
        .program_label    = "nopegl/hexagonal-blur-pass2",
        .vert_base        = blur_hexagonal_vert,
        .frag_base        = blur_hexagonal_pass2_frag,
        .textures         = textures,
        .nb_textures      = NGLI_ARRAY_SIZE(textures),
        .blocks           = crafter_blocks,
        .nb_blocks        = NGLI_ARRAY_SIZE(crafter_blocks),
        .vert_out_vars    = vert_out_vars,
        .nb_vert_out_vars = NGLI_ARRAY_SIZE(vert_out_vars),
    };

    s->pass2.crafter = ngpu_pgcraft_create(gpu_ctx);
    if (!s->pass2.crafter)
        return NGL_ERROR_MEMORY;

    int ret = ngpu_pgcraft_craft(s->pass2.crafter, &crafter_params);
    if (ret < 0)
        return ret;

    s->pass2.blur_block_index = ngpu_pgcraft_get_block_index(s->pass2.crafter, "blur", NGPU_PROGRAM_STAGE_FRAG);

    s->pass2.pl = ngli_pipeline_create(gpu_ctx);
    if (!s->pass2.pl)
        return NGL_ERROR_MEMORY;

    const struct ngli_pipeline_params params = {
        .type         = NGPU_PIPELINE_TYPE_GRAPHICS,
        .graphics     = {
            .topology = NGPU_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
            .state    = NGPU_GRAPHICS_STATE_DEFAULTS,
            .rt_layout    = s->pass2.layout,
            .vertex_state = ngpu_pgcraft_get_vertex_state(s->pass2.crafter),
        },
        .program          = ngpu_pgcraft_get_program(s->pass2.crafter),
        .layout_desc      = ngpu_pgcraft_get_bindgroup_layout_desc(s->pass2.crafter),
        .texture_infos    = ngpu_pgcraft_get_texture_infos(s->pass2.crafter),
    };

    ret = ngli_pipeline_init(s->pass2.pl, &params);
    if (ret < 0)
        return ret;

    ret = ngli_pipeline_set_image_source(s->pass2.pl, 0, s->pass1_images[0]);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    ret = ngli_pipeline_set_image_source(s->pass2.pl, 1, s->pass1_images[1]);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;
    ret = ngli_pipeline_set_image_source(s->pass2.pl, 2, s->map_image);
    if (ret < 0 && ret != NGL_ERROR_NOT_FOUND)
        return ret;

    return 0;
}

static int hblur_init(struct ngl_node *node)
{
    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hblur_priv *s = node->priv_data;
    const struct hblur_opts *o = node->opts;

    struct texture_info *src_info = o->source->priv_data;
    s->image = ngli_image_resource_ref(src_info->resource);
    s->pass1_images[0] = ngli_image_resource_create();
    if (!s->pass1_images[0])
        return NGL_ERROR_MEMORY;
    s->pass1_images[1] = ngli_image_resource_create();
    if (!s->pass1_images[1])
        return NGL_ERROR_MEMORY;

    /* Disable direct rendering */
    src_info->supported_image_layouts = NGLI_IMAGE_LAYOUT_DEFAULT_BIT;

    /* Override texture params */
    src_info->params.min_filter = NGPU_FILTER_LINEAR;
    src_info->params.mag_filter = NGPU_FILTER_LINEAR;
    src_info->params.mipmap_filter = NGPU_MIPMAP_FILTER_LINEAR;

    if (o->map) {
        struct texture_info *map_info = o->map->priv_data;

        /* Disable direct rendering */
        map_info->supported_image_layouts = NGLI_IMAGE_LAYOUT_DEFAULT_BIT;

        /* Override ngpu_texture params */
        map_info->params.min_filter = NGPU_FILTER_LINEAR;
        map_info->params.mag_filter = NGPU_FILTER_LINEAR;
        s->map_image = ngli_image_resource_ref(map_info->resource);
    } else {
        s->map_image = ngli_image_resource_create();
        if (!s->map_image)
            return NGL_ERROR_MEMORY;
    }

    s->preferred_format = get_preferred_format(ctx->gpu_ctx);

    struct texture_info *dst_info = o->destination->priv_data;
    dst_info->params.usage |= NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT;

    s->dst_is_resizable = (dst_info->params.width == 0 && dst_info->params.height == 0);

    int ret = ngli_rtt_check_dimensions(gpu_ctx, dst_info->params.width, dst_info->params.height);
    if (ret < 0)
        return ret;

    s->pass2.layout.colors[0].format = dst_info->params.format;
    s->pass2.layout.nb_colors = 1;

    ngpu_block_desc_init(gpu_ctx, &s->blur_block_desc, NGPU_BLOCK_LAYOUT_STD140);
    ngpu_block_desc_add_field(&s->blur_block_desc, "radius", NGPU_TYPE_I32, 0);
    ngpu_block_desc_add_field(&s->blur_block_desc, "nb_samples", NGPU_TYPE_I32, 0);
    s->blur_block_size = ngpu_block_desc_get_size(&s->blur_block_desc, 0);
    ngli_assert(s->blur_block_size == sizeof(struct blur_params_block));

    /* The dummy map only stands in for an absent map node */
    if (!o->map && (ret = setup_dummy_map(node)) < 0)
        return ret;

    if ((ret = setup_pass1_pipeline(node)) < 0 ||
        (ret = setup_pass2_pipeline(node)) < 0)
        return ret;

    return 0;
}

static int resize(struct ngl_node *node)
{
    int ret = 0;
    struct ngl_ctx *ctx = node->ctx;
    struct hblur_priv *s = node->priv_data;
    const struct hblur_opts *o = node->opts;

    ngli_node_pre_draw(o->source);
    ngli_node_draw(o->source);
    if (o->map) {
        ngli_node_pre_draw(o->map);
        ngli_node_draw(o->map);
    }

    struct texture_info *src_info = o->source->priv_data;
    const uint32_t width = ngli_image_get_params(src_info->image)->width;
    const uint32_t height = ngli_image_get_params(src_info->image)->height;
    if (s->pass1.rtt_ctx) {
        uint32_t current_width, current_height;
        ngli_rtt_get_dimensions(s->pass1.rtt_ctx, &current_width, &current_height);
        if (current_width == width && current_height == height)
            return 0;
    }

    struct ngpu_texture *dst = NULL;
    struct ngli_image *dst_image = NULL;
    struct ngpu_texture *tex0 = ngpu_texture_create(ctx->gpu_ctx);
    struct ngpu_texture *tex1 = ngpu_texture_create(ctx->gpu_ctx);
    struct rtt_ctx *pass1_rtt_ctx = ngli_rtt_create(ctx);
    struct rtt_ctx *pass2_rtt_ctx = ngli_rtt_create(ctx);
    if (!tex0 || !tex1 || !pass1_rtt_ctx || !pass2_rtt_ctx) {
        ret = NGL_ERROR_MEMORY;
        goto fail;
    }

    struct ngpu_texture_params texture_params = {
        .type          = NGPU_TEXTURE_TYPE_2D,
        .format        = s->preferred_format,
        .width         = width,
        .height        = height,
        .min_filter    = NGPU_FILTER_LINEAR,
        .mag_filter    = NGPU_FILTER_LINEAR,
        .wrap_s        = NGPU_WRAP_CLAMP_TO_EDGE,
        .wrap_t        = NGPU_WRAP_CLAMP_TO_EDGE,
        .usage         = NGPU_TEXTURE_USAGE_COLOR_ATTACHMENT_BIT |
                         NGPU_TEXTURE_USAGE_SAMPLED_BIT,
    };

    ret = ngpu_texture_init(tex0, &texture_params);
    if (ret < 0)
        goto fail;

    ret = ngpu_texture_init(tex1, &texture_params);
    if (ret < 0)
        goto fail;

    struct rtt_params pass1_rtt_params = {
        .width = width,
        .height = height,
        .nb_colors = 2,
        .colors[0] = {
            .attachment = tex0,
            .store_op = NGPU_STORE_OP_STORE
        },
        .colors[1] = {
            .attachment = tex1,
            .store_op = NGPU_STORE_OP_STORE
        },
    };

    ret = ngli_rtt_init(pass1_rtt_ctx, &pass1_rtt_params);
    if (ret < 0)
        goto fail;

    /* Assert that the destination texture format does not change */
    struct texture_info *dst_info = o->destination->priv_data;
    ngli_assert(dst_info->params.format == s->pass2.layout.colors[0].format);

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

    const struct rtt_params pass2_rtt_params = {
        .width  = ngpu_texture_get_params(dst)->width,
        .height = ngpu_texture_get_params(dst)->height,
        .nb_colors = 1,
        .colors[0] = {
            .attachment = dst,
            .load_op = NGPU_LOAD_OP_CLEAR,
            .store_op = NGPU_STORE_OP_STORE,
        },
    };

    ret = ngli_rtt_init(pass2_rtt_ctx, &pass2_rtt_params);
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

    ngli_image_resource_set(s->pass1_images[0], NULL);
    ngli_image_resource_set(s->pass1_images[1], NULL);
    ngli_rtt_freep(&s->pass1.rtt_ctx);
    s->pass1.rtt_ctx = pass1_rtt_ctx;
    ngli_image_resource_set(s->pass1_images[0], ngli_rtt_get_image(s->pass1.rtt_ctx, 0));
    ngli_image_resource_set(s->pass1_images[1], ngli_rtt_get_image(s->pass1.rtt_ctx, 1));

    ngpu_texture_freep(&s->tex0);
    s->tex0 = tex0;

    ngpu_texture_freep(&s->tex1);
    s->tex1 = tex1;

    ngli_rtt_freep(&s->pass2.rtt_ctx);
    s->pass2.rtt_ctx = pass2_rtt_ctx;

    if (s->dst_is_resizable) {
        struct ngpu_texture *old_texture = dst_info->texture;
        dst_info->texture = dst;
        ngli_image_unrefp(&dst_info->image);
        dst_info->image = dst_image;
        ngli_image_resource_set(dst_info->resource, dst_info->image);
        ngpu_texture_freep(&old_texture);
    }

    s->diagonal = hypotf((float)width, (float)height);

    return 0;

fail:
    ngli_image_unrefp(&dst_image);
    ngpu_texture_freep(&tex0);
    ngpu_texture_freep(&tex1);
    ngli_rtt_freep(&pass1_rtt_ctx);

    ngli_rtt_freep(&pass2_rtt_ctx);
    if (s->dst_is_resizable)
        ngpu_texture_freep(&dst);

    LOG(ERROR, "failed to resize blur: %ux%u", width, height);
    return ret;
}

#define MAX_SAMPLES 32

static void hblur_pre_draw(struct ngl_node *node)
{
    const struct pipeline_execution execution = {.staging = node->ctx->current_staging_buffer};

    struct ngl_ctx *ctx = node->ctx;
    struct ngpu_ctx *gpu_ctx = ctx->gpu_ctx;
    struct hblur_priv *s = node->priv_data;
    const struct hblur_opts *o = node->opts;

    int ret = resize(node);
    if (ret < 0)
        return;

    const float blurriness_raw = *(float *)ngli_node_get_data_ptr(o->blurriness_node, &o->blurriness);
    float blurriness = NGLI_CLAMP(blurriness_raw, 0.f, 1.f);
    const int32_t radius = (int32_t)(blurriness * s->diagonal * 0.05f);
    const int32_t nb_samples = NGLI_MIN(radius, MAX_SAMPLES);

    const struct blur_params_block blur_data = {
        .radius = radius,
        .nb_samples = nb_samples,
    };
    const size_t blur_offset = ngpu_staging_buffer_push(ctx->current_staging_buffer, &blur_data, sizeof(blur_data));
    struct ngpu_buffer *buffer = ngpu_staging_buffer_get_buffer(ctx->current_staging_buffer);
    ngli_pipeline_update_buffer(s->pass1.pl, s->pass1.blur_block_index,
                                buffer, blur_offset, sizeof(blur_data));
    ngli_pipeline_update_buffer(s->pass2.pl, s->pass2.blur_block_index,
                                buffer, blur_offset, sizeof(blur_data));

    ngli_rtt_begin(s->pass1.rtt_ctx);
    ngpu_ctx_begin_render_pass(gpu_ctx, ctx->current_rendertarget);
    ret = ngli_pipeline_draw(s->pass1.pl, &execution, 3, 1, 0);
    ngli_rtt_end(s->pass1.rtt_ctx);
    if (ret < 0)
        return;

    ngli_rtt_begin(s->pass2.rtt_ctx);
    ngpu_ctx_begin_render_pass(gpu_ctx, ctx->current_rendertarget);
    ngli_pipeline_draw(s->pass2.pl, &execution, 3, 1, 0);
    ngli_rtt_end(s->pass2.rtt_ctx);

    /*
     * The blur render passes do not deal with the texture coordinates at all,
     * thus we need to forward the source coordinates matrix to the
     * destination.
     */
    struct texture_info *dst_info = o->destination->priv_data;
    const struct ngli_mat4 *coordinates = &ngli_image_get_params(ngli_image_resource_get(s->image))->coordinates_matrix;
    ngli_image_set_coordinates_matrix(dst_info->image, coordinates);
}

static void hblur_release(struct ngl_node *node)
{
    struct hblur_priv *s = node->priv_data;
    ngli_pipeline_discard_resources(s->pass1.pl);
    ngli_pipeline_discard_resources(s->pass2.pl);

    ngpu_texture_freep(&s->tex0);
    ngpu_texture_freep(&s->tex1);
    ngli_image_resource_set(s->pass1_images[0], NULL);
    ngli_image_resource_set(s->pass1_images[1], NULL);
    ngli_rtt_freep(&s->pass1.rtt_ctx);
    ngli_rtt_freep(&s->pass2.rtt_ctx);
}

static void hblur_uninit(struct ngl_node *node)
{
    struct hblur_priv *s = node->priv_data;

    ngpu_block_desc_reset(&s->blur_block_desc);
    ngli_image_unrefp(&s->dummy_map_image);
    ngpu_texture_freep(&s->dummy_map);
    ngli_pipeline_freep(&s->pass2.pl);
    ngli_pipeline_freep(&s->pass1.pl);
    ngpu_pgcraft_freep(&s->pass1.crafter);
    ngpu_pgcraft_freep(&s->pass2.crafter);
    ngli_image_resource_unrefp(&s->image);
    ngli_image_resource_unrefp(&s->map_image);
    ngli_image_resource_unrefp(&s->pass1_images[0]);
    ngli_image_resource_unrefp(&s->pass1_images[1]);
}

const struct node_class ngli_hblur_class = {
    .id        = NGL_NODE_HEXAGONALBLUR,
    .name      = "HexagonalBlur",
    .init      = hblur_init,
    .update    = ngli_node_update_children,
    .pre_draw  = hblur_pre_draw,
    .release   = hblur_release,
    .uninit    = hblur_uninit,
    .opts_size = sizeof(struct hblur_opts),
    .priv_size = sizeof(struct hblur_priv),
    .params    = hblur_params,
    .file      = __FILE__,
};
