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

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "colorconv.h"
#include "internal.h"
#include "log.h"
#include "node_paint.h"
#include "shader2d.h"
#include "node_texture.h"
#include "node_uniform.h"
#include "libnopeutil/memory.h"
#include "nopegl/nopegl.h"

#include <nopegpu/nopegpu.h>

const uint32_t ngli_paint_node_types[] = {
    NGL_NODE_COLORPAINT,
    NGL_NODE_TEXTUREPAINT,
    NGL_NODE_GRADIENTPAINT,
    NGL_NODE_GRADIENT4PAINT,
    NGL_NODE_LINEARGRADIENTPAINT,
    NGL_NODE_RADIALGRADIENTPAINT,
    NGL_NODE_SWEEPGRADIENTPAINT,
    NGL_NODE_NOISEPAINT,
    NGL_NODE_CUSTOMPAINT,
    NGLI_NODE_NONE,
};

static const char *const paint_resource_prefixes[PAINT_SHADER_ROLE_NB] = {
    [PAINT_SHADER_ROLE_FILL]   = "ngli_fill_",
    [PAINT_SHADER_ROLE_STROKE] = "ngli_stroke_",
};

void ngli_paint_get_builtin_resource_name(char *dst, size_t size,
                                          enum paint_shader_role role, const char *name)
{
    snprintf(dst, size, "%s%s", paint_resource_prefixes[role], name);
}

const struct ngl_node *ngli_paint_get_custom_resource(const struct paint_info *paint, const char *name)
{
    for (size_t i = 0; i < paint->custom_uniforms.count; i++) {
        const struct paint_custom_uniform_def *cu = &paint->custom_uniforms.data[i];
        if (!strcmp(cu->name, name))
            return cu->node;
    }
    for (size_t i = 0; i < paint->custom_textures.count; i++) {
        const struct paint_custom_texture_def *ct = &paint->custom_textures.data[i];
        if (!strcmp(ct->name, name))
            return ct->texture_node;
    }
    for (size_t i = 0; i < paint->custom_blocks.count; i++) {
        const struct paint_custom_block_def *cb = &paint->custom_blocks.data[i];
        if (!strcmp(cb->name, name))
            return cb->node;
    }
    return NULL;
}

static int check_resource(const struct paint_info *fill, const char *name,
                          const struct ngl_node *stroke_node)
{
    const struct ngl_node *fill_node = ngli_paint_get_custom_resource(fill, name);
    if (fill_node && fill_node != stroke_node) {
        LOG(ERROR, "the fill and stroke paints bind different nodes to the resource \"%s\"", name);
        return NGL_ERROR_INVALID_USAGE;
    }
    return 0;
}

int ngli_paint_check_compatible(const struct paint_info *fill, const struct paint_info *stroke)
{
    if (!stroke)
        return 0;
    for (size_t i = 0; i < stroke->custom_uniforms.count; i++) {
        const struct paint_custom_uniform_def *cu = &stroke->custom_uniforms.data[i];
        int ret = check_resource(fill, cu->name, cu->node);
        if (ret < 0)
            return ret;
    }
    for (size_t i = 0; i < stroke->custom_textures.count; i++) {
        const struct paint_custom_texture_def *ct = &stroke->custom_textures.data[i];
        int ret = check_resource(fill, ct->name, ct->texture_node);
        if (ret < 0)
            return ret;
    }
    for (size_t i = 0; i < stroke->custom_blocks.count; i++) {
        const struct paint_custom_block_def *cb = &stroke->custom_blocks.data[i];
        int ret = check_resource(fill, cb->name, cb->node);
        if (ret < 0)
            return ret;
    }
    return 0;
}

int ngli_paint_glsl_write(struct bstr *b, const struct paint_info *paint,
                           enum paint_shader_role role, const char *entrypoint)
{
    if (!paint->custom)
        return ngli_shader2d_write_builtin(b, paint->glsl, entrypoint, paint_resource_prefixes[role]);
    /* The paint texture is the role's built-in texture (see paint_info.texture) */
    char texture[32];
    snprintf(texture, sizeof(texture), "%stex", paint_resource_prefixes[role]);
    return ngli_shader2d_write_source(b, paint->glsl, entrypoint, paint->texture ? texture : NULL,
                                      paint->color_output_count != 0,
                                      (int)role + 1, role ? "CustomPaint stroke" : "CustomPaint fill");
}

void ngli_paint_info_reset(struct paint_info *info)
{
    ngli_darray_reset(&info->uniforms);
    ngli_darray_reset(&info->custom_uniforms);
    ngli_darray_reset(&info->custom_textures);
    ngli_darray_reset(&info->custom_blocks);
}

#define REGISTER_UNIFORM(info_, name_, type_, opts_struct_, field_) do {    \
    const struct paint_uniform_def _ud = {                                  \
        .type = (type_),                                                    \
        .data = (const uint8_t *)(info_)->opts + offsetof(opts_struct_, field_), \
    };                                                                      \
    if (ngli_darray_try_push(&(info_)->uniforms, _ud) < 0)                  \
        return NGL_ERROR_MEMORY;                                            \
    struct paint_uniform_def *_p = ngli_darray_tail(&(info_)->uniforms);    \
    snprintf(_p->name, sizeof(_p->name), "%s", (name_));                    \
} while (0)

struct colorpaint_priv {
    struct paint_info info;
};

struct colorpaint_opts {
    struct paint_base_opts base_opts;
    float color[4];
};

static const char colorpaint_glsl[] =
    "vec4 main(const ngl_FragmentInput frag) { return $color; }\n";

static int colorpaint_init(struct ngl_node *node)
{
    struct colorpaint_priv *s = node->priv_data;
    const struct colorpaint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    info->glsl = colorpaint_glsl;
    info->opts = o;
    REGISTER_UNIFORM(info, "color", NGPU_TYPE_VEC4, struct colorpaint_opts, color);
    return 0;
}

static void paint_uninit(struct ngl_node *node)
{
    struct paint_info *info = node->priv_data;
    ngli_paint_info_reset(info);
}

NGLI_STATIC_ASSERT(offsetof(struct colorpaint_priv, info) == 0,
                   "paint_info must be first in colorpaint_priv");

