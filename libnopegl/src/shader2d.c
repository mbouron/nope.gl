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

#include <stdio.h>
#include <string.h>

#include "glsl_lexer.h"
#include "libnopeutil/bstr.h"
#include "libnopeutil/memory.h"
#include "libnopeutil/string.h"
#include "log.h"
#include "shader2d.h"

static bool is_glsl_ident(char c)
{
    return (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') ||
           c == '_';
}

int ngli_shader2d_check_key(const char *key, const char *label)
{
    if (!key[0] || (key[0] >= '0' && key[0] <= '9'))
        goto fail;

    for (const char *p = key; *p; p++)
        if (!is_glsl_ident(*p))
            goto fail;

    if (strlen(key) >= NGLI_SHADER2D_NAME_LEN)
        goto fail;

    if (!strcmp(key, "main"))
        goto fail;

    const char * const reserved[] = {"gl_", "ngl_", "ngli_"};
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(reserved); i++) {
        if (!strncmp(key, reserved[i], strlen(reserved[i])))
            goto fail;
    }
    return 0;

fail:
    LOG(ERROR, "%s: invalid or reserved GLSL resource key \"%s\" (maximum %d characters)",
        label, key, NGLI_SHADER2D_NAME_LEN - 1);
    return NGL_ERROR_INVALID_USAGE;
}

void ngli_shader2d_init(struct shader2d *s)
{
    *s = (struct shader2d){0};
}

#define PAINT_TEXTURE "ngl_texture"

static int rewrite_source(struct bstr *out, const char *source, const char *entry,
                          const char *texture, const char *prefix)
{
    struct ngli_glsl_lexer *lexer = ngli_glsl_lexer_create(source);
    const char *segment = source;
    struct ngli_glsl_token token;
    const size_t texture_len = strlen(PAINT_TEXTURE);
    while (ngli_glsl_lexer_next(lexer, &token)) {
        const char *replacement;
        const char *suffix = "";
        if (!token.directive && !strcmp(token.text, "main")) {
            replacement = entry;
        } else if (prefix && token.text[0] == '$') {
            replacement = prefix;
            suffix = token.text + 1;
        } else if (texture && !strncmp(token.text, PAINT_TEXTURE, texture_len) &&
                   (!token.text[texture_len] || token.text[texture_len] == '_')) {
            replacement = texture;
            suffix = token.text + texture_len;
        } else {
            continue;
        }
        ngli_bstr_write(out, segment, (size_t)(token.start - segment));
        ngli_bstr_print(out, replacement);
        ngli_bstr_print(out, suffix);
        for (size_t i = 0; i < token.spliced_lines; i++)
            ngli_bstr_print(out, "\\\n");
        segment = token.end;
    }
    ngli_bstr_print(out, segment);
    ngli_glsl_lexer_freep(&lexer);
    return ngli_bstr_check(out);
}

int ngli_shader2d_write_builtin(struct bstr *out, const char *source, const char *entry, const char *prefix)
{
    return rewrite_source(out, source, entry, NULL, prefix);
}

int ngli_shader2d_write_source(struct bstr *out, const char *source, const char *entry,
                               const char *texture, bool multiple_outputs, int source_id, const char *label)
{
    ngli_bstr_printf(out, "%s %s(const ngl_FragmentInput frag);\n", multiple_outputs ? "void" : "vec4", entry);
    LOG(DEBUG, "GLSL source %d: %s", source_id, label);
    ngli_bstr_printf(out, "#line 1 %d\n", source_id);
    int ret = rewrite_source(out, source, entry, texture, NULL);
    ngli_bstr_print(out, "\n#line 1 0\n");
    return ret;
}

int ngli_shader2d_add_texture(struct shader2d *s, const char *name)
{
    for (size_t i = 0; i < s->textures.count; i++)
        if (!strcmp(s->textures.data[i], name))
            return 0;
    char *copy = ngli_strdup(name);
    if (!copy)
        return NGL_ERROR_MEMORY;
    int ret = ngli_darray_try_push(&s->textures, copy);
    if (ret < 0)
        ngli_free(copy);
    return ret;
}

