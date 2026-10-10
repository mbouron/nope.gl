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

const vec2 corners[] = vec2[](
    vec2(0.0, 0.0),
    vec2(1.0, 0.0),
    vec2(0.0, 1.0),
    vec2(1.0, 1.0)
);

void ngli_vertex()
{
    /* The glyph quad in em, with an anti-aliasing fringe of a pixel */
    float size = ngli_glyph_origin.z;
    float margin = ngli_margin / size;
    vec2 em = mix(ngli_glyph_rect.xy - margin, ngli_glyph_rect.zw + margin, corners[ngl_vertex_index]);
    vec2 local_pos = ngli_glyph_origin.xy + em * size;
    ngli_v_em = em;
    ngli_v_hw = ngli_glyph_origin.w;
    ngli_v_fill_band = ngli_glyph_fill_band;
    ngli_v_stroke_band = ngli_glyph_stroke_band;
    ngli_v_fill_glyph = ngli_glyph_fill_glyph;
    ngli_v_stroke_glyph = ngli_glyph_stroke_glyph;
    ngli_emit_vertex(local_pos, (local_pos - ngli_paint_rect.xy) / ngli_paint_rect.zw);
}
