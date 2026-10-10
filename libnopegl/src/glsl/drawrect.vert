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

const vec2 uvcoords[] = vec2[](
    vec2(0.0, 0.0),
    vec2(1.0, 0.0),
    vec2(0.0, 1.0),
    vec2(1.0, 1.0)
);

void ngli_vertex()
{
    vec2 uvcoord = uvcoords[ngl_vertex_index];
    vec2 dir = sign(uvcoord - 0.5);
    vec2 local_pos = ngli_paint_rect.xy + uvcoord * ngli_paint_rect.zw + dir * ngli_margin_px;
    /* Match the geometry dilation for both coverage and paint coordinates */
    ngli_emit_vertex(local_pos, uvcoord + dir * ngli_margin_uv);
}