void ngli_shader2d_write_header(const struct shader2d *s, struct bstr *out)
{
    ngli_bstr_print(out,
        "struct ngl_FragmentInput {\n"
        "    vec2 rect_uv;\n"
        "    vec2 rect_size;\n"
        "    vec2 content_uv;\n"
        "    vec2 canvas_px;\n"
        "    vec2 _uv;\n"
        "    vec2 _coord;\n"
        "    vec4 _lin;\n"
        "    vec2 _off;\n"
        "    vec4 _content_lin;\n"
        "    vec2 _content_off;\n"
        "};\n"
        "vec2 ngl_content_uv(const ngl_FragmentInput frag, vec2 p) {\n"
        "    return mat2(frag._content_lin.xy, frag._content_lin.zw) * p + frag._content_off;\n"
        "}\n");
    for (size_t i = 0; i < s->textures.count; i++) {
        const char *k = s->textures.data[i];
        ngli_bstr_printf(out,
            "vec2 %s_coord(const ngl_FragmentInput frag) { return ngli_v_%s_coord; }\n"
            "vec2 %s_coord(const ngl_FragmentInput frag, vec2 uv) {\n"
            "    return (%s_coord_matrix * vec4(uv, 0.0, 1.0)).xy;\n"
            "}\n", k, k, k, k);
        ngli_bstr_printf(out,
            "vec4 %s_sample(const ngl_FragmentInput frag) { return ngl_texvideo(%s, %s_coord(frag)); }\n"
            "vec4 %s_sample(const ngl_FragmentInput frag, vec2 uv) { return ngl_texvideo(%s, %s_coord(frag, uv)); }\n",
            k, k, k, k, k, k);
    }
}

void ngli_shader2d_write_texture_helpers(struct bstr *out, const char *name, const char *clamp)
{
    ngli_bstr_printf(out,
        "vec2 %s_uv(const ngl_FragmentInput frag) { return frag._uv; }\n"
        "vec2 %s_uv(const ngl_FragmentInput frag, vec2 p) {\n"
        "    return mat2(frag._lin.xy, frag._lin.zw) * p + frag._off;\n"
        "}\n"
        "vec2 %s_coord(const ngl_FragmentInput frag) { return frag._coord; }\n"
        "vec2 %s_coord(const ngl_FragmentInput frag, vec2 uv) {\n"
        "    return (%s_coord_matrix * vec4(uv, 0.0, 1.0)).xy;\n"
        "}\n",
        name, name, name, name, name);
    if (clamp) {
        ngli_bstr_printf(out,
            "vec4 %s_sample(const ngl_FragmentInput frag) {\n"
            "    return ngl_texvideo(%s, clamp(%s_coord(frag), %s.xy, %s.zw));\n"
            "}\n"
            "vec4 %s_sample(const ngl_FragmentInput frag, vec2 uv) {\n"
            "    return ngl_texvideo(%s, clamp(%s_coord(frag, uv), %s.xy, %s.zw));\n"
            "}\n",
            name, name, name, clamp, clamp, name, name, name, clamp, clamp);
    } else {
        ngli_bstr_printf(out,
            "vec4 %s_sample(const ngl_FragmentInput frag) { return ngl_texvideo(%s, %s_coord(frag)); }\n"
            "vec4 %s_sample(const ngl_FragmentInput frag, vec2 uv) { return ngl_texvideo(%s, %s_coord(frag, uv)); }\n",
            name, name, name, name, name, name);
    }
}

int ngli_shader2d_write_vertex(struct shader2d *s, struct bstr *out, const char *base,
                               const struct ngpu_pgcraft_iovar *vars, size_t var_count,
                               const char *uv)
{
    ngli_darray_reset(&s->varyings);
    for (size_t i = 0; i < var_count; i++) {
        if (ngli_darray_try_push(&s->varyings, vars[i]) < 0)
            return NGL_ERROR_MEMORY;
    }
    ngli_bstr_print(out, base);
    ngli_bstr_print(out, "\nvoid main() {\n    ngli_vertex();\n");
    for (size_t i = 0; i < s->textures.count; i++) {
        const char *name = s->textures.data[i];
        struct ngpu_pgcraft_iovar var = {.type = NGPU_TYPE_VEC2};
        snprintf(var.name, sizeof(var.name), "ngli_v_%s_coord", name);
        int ret = ngli_darray_try_push(&s->varyings, var);
        if (ret < 0)
            return ret;
        ngli_bstr_printf(out, "    %s = (%s_coord_matrix * vec4(%s, 0.0, 1.0)).xy;\n", var.name, name, uv);
    }
    ngli_bstr_print(out, "}\n");
    return ngli_bstr_check(out);
}

void ngli_shader2d_reset(struct shader2d *s)
{
    for (size_t i = 0; i < s->textures.count; i++)
        ngli_free(s->textures.data[i]);
    ngli_darray_reset(&s->textures);
    ngli_darray_reset(&s->varyings);
}