#define OFFSET(x) offsetof(struct colorpaint_opts, x)
static const struct node_param colorpaint_params[] = {
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(base_opts.opacity),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),
    },
    {
        .key       = "premult",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(base_opts.premult),
        .def_value = {.i32 = 1},
        .desc      = NGLI_DOCSTRING("premultiply paint color by its alpha"),
    },
    {
        .key       = "color",
        .type      = NGLI_PARAM_TYPE_VEC4,
        .offset    = OFFSET(color),
        .def_value = {.vec={1.f, 1.f, 1.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("paint color (RGBA)"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_colorpaint_class = {
    .id        = NGL_NODE_COLORPAINT,
    .name      = "ColorPaint",
    .init      = colorpaint_init,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct colorpaint_opts),
    .priv_size = sizeof(struct colorpaint_priv),
    .params    = colorpaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

struct texturepaint_priv {
    struct paint_info info;
};

struct texturepaint_opts {
    struct paint_base_opts base_opts;
    struct ngl_node *texture;
};

static const struct param_choices texturepaint_wrap_choices = {
    .name = "paint_wrap",
    .consts = {
        {
            .key   = "default",
            .value = PAINT_WRAP_DEFAULT,
            .desc  = NGLI_DOCSTRING("use texture wrap parameters"),
        },
        {
            .key   = "discard",
            .value = PAINT_WRAP_DISCARD,
            .desc  = NGLI_DOCSTRING("discard fragment if coordinates are outside texture boundaries"),
        },
        {NULL}
    }
};

static const struct param_choices texturepaint_scaling_choices = {
    .name = "paint_scaling",
    .consts = {
        {
            .key   = "none",
            .value = PAINT_SCALING_NONE,
            .desc  = NGLI_DOCSTRING("no scaling, texture is stretched to the target shape bounds"),
        },
        {
            .key   = "fit",
            .value = PAINT_SCALING_FIT,
            .desc  = NGLI_DOCSTRING("scale to fit within the target shape bounds preserving aspect ratio (may leave empty areas)"),
        },
        {
            .key   = "fill",
            .value = PAINT_SCALING_FILL,
            .desc  = NGLI_DOCSTRING("scale to fill the target shape bounds preserving aspect ratio (may crop)"),
        },
        {NULL}
    }
};

static const char texturepaint_glsl[] =
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    if ($content_wrap == 1 && (any(lessThan(frag._uv, vec2(0.0))) || any(greaterThan(frag._uv, vec2(1.0)))))\n"
    "        return vec4(0.0);\n"
    "    return ngl_texvideo($tex, frag._coord);\n"
    "}\n";

static int texturepaint_init(struct ngl_node *node)
{
    struct texturepaint_priv *s = node->priv_data;
    const struct texturepaint_opts *o = node->opts;

    if (!o->texture) {
        LOG(ERROR, "TexturePaint: texture param is required");
        return NGL_ERROR_INVALID_USAGE;
    }

    struct paint_info *info = &s->info;
    info->glsl = texturepaint_glsl;
    info->texture = o->texture;
    info->opts = o;
    return 0;
}

NGLI_STATIC_ASSERT(offsetof(struct texturepaint_priv, info) == 0,
                   "paint_info must be first in texturepaint_priv");

#define OFFSET(x) offsetof(struct texturepaint_opts, x)
static const struct node_param texturepaint_params[] = {
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(base_opts.opacity),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),
    },
    {
        .key     = "scaling",
        .type    = NGLI_PARAM_TYPE_SELECT,
        .offset  = OFFSET(base_opts.scaling),
        .choices = &texturepaint_scaling_choices,
        .flags   = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc    = NGLI_DOCSTRING("texture scaling mode relative to the target shape bounds"),
    },
    {
        .key       = "wrap",
        .type      = NGLI_PARAM_TYPE_SELECT,
        .offset    = OFFSET(base_opts.wrap),
        .def_value = {.i32 = PAINT_WRAP_DISCARD},
        .choices   = &texturepaint_wrap_choices,
        .desc      = NGLI_DOCSTRING("texture wrap behaviour"),
    },
    {
        .key       = "premult",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(base_opts.premult),
        .def_value = {.i32 = 1},
        .desc      = NGLI_DOCSTRING("premultiply texture color by its alpha"),
    },
    {
        .key        = "texture",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(texture),
        .node_types = (const uint32_t[]){
            NGL_NODE_TEXTURE2D,
            NGL_NODE_CUSTOMTEXTURE,
            NGLI_NODE_NONE,
        },
        .flags = NGLI_PARAM_FLAG_NON_NULL,
        .desc  = NGLI_DOCSTRING("texture to draw"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_texturepaint_class = {
    .id        = NGL_NODE_TEXTUREPAINT,
    .name      = "TexturePaint",
    .init      = texturepaint_init,
    .uninit    = paint_uninit,
    .update    = ngli_node_update_children,
    .pre_draw  = ngli_node_pre_draw_children,
    .draw      = ngli_node_draw_children,
    .opts_size = sizeof(struct texturepaint_opts),
    .priv_size = sizeof(struct texturepaint_priv),
    .params    = texturepaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

struct gradientpaint_priv {
    struct paint_info info;
};

struct gradientpaint_opts {
    struct paint_base_opts base_opts;
    float color0[3];
    float color1[3];
    float opacity0;
    float opacity1;
    float pos0[2];
    float pos1[2];
    float radius[2];
    int gradient_mode;
    int gradient_linear;
};

static const struct param_choices gradientpaint_mode_choices = {
    .name = "paint_gradient_mode",
    .consts = {
        {
            .key   = "ramp",
            .value = 0,
            .desc  = NGLI_DOCSTRING("straight line gradient"),
        },
        {
            .key   = "radial",
            .value = 1,
            .desc  = NGLI_DOCSTRING("radial gradient between the two points"),
        },
        {
            .key   = "ellipse",
            .value = 2,
            .desc  = NGLI_DOCSTRING("elliptic gradient from the first point to the ellipse of radius around it"),
        },
        {NULL}
    }
};

static const char gradientpaint_glsl[] =
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    vec2 uv = frag.content_uv;\n"
    "    vec3 c0 = $color0 * $opacity0;\n"
    "    vec3 c1 = $color1 * $opacity1;\n"
    "    float aspect = frag.rect_size.x / frag.rect_size.y;\n"
    "    float t = 0.0;\n"
    "    if ($gradient_mode == 0) {\n"
    "        vec2 pa = uv - $pos0, ba = $pos1 - $pos0;\n"
    "        pa.x *= aspect; ba.x *= aspect;\n"
    "        t = dot(pa, ba) / dot(ba, ba);\n"
    "    } else if ($gradient_mode == 1) {\n"
    "        vec2 pa = uv - $pos0, pb = uv - $pos1;\n"
    "        pa.x *= aspect; pb.x *= aspect;\n"
    "        float lpa = length(pa);\n"
    "        t = lpa / (lpa + length(pb));\n"
    "    } else {\n"
    "        t = min(length((uv - $pos0) / $radius), 1.0);\n"
    "    }\n"
    "    float a = mix($opacity0, $opacity1, t);\n"
    "    if ($gradient_linear != 0) return vec4(ngli_srgbmix(c0, c1, t), a);\n"
    "    return vec4(mix(c0, c1, t), a);\n"
    "}\n";

static int gradientpaint_init(struct ngl_node *node)
{
    struct gradientpaint_priv *s = node->priv_data;
    const struct gradientpaint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    info->helper_flags = PAINT_HELPER_SRGB;
    info->glsl = gradientpaint_glsl;
    info->opts = o;
    REGISTER_UNIFORM(info, "color0",          NGPU_TYPE_VEC3, struct gradientpaint_opts, color0);
    REGISTER_UNIFORM(info, "color1",          NGPU_TYPE_VEC3, struct gradientpaint_opts, color1);
    REGISTER_UNIFORM(info, "opacity0",        NGPU_TYPE_F32,  struct gradientpaint_opts, opacity0);
    REGISTER_UNIFORM(info, "opacity1",        NGPU_TYPE_F32,  struct gradientpaint_opts, opacity1);
    REGISTER_UNIFORM(info, "pos0",            NGPU_TYPE_VEC2, struct gradientpaint_opts, pos0);
    REGISTER_UNIFORM(info, "pos1",            NGPU_TYPE_VEC2, struct gradientpaint_opts, pos1);
    REGISTER_UNIFORM(info, "radius",          NGPU_TYPE_VEC2, struct gradientpaint_opts, radius);
    REGISTER_UNIFORM(info, "gradient_mode",   NGPU_TYPE_I32,  struct gradientpaint_opts, gradient_mode);
    REGISTER_UNIFORM(info, "gradient_linear", NGPU_TYPE_I32,  struct gradientpaint_opts, gradient_linear);
    return 0;
}

NGLI_STATIC_ASSERT(offsetof(struct gradientpaint_priv, info) == 0,
                   "paint_info must be first in gradientpaint_priv");

#define OFFSET(x) offsetof(struct gradientpaint_opts, x)
static const struct node_param gradientpaint_params[] = {
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(base_opts.opacity),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),
    },
    {
        .key       = "premult",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(base_opts.premult),
        .def_value = {.i32 = 1},
        .desc      = NGLI_DOCSTRING("premultiply gradient color by its alpha"),
    },
    {
        .key       = "color0",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color0),
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("first gradient color (linear RGB)"),
    },
    {
        .key       = "color1",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color1),
        .def_value = {.vec={1.f, 1.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("second gradient color (linear RGB)"),
    },
    {
        .key       = "opacity0",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity0),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the first gradient color"),
    },
    {
        .key       = "opacity1",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity1),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the second gradient color"),
    },
    {
        .key       = "pos0",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(pos0),
        .def_value = {.vec={0.f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("first gradient point (UV space)"),
    },
    {
        .key       = "pos1",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(pos1),
        .def_value = {.vec={1.f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("second gradient point (UV space)"),
    },
    {
        .key       = "radius",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(radius),
        .def_value = {.vec={0.5f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("radii of the ellipse mode along each axis (UV space)"),
    },
    {
        .key     = "mode",
        .type    = NGLI_PARAM_TYPE_SELECT,
        .offset  = OFFSET(gradient_mode),
        .choices = &gradientpaint_mode_choices,
        .desc    = NGLI_DOCSTRING("gradient interpolation mode"),
    },
    {
        .key       = "linear",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(gradient_linear),
        .def_value = {.i32=1},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("interpolate colors in linear light"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_gradientpaint_class = {
    .id        = NGL_NODE_GRADIENTPAINT,
    .name      = "GradientPaint",
    .init      = gradientpaint_init,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct gradientpaint_opts),
    .priv_size = sizeof(struct gradientpaint_priv),
    .params    = gradientpaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * ColorStop: a color of the gradient paints at a position
 */

struct colorstop_opts {
    struct ngl_node *position_node;
    float position;
    struct ngl_node *color_node;
    float color[3];
    struct ngl_node *opacity_node;
    float opacity;
};

#define OFFSET(x) offsetof(struct colorstop_opts, x)
static const struct node_param colorstop_params[] = {
    {
        .key    = "position",
        .type   = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(position_node),
        .flags  = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc   = NGLI_DOCSTRING("position along the gradient within [0, 1], clamped between the positions of the "
                                 "stops before it and 1"),
    },
    {
        .key       = "color",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color_node),
        .def_value = {.vec={1.f, 1.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("color"),
    },
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity_node),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE | NGLI_PARAM_FLAG_ALLOW_NODE,
        .desc      = NGLI_DOCSTRING("opacity"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_colorstop_class = {
    .id        = NGL_NODE_COLORSTOP,
    .name      = "ColorStop",
    .update    = ngli_node_update_children,
    .opts_size = sizeof(struct colorstop_opts),
    .params    = colorstop_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * Linear, radial and sweep gradient paints: color stops interpolated in
 * premultiplied form, in sRGB or in linear light, along a parameter t that
 * each paint computes, mapped to [0, 1] by the spread mode.
 */

#define GRADIENT_MAX_STOPS 16

static const uint32_t colorstop_node_types[] = {
    NGL_NODE_COLORSTOP,
    NGLI_NODE_NONE,
};

static const struct param_choices gradient_spread_choices = {
    .name = "paint_gradient_spread",
    .consts = {
        {"pad",     0, .desc = NGLI_DOCSTRING("the end colors extend past the ends")},
        {"repeat",  1, .desc = NGLI_DOCSTRING("the gradient repeats")},
        {"reflect", 2, .desc = NGLI_DOCSTRING("the gradient repeats, every other time reversed")},
        {NULL}
    }
};

/* Common to the gradient paints: first in their opts */
struct gradient_opts {
    struct paint_base_opts base_opts;
    struct ngli_node_darray stops;
    int32_t spread;
    int32_t linear;
};

/* The stops as of the last update, for the shader */
struct gradient_stops {
    int32_t count;
    float positions[GRADIENT_MAX_STOPS];
    float colors[GRADIENT_MAX_STOPS][4]; /* premultiplied, in the interpolation space */
};

#define GRADIENT_PARAMS(opts_struct)                                                                             \
    {                                                                                                            \
        .key       = "opacity",                                                                                  \
        .type      = NGLI_PARAM_TYPE_F32,                                                                        \
        .offset    = offsetof(opts_struct, gradient.base_opts.opacity),                                          \
        .def_value = {.f32=1.f},                                                                                 \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                          \
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),                                             \
    },                                                                                                           \
    {                                                                                                            \
        .key       = "premult",                                                                                  \
        .type      = NGLI_PARAM_TYPE_BOOL,                                                                       \
        .offset    = offsetof(opts_struct, gradient.base_opts.premult),                                          \
        .def_value = {.i32 = 1},                                                                                 \
        .desc      = NGLI_DOCSTRING("premultiply the gradient color by its alpha"),                              \
    },                                                                                                           \
    {                                                                                                            \
        .key        = "stops",                                                                                   \
        .type       = NGLI_PARAM_TYPE_NODELIST,                                                                  \
        .offset     = offsetof(opts_struct, gradient.stops),                                                     \
        .node_types = colorstop_node_types,                                                                      \
        .flags      = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                         \
        .desc       = NGLI_DOCSTRING("color stops, at most 16, in increasing position; no stop paints nothing"), \
    },                                                                                                           \
    {                                                                                                            \
        .key       = "spread",                                                                                   \
        .type      = NGLI_PARAM_TYPE_SELECT,                                                                     \
        .offset    = offsetof(opts_struct, gradient.spread),                                                     \
        .choices   = &gradient_spread_choices,                                                                   \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                          \
        .desc      = NGLI_DOCSTRING("how the gradient extends past its ends"),                                   \
    },                                                                                                           \
    {                                                                                                            \
        .key       = "linear",                                                                                   \
        .type      = NGLI_PARAM_TYPE_BOOL,                                                                       \
        .offset    = offsetof(opts_struct, gradient.linear),                                                     \
        .def_value = {.i32=1},                                                                                   \
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,                                                          \
        .desc      = NGLI_DOCSTRING("interpolate the colors in linear light, else in sRGB"),                     \
    }

/* The color of the stops at t, a straight color in the encoding of the paints */
#define GRADIENT_GLSL                                                                       \
    "vec4 $gradient_color(float t) {\n"                                                     \
    "    int n = $stop_count;\n"                                                            \
    "    if (n == 0) return vec4(0.0);\n"                                                   \
    "    if ($spread == 1) t = fract(t);\n"                                                 \
    "    else if ($spread == 2) t = 1.0 - abs(mod(t, 2.0) - 1.0);\n"                        \
    "    else t = clamp(t, 0.0, 1.0);\n"                                                    \
    "    int i = 0;\n"                                                                      \
    "    while (i < n - 1 && t > $stop_positions[i]) i++;\n"                                \
    "    vec4 c;\n"                                                                         \
    "    if (i == 0 || t > $stop_positions[i]) {\n"                                         \
    "        c = $stop_colors[i];\n"                                                        \
    "    } else {\n"                                                                        \
    "        float p0 = $stop_positions[i - 1], p1 = $stop_positions[i];\n"                 \
    "        c = mix($stop_colors[i - 1], $stop_colors[i], p1 > p0 ? (t - p0) / (p1 - p0) : 1.0);\n" \
    "    }\n"                                                                               \
    "    vec3 rgb = c.a > 0.0 ? c.rgb / c.a : vec3(0.0);\n"                                 \
    "    return vec4($gradient_linear != 0 ? ngli_linear2srgb(rgb) : rgb, c.a);\n"          \
    "}\n"

#define REGISTER_ARRAY_UNIFORM(info_, name_, type_, count_, data_) do {     \
    const struct paint_uniform_def _ud = {                                  \
        .type  = (type_),                                                   \
        .count = (count_),                                                  \
        .data  = (const uint8_t *)(data_),                                  \
    };                                                                      \
    if (ngli_darray_try_push(&(info_)->uniforms, _ud) < 0)                  \
        return NGL_ERROR_MEMORY;                                            \
    struct paint_uniform_def *_p = ngli_darray_tail(&(info_)->uniforms);    \
    snprintf(_p->name, sizeof(_p->name), "%s", (name_));                    \
} while (0)

static int gradient_init(struct ngl_node *node, struct paint_info *info, struct gradient_stops *stops,
                         const struct gradient_opts *o)
{
    if (o->stops.count > GRADIENT_MAX_STOPS) {
        LOG(ERROR, "%s has %zu stops, more than %d", node->label, o->stops.count, GRADIENT_MAX_STOPS);
        return NGL_ERROR_LIMIT_EXCEEDED;
    }
    info->helper_flags = PAINT_HELPER_SRGB;
    info->opts = o;
    REGISTER_ARRAY_UNIFORM(info, "stop_count", NGPU_TYPE_I32, 0, &stops->count);
    REGISTER_ARRAY_UNIFORM(info, "stop_positions", NGPU_TYPE_F32, GRADIENT_MAX_STOPS, stops->positions);
    REGISTER_ARRAY_UNIFORM(info, "stop_colors", NGPU_TYPE_VEC4, GRADIENT_MAX_STOPS, stops->colors);
    REGISTER_ARRAY_UNIFORM(info, "spread", NGPU_TYPE_I32, 0, &o->spread);
    REGISTER_ARRAY_UNIFORM(info, "gradient_linear", NGPU_TYPE_I32, 0, &o->linear);
    return 0;
}

/* Gather the stops, their positions clamped between the previous ones and 1 */
static int gradient_update(struct ngl_node *node, double t, struct gradient_stops *stops, const struct gradient_opts *o)
{
    int ret = ngli_node_update_children(node, t);
    if (ret < 0)
        return ret;
    if (o->stops.count > GRADIENT_MAX_STOPS) {
        LOG(ERROR, "%s has %zu stops, more than %d", node->label, o->stops.count, GRADIENT_MAX_STOPS);
        return NGL_ERROR_LIMIT_EXCEEDED;
    }
    float previous = 0.f;
    for (size_t i = 0; i < o->stops.count; i++) {
        const struct colorstop_opts *stop = o->stops.data[i]->opts;
        const float position = *(const float *)ngli_node_get_data_ptr(stop->position_node, &stop->position);
        const float *color = ngli_node_get_data_ptr(stop->color_node, stop->color);
        const float opacity = *(const float *)ngli_node_get_data_ptr(stop->opacity_node, &stop->opacity);
        previous = NGLI_CLAMP(position, previous, 1.f);
        stops->positions[i] = previous;
        float *dst = stops->colors[i];
        if (o->linear)
            ngli_colorconv_srgb2linear(dst, color);
        else
            memcpy(dst, color, 3 * sizeof(float));
        const float alpha = NGLI_CLAMP(opacity, 0.f, 1.f);
        dst[0] *= alpha;
        dst[1] *= alpha;
        dst[2] *= alpha;
        dst[3] = alpha;
    }
    stops->count = (int32_t)o->stops.count;
    return 0;
}

/*
 * LinearGradientPaint: from a start point to an end point
 */

struct lineargradientpaint_opts {
    struct gradient_opts gradient;
    float start[2];
    float end[2];
};

struct lineargradientpaint_priv {
    struct paint_info info;
    struct gradient_stops stops;
};

static const char lineargradientpaint_glsl[] =
    GRADIENT_GLSL
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    float aspect = frag.rect_size.x / frag.rect_size.y;\n"
    "    vec2 pa = frag.content_uv - $start, ba = $end - $start;\n"
    "    pa.x *= aspect; ba.x *= aspect;\n"
    "    float l2 = dot(ba, ba);\n"
    "    return $gradient_color(l2 > 0.0 ? dot(pa, ba) / l2 : 0.0);\n"
    "}\n";

static int lineargradientpaint_init(struct ngl_node *node)
{
    struct lineargradientpaint_priv *s = node->priv_data;
    const struct lineargradientpaint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    int ret = gradient_init(node, info, &s->stops, &o->gradient);
    if (ret < 0)
        return ret;
    info->glsl = lineargradientpaint_glsl;
    REGISTER_UNIFORM(info, "start", NGPU_TYPE_VEC2, struct lineargradientpaint_opts, start);
    REGISTER_UNIFORM(info, "end",   NGPU_TYPE_VEC2, struct lineargradientpaint_opts, end);
    return 0;
}

static int lineargradientpaint_update(struct ngl_node *node, double t)
{
    struct lineargradientpaint_priv *s = node->priv_data;
    const struct lineargradientpaint_opts *o = node->opts;
    return gradient_update(node, t, &s->stops, &o->gradient);
}

NGLI_STATIC_ASSERT(offsetof(struct lineargradientpaint_priv, info) == 0,
                   "paint_info must be first in lineargradientpaint_priv");

#define OFFSET(x) offsetof(struct lineargradientpaint_opts, x)
static const struct node_param lineargradientpaint_params[] = {
    GRADIENT_PARAMS(struct lineargradientpaint_opts),
    {
        .key       = "start",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(start),
        .def_value = {.vec={0.f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("point of the position 0 (UV space)"),
    },
    {
        .key       = "end",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(end),
        .def_value = {.vec={1.f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("point of the position 1 (UV space); the gradient is constant along the "
                                    "perpendiculars of the line between both points, on screen"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_lineargradientpaint_class = {
    .id        = NGL_NODE_LINEARGRADIENTPAINT,
    .name      = "LinearGradientPaint",
    .init      = lineargradientpaint_init,
    .update    = lineargradientpaint_update,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct lineargradientpaint_opts),
    .priv_size = sizeof(struct lineargradientpaint_priv),
    .params    = lineargradientpaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * RadialGradientPaint: from a center to the ellipse of radii around it
 */

struct radialgradientpaint_opts {
    struct gradient_opts gradient;
    float center[2];
    float radius[2];
};

struct radialgradientpaint_priv {
    struct paint_info info;
    struct gradient_stops stops;
};

static const char radialgradientpaint_glsl[] =
    GRADIENT_GLSL
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    vec2 r = max($radius, vec2(1e-20));\n"
    "    return $gradient_color(length((frag.content_uv - $center) / r));\n"
    "}\n";

static int radialgradientpaint_init(struct ngl_node *node)
{
    struct radialgradientpaint_priv *s = node->priv_data;
    const struct radialgradientpaint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    int ret = gradient_init(node, info, &s->stops, &o->gradient);
    if (ret < 0)
        return ret;
    info->glsl = radialgradientpaint_glsl;
    REGISTER_UNIFORM(info, "center", NGPU_TYPE_VEC2, struct radialgradientpaint_opts, center);
    REGISTER_UNIFORM(info, "radius", NGPU_TYPE_VEC2, struct radialgradientpaint_opts, radius);
    return 0;
}

static int radialgradientpaint_update(struct ngl_node *node, double t)
{
    struct radialgradientpaint_priv *s = node->priv_data;
    const struct radialgradientpaint_opts *o = node->opts;
    return gradient_update(node, t, &s->stops, &o->gradient);
}

NGLI_STATIC_ASSERT(offsetof(struct radialgradientpaint_priv, info) == 0,
                   "paint_info must be first in radialgradientpaint_priv");

#define OFFSET(x) offsetof(struct radialgradientpaint_opts, x)
static const struct node_param radialgradientpaint_params[] = {
    GRADIENT_PARAMS(struct radialgradientpaint_opts),
    {
        .key       = "center",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(center),
        .def_value = {.vec={0.5f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("center, the position 0 (UV space)"),
    },
    {
        .key       = "radius",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(radius),
        .def_value = {.vec={0.5f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("radii along each axis of the ellipse of the position 1 (UV space)"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_radialgradientpaint_class = {
    .id        = NGL_NODE_RADIALGRADIENTPAINT,
    .name      = "RadialGradientPaint",
    .init      = radialgradientpaint_init,
    .update    = radialgradientpaint_update,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct radialgradientpaint_opts),
    .priv_size = sizeof(struct radialgradientpaint_priv),
    .params    = radialgradientpaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

/*
 * SweepGradientPaint: around a center, from a start angle to an end angle
 */

struct sweepgradientpaint_opts {
    struct gradient_opts gradient;
    float center[2];
    float start_angle;
    float end_angle;
};

struct sweepgradientpaint_priv {
    struct paint_info info;
    struct gradient_stops stops;
};

static const char sweepgradientpaint_glsl[] =
    GRADIENT_GLSL
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    vec2 d = frag.content_uv - $center;\n"
    "    d.x *= frag.rect_size.x / frag.rect_size.y;\n"
    "    float angle = degrees(atan(d.y, d.x));\n"
    "    float span = $end_angle - $start_angle;\n"
    "    float t = mod(angle - $start_angle, 360.0) / (span != 0.0 ? span : 1e-20);\n"
    "    return $gradient_color(t);\n"
    "}\n";

static int sweepgradientpaint_init(struct ngl_node *node)
{
    struct sweepgradientpaint_priv *s = node->priv_data;
    const struct sweepgradientpaint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    int ret = gradient_init(node, info, &s->stops, &o->gradient);
    if (ret < 0)
        return ret;
    info->glsl = sweepgradientpaint_glsl;
    REGISTER_UNIFORM(info, "center",      NGPU_TYPE_VEC2, struct sweepgradientpaint_opts, center);
    REGISTER_UNIFORM(info, "start_angle", NGPU_TYPE_F32,  struct sweepgradientpaint_opts, start_angle);
    REGISTER_UNIFORM(info, "end_angle",   NGPU_TYPE_F32,  struct sweepgradientpaint_opts, end_angle);
    return 0;
}

static int sweepgradientpaint_update(struct ngl_node *node, double t)
{
    struct sweepgradientpaint_priv *s = node->priv_data;
    const struct sweepgradientpaint_opts *o = node->opts;
    return gradient_update(node, t, &s->stops, &o->gradient);
}

NGLI_STATIC_ASSERT(offsetof(struct sweepgradientpaint_priv, info) == 0,
                   "paint_info must be first in sweepgradientpaint_priv");

#define OFFSET(x) offsetof(struct sweepgradientpaint_opts, x)
static const struct node_param sweepgradientpaint_params[] = {
    GRADIENT_PARAMS(struct sweepgradientpaint_opts),
    {
        .key       = "center",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(center),
        .def_value = {.vec={0.5f, 0.5f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("center (UV space)"),
    },
    {
        .key       = "start_angle",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(start_angle),
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("angle of the position 0 in degrees, from the x axis, clockwise on screen"),
    },
    {
        .key       = "end_angle",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(end_angle),
        .def_value = {.f32=360.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("angle of the position 1 in degrees, past the start angle"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_sweepgradientpaint_class = {
    .id        = NGL_NODE_SWEEPGRADIENTPAINT,
    .name      = "SweepGradientPaint",
    .init      = sweepgradientpaint_init,
    .update    = sweepgradientpaint_update,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct sweepgradientpaint_opts),
    .priv_size = sizeof(struct sweepgradientpaint_priv),
    .params    = sweepgradientpaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

struct gradient4paint_priv {
    struct paint_info info;
};

struct gradient4paint_opts {
    struct paint_base_opts base_opts;
    float color_tl[3];
    float color_tr[3];
    float color_br[3];
    float color_bl[3];
    float opacity_tl;
    float opacity_tr;
    float opacity_br;
    float opacity_bl;
    int gradient_linear;
};

static const char gradient4paint_glsl[] =
    "float $g4(float tl, float tr, float br, float bl, vec2 uv) {\n"
    "    return mix(mix(tl, tr, uv.x), mix(bl, br, uv.x), uv.y);\n"
    "}\n"
    "vec3 $g4(vec3 tl, vec3 tr, vec3 br, vec3 bl, vec2 uv) {\n"
    "    return mix(mix(tl, tr, uv.x), mix(bl, br, uv.x), uv.y);\n"
    "}\n"
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    vec2 uv = frag.content_uv;\n"
    "    vec3 tl = $color_tl * $opacity_tl;\n"
    "    vec3 tr = $color_tr * $opacity_tr;\n"
    "    vec3 br = $color_br * $opacity_br;\n"
    "    vec3 bl = $color_bl * $opacity_bl;\n"
    "    float a = $g4($opacity_tl, $opacity_tr, $opacity_br, $opacity_bl, uv);\n"
    "    if ($gradient_linear != 0) {\n"
    "        vec3 lin = $g4(\n"
    "            ngli_srgb2linear(tl),\n"
    "            ngli_srgb2linear(tr),\n"
    "            ngli_srgb2linear(br),\n"
    "            ngli_srgb2linear(bl), uv);\n"
    "        return vec4(ngli_linear2srgb(lin), a);\n"
    "    }\n"
    "    return vec4($g4(tl, tr, br, bl, uv), a);\n"
    "}\n";

static int gradient4paint_init(struct ngl_node *node)
{
    struct gradient4paint_priv *s = node->priv_data;
    const struct gradient4paint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    info->helper_flags = PAINT_HELPER_SRGB;
    info->glsl = gradient4paint_glsl;
    info->opts = o;
    REGISTER_UNIFORM(info, "color_tl",        NGPU_TYPE_VEC3, struct gradient4paint_opts, color_tl);
    REGISTER_UNIFORM(info, "color_tr",        NGPU_TYPE_VEC3, struct gradient4paint_opts, color_tr);
    REGISTER_UNIFORM(info, "color_br",        NGPU_TYPE_VEC3, struct gradient4paint_opts, color_br);
    REGISTER_UNIFORM(info, "color_bl",        NGPU_TYPE_VEC3, struct gradient4paint_opts, color_bl);
    REGISTER_UNIFORM(info, "opacity_tl",      NGPU_TYPE_F32,  struct gradient4paint_opts, opacity_tl);
    REGISTER_UNIFORM(info, "opacity_tr",      NGPU_TYPE_F32,  struct gradient4paint_opts, opacity_tr);
    REGISTER_UNIFORM(info, "opacity_br",      NGPU_TYPE_F32,  struct gradient4paint_opts, opacity_br);
    REGISTER_UNIFORM(info, "opacity_bl",      NGPU_TYPE_F32,  struct gradient4paint_opts, opacity_bl);
    REGISTER_UNIFORM(info, "gradient_linear", NGPU_TYPE_I32,  struct gradient4paint_opts, gradient_linear);
    return 0;
}

NGLI_STATIC_ASSERT(offsetof(struct gradient4paint_priv, info) == 0,
                   "paint_info must be first in gradient4paint_priv");

#define OFFSET(x) offsetof(struct gradient4paint_opts, x)
static const struct node_param gradient4paint_params[] = {
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(base_opts.opacity),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),
    },
    {
        .key       = "premult",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(base_opts.premult),
        .def_value = {.i32 = 1},
        .desc      = NGLI_DOCSTRING("premultiply gradient color by its alpha"),
    },
    {
        .key       = "color_tl",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color_tl),
        .def_value = {.vec={1.f, 0.5f, 0.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("top-left color"),
    },
    {
        .key       = "color_tr",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color_tr),
        .def_value = {.vec={0.f, 1.f, 0.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("top-right color"),
    },
    {
        .key       = "color_br",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color_br),
        .def_value = {.vec={0.f, 0.5f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("bottom-right color"),
    },
    {
        .key       = "color_bl",
        .type      = NGLI_PARAM_TYPE_VEC3,
        .offset    = OFFSET(color_bl),
        .def_value = {.vec={1.f, 0.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("bottom-left color"),
    },
    {
        .key       = "opacity_tl",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity_tl),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the top-left color"),
    },
    {
        .key       = "opacity_tr",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity_tr),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the top-right color"),
    },
    {
        .key       = "opacity_br",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity_br),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the bottom-right color"),
    },
    {
        .key       = "opacity_bl",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(opacity_bl),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the bottom-left color"),
    },
    {
        .key       = "linear",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(gradient_linear),
        .def_value = {.i32=1},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("interpolate colors in linear light"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_gradient4paint_class = {
    .id        = NGL_NODE_GRADIENT4PAINT,
    .name      = "Gradient4Paint",
    .init      = gradient4paint_init,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct gradient4paint_opts),
    .priv_size = sizeof(struct gradient4paint_priv),
    .params    = gradient4paint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

struct noisepaint_priv {
    struct paint_info info;
};

struct noisepaint_opts {
    struct paint_base_opts base_opts;
    int noise_type;
    float amplitude;
    uint32_t octaves;
    float lacunarity;
    float gain;
    uint32_t seed;
    float scale[2];
    float evolution;
};

static const struct param_choices noisepaint_type_choices = {
    .name = "paint_noise_type",
    .consts = {
        {
            .key   = "blocky",
            .value = 0,
            .desc  = NGLI_DOCSTRING("blocky noise"),
        },
        {
            .key   = "perlin",
            .value = 1,
            .desc  = NGLI_DOCSTRING("perlin noise"),
        },
        {NULL}
    }
};

static const char noisepaint_glsl[] =
    "vec4 main(const ngl_FragmentInput frag) {\n"
    "    vec2 st = frag.content_uv * $noise_scale;\n"
    "    float n = ngli_fbm(vec3(st, $noise_evolution), $noise_type, $noise_amplitude,\n"
    "                       $noise_octaves, $noise_lacunarity, $noise_gain, $noise_seed);\n"
    "    n = (n + 1.0) / 2.0;\n"
    "    return vec4(vec3(n), 1.0);\n"
    "}\n";

static int noisepaint_init(struct ngl_node *node)
{
    struct noisepaint_priv *s = node->priv_data;
    const struct noisepaint_opts *o = node->opts;
    struct paint_info *info = &s->info;
    info->helper_flags = PAINT_HELPER_MISC_UTILS | PAINT_HELPER_NOISE;
    info->glsl = noisepaint_glsl;
    info->opts = o;
    REGISTER_UNIFORM(info, "noise_type",       NGPU_TYPE_I32,  struct noisepaint_opts, noise_type);
    REGISTER_UNIFORM(info, "noise_amplitude",  NGPU_TYPE_F32,  struct noisepaint_opts, amplitude);
    REGISTER_UNIFORM(info, "noise_octaves",    NGPU_TYPE_U32,  struct noisepaint_opts, octaves);
    REGISTER_UNIFORM(info, "noise_lacunarity", NGPU_TYPE_F32,  struct noisepaint_opts, lacunarity);
    REGISTER_UNIFORM(info, "noise_gain",       NGPU_TYPE_F32,  struct noisepaint_opts, gain);
    REGISTER_UNIFORM(info, "noise_seed",       NGPU_TYPE_U32,  struct noisepaint_opts, seed);
    REGISTER_UNIFORM(info, "noise_scale",      NGPU_TYPE_VEC2, struct noisepaint_opts, scale);
    REGISTER_UNIFORM(info, "noise_evolution",  NGPU_TYPE_F32,  struct noisepaint_opts, evolution);
    return 0;
}

NGLI_STATIC_ASSERT(offsetof(struct noisepaint_priv, info) == 0,
                   "paint_info must be first in noisepaint_priv");

#define OFFSET(x) offsetof(struct noisepaint_opts, x)
static const struct node_param noisepaint_params[] = {
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(base_opts.opacity),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),
    },
    {
        .key       = "premult",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(base_opts.premult),
        .def_value = {.i32 = 1},
        .desc      = NGLI_DOCSTRING("premultiply noise color by its alpha"),
    },
    {
        .key     = "type",
        .type    = NGLI_PARAM_TYPE_SELECT,
        .offset  = OFFSET(noise_type),
        .choices = &noisepaint_type_choices,
        .desc    = NGLI_DOCSTRING("noise algorithm"),
    },
    {
        .key       = "amplitude",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(amplitude),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("noise amplitude"),
    },
    {
        .key       = "octaves",
        .type      = NGLI_PARAM_TYPE_U32,
        .offset    = OFFSET(octaves),
        .def_value = {.u32=8},
        .desc      = NGLI_DOCSTRING("number of noise octaves"),
    },
    {
        .key       = "lacunarity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(lacunarity),
        .def_value = {.f32=2.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("frequency multiplier between octaves"),
    },
    {
        .key       = "gain",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(gain),
        .def_value = {.f32=0.5f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("amplitude multiplier between octaves"),
    },
    {
        .key    = "seed",
        .type   = NGLI_PARAM_TYPE_U32,
        .offset = OFFSET(seed),
        .desc   = NGLI_DOCSTRING("noise seed"),
    },
    {
        .key       = "scale",
        .type      = NGLI_PARAM_TYPE_VEC2,
        .offset    = OFFSET(scale),
        .def_value = {.vec={1.f, 1.f}},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("UV scale applied before noise sampling"),
    },
    {
        .key   = "evolution",
        .type  = NGLI_PARAM_TYPE_F32,
        .offset = OFFSET(evolution),
        .flags = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc  = NGLI_DOCSTRING("temporal evolution coordinate for the noise"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_noisepaint_class = {
    .id        = NGL_NODE_NOISEPAINT,
    .name      = "NoisePaint",
    .init      = noisepaint_init,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct noisepaint_opts),
    .priv_size = sizeof(struct noisepaint_priv),
    .params    = noisepaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};

struct custompaint_priv {
    struct paint_info info;
};

struct custompaint_opts {
    struct paint_base_opts base_opts;
    char *glsl;
    struct hmap *resources;
    struct ngl_node *texture;
    int color_output_count;
};


static int register_uniform(struct paint_info *info, const char *name, struct ngl_node *res)
{
    const struct variable_info *var = res->priv_data;
    struct paint_custom_uniform_def cu = {
        .type = var->data_type,
        .node = res,
    };
    snprintf(cu.name, sizeof(cu.name), "%s", name);
    return ngli_darray_try_push(&info->custom_uniforms, cu);
}

static int register_texture(struct paint_info *info, const char *name, struct ngl_node *res)
{
    struct paint_custom_texture_def ct = {
        .texture_node = res,
    };
    snprintf(ct.name, sizeof(ct.name), "%s", name);
    return ngli_darray_try_push(&info->custom_textures, ct);
}

static int register_block(struct paint_info *info, const char *name, struct ngl_node *res)
{
    struct paint_custom_block_def cb = {
        .node = res,
    };
    snprintf(cb.name, sizeof(cb.name), "%s", name);
    return ngli_darray_try_push(&info->custom_blocks, cb);
}

static int register_resource(struct paint_info *info, const char *name, struct ngl_node *res)
{
    switch (res->cls->category) {
    case NGLI_NODE_CATEGORY_VARIABLE: return register_uniform(info, name, res);
    case NGLI_NODE_CATEGORY_TEXTURE:  return register_texture(info, name, res);
    case NGLI_NODE_CATEGORY_BLOCK:    return register_block(info, name, res);
    default:
        ngli_assert(0);
    }
}

static int custompaint_init(struct ngl_node *node)
{
    struct custompaint_priv *s = node->priv_data;
    const struct custompaint_opts *o = node->opts;

    if (!o->glsl || !o->glsl[0]) {
        LOG(ERROR, "CustomPaint: glsl param is required");
        return NGL_ERROR_INVALID_USAGE;
    }

    struct paint_info *info = &s->info;
    info->opts = o;
    info->color_output_count = (size_t)o->color_output_count;

    info->glsl = o->glsl;
    info->custom = 1;
    info->texture = o->texture;

    if (o->resources) {
        const struct hmap_entry *entry = NULL;
        while ((entry = ngli_hmap_next(o->resources, entry))) {
            int ret = ngli_shader2d_check_key(entry->key.str, "CustomPaint");
            if (ret < 0)
                return ret;
            ret = register_resource(info, entry->key.str, entry->data);
            if (ret < 0)
                return ret;
        }
    }

    return 0;
}

NGLI_STATIC_ASSERT(offsetof(struct custompaint_priv, info) == 0,
                   "paint_info must be first in custompaint_priv");

#define OFFSET(x) offsetof(struct custompaint_opts, x)
static const struct node_param custompaint_params[] = {
    {
        .key       = "opacity",
        .type      = NGLI_PARAM_TYPE_F32,
        .offset    = OFFSET(base_opts.opacity),
        .def_value = {.f32=1.f},
        .flags     = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc      = NGLI_DOCSTRING("opacity of the paint content"),
    },
    {
        .key     = "scaling",
        .type    = NGLI_PARAM_TYPE_SELECT,
        .offset  = OFFSET(base_opts.scaling),
        .choices = &texturepaint_scaling_choices,
        .flags   = NGLI_PARAM_FLAG_ALLOW_LIVE_CHANGE,
        .desc    = NGLI_DOCSTRING("scaling mode of `texture` relative to the target shape bounds"),
    },
    {
        .key       = "premult",
        .type      = NGLI_PARAM_TYPE_BOOL,
        .offset    = OFFSET(base_opts.premult),
        .def_value = {.i32 = 1},
        .desc      = NGLI_DOCSTRING("premultiply the paint output color by its alpha"),
    },
    {
        .key    = "glsl",
        .type   = NGLI_PARAM_TYPE_STR,
        .offset = OFFSET(glsl),
        .desc   = NGLI_DOCSTRING("GLSL source defining the paint function; see the [shader guide](../expl/shaders.md#2d-shaders)"),
    },
    {
        .key        = "resources",
        .type       = NGLI_PARAM_TYPE_NODEDICT,
        .offset     = OFFSET(resources),
        .flags      = NGLI_PARAM_FLAG_PRESERVE_ORDER,
        .node_types = (const uint32_t[]){
            NGL_NODE_UNIFORMFLOAT,
            NGL_NODE_UNIFORMVEC2,
            NGL_NODE_UNIFORMVEC3,
            NGL_NODE_UNIFORMVEC4,
            NGL_NODE_UNIFORMCOLOR,
            NGL_NODE_UNIFORMQUAT,
            NGL_NODE_UNIFORMMAT4,
            NGL_NODE_UNIFORMINT,
            NGL_NODE_UNIFORMIVEC2,
            NGL_NODE_UNIFORMIVEC3,
            NGL_NODE_UNIFORMIVEC4,
            NGL_NODE_UNIFORMUINT,
            NGL_NODE_UNIFORMUIVEC2,
            NGL_NODE_UNIFORMUIVEC3,
            NGL_NODE_UNIFORMUIVEC4,
            NGL_NODE_UNIFORMBOOL,
            NGL_NODE_EVALFLOAT,
            NGL_NODE_EVALVEC2,
            NGL_NODE_EVALVEC3,
            NGL_NODE_EVALVEC4,
            NGL_NODE_ANIMATEDFLOAT,
            NGL_NODE_ANIMATEDVEC2,
            NGL_NODE_ANIMATEDVEC3,
            NGL_NODE_ANIMATEDVEC4,
            NGL_NODE_ANIMATEDQUAT,
            NGL_NODE_ANIMATEDCOLOR,
            NGL_NODE_NOISEFLOAT,
            NGL_NODE_NOISEVEC2,
            NGL_NODE_NOISEVEC3,
            NGL_NODE_NOISEVEC4,
            NGL_NODE_TIME,
            NGL_NODE_TEXTURE2D,
            NGL_NODE_TEXTURE2DARRAY,
            NGL_NODE_TEXTURE3D,
            NGL_NODE_TEXTURECUBE,
            NGL_NODE_CUSTOMTEXTURE,
            NGL_NODE_BLOCK,
            NGLI_NODE_NONE,
        },
        .desc = NGLI_DOCSTRING("resources available to `glsl`"),
    },
    {
        .key        = "texture",
        .type       = NGLI_PARAM_TYPE_NODE,
        .offset     = OFFSET(texture),
        .node_types = (const uint32_t[]){
            NGL_NODE_TEXTURE2D,
            NGL_NODE_CUSTOMTEXTURE,
            NGLI_NODE_NONE,
        },
        .desc       = NGLI_DOCSTRING("texture the paint shows, as `ngl_texture`: fitted or filled according to "
                                     "`scaling`, and moved by the draw content transform"),
    },
    {
        .key    = "color_output_count",
        .type   = NGLI_PARAM_TYPE_I32,
        .offset = OFFSET(color_output_count),
        .desc   = NGLI_DOCSTRING("number of fragment outputs for MRT rendering "
                                 "(0 means single output using ngli_color(), "
                                 ">0 uses ngli_colors() writing to ngl_out_color[])"),
    },
    {NULL}
};
#undef OFFSET

const struct node_class ngli_custompaint_class = {
    .id        = NGL_NODE_CUSTOMPAINT,
    .name      = "CustomPaint",
    .init      = custompaint_init,
    .update    = ngli_node_update_children,
    .pre_draw  = ngli_node_pre_draw_children,
    .draw      = ngli_node_draw_children,
    .uninit    = paint_uninit,
    .opts_size = sizeof(struct custompaint_opts),
    .priv_size = sizeof(struct custompaint_priv),
    .params    = custompaint_params,
    .flags     = NGLI_NODE_FLAG_SHAREABLE,
    .file      = __FILE__,
};
