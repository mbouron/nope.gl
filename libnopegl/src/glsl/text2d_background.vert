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
    /*
     * The box with an anti-aliasing fringe of a pixel and the reach of the
     * blur, then moved by the effects. The paint stays on the box as it moves.
     */
    mat2 part_matrix = mat2(ngli_box_part_matrix);
    vec2 margin = ngli_units_per_pixel(part_matrix) + 3.0 * ngli_box_part_blur;
    vec2 rest_pos = mix(ngli_box_rect.xy - margin, ngli_box_rect.zw + margin, corners[ngl_vertex_index]);
    vec2 local_pos = part_matrix * rest_pos + ngli_box_part_offset.xy;
    ngli_v_box_pos = rest_pos;
    ngli_v_box_rect = ngli_box_rect;
    ngli_v_part_blur = ngli_box_part_blur;
    ngli_v_part_pos = local_pos;
    ngli_v_part_opacity = ngli_box_part_offset.z;
    ngli_v_part_clip = ngli_box_part_clip;
    ngli_v_part_feather = ngli_box_part_feather;
    ngli_v_part_fill = ngli_box_part_fill;
    /* No path to cut the box at */
    ngli_v_path_distance = 0.0;
    ngli_v_path_range = vec2(-1.0, 1.0);
    ngli_emit_vertex(local_pos, (rest_pos - ngli_paint_rect.xy) / ngli_paint_rect.zw);
}
