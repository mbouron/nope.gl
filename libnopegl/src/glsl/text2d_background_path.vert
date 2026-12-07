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


void ngli_vertex()
{
    /*
     * The boxes come bent along the path, grown by their anti-aliasing fringe
     * and the reach of their blur. The paint stays on the box at rest.
     */
    vec2 rest_pos = ngli_band_pos.zw;
    ngli_v_box_pos = rest_pos;
    ngli_v_box_rect = ngli_band_rect;
    ngli_v_part_blur = ngli_band_part.w;
    ngli_v_part_pos = ngli_band_part.xy;
    ngli_v_part_opacity = ngli_band_range.z;
    ngli_v_part_clip = ngli_band_part_clip;
    ngli_v_part_feather = ngli_band_part_feather;
    ngli_v_part_fill = ngli_band_part_fill;
    ngli_v_path_distance = ngli_band_part.z;
    ngli_v_path_range = ngli_band_range.xy;
    ngli_emit_vertex(ngli_band_pos.xy, (rest_pos - ngli_paint_rect.xy) / ngli_paint_rect.zw);
}
