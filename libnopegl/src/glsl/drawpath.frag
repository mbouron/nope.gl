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

#include slug.glsl

/*
 * Coverages of the fill (Slug) and of the stroke (stroke elements). The inside
 * and outside stroke alignments keep the part of a centered stroke of twice
 * the width inside or outside the fill area.
 */
ngli_coverage_info ngli_coverage()
{
    float fill = 0.0;
    if (ngli_has_fill != 0)
        fill = SlugRender(ngli_v_local_pos, ngli_fill_band_transform, ngli_fill_glyph, false, ngli_fill_rule == 1,
                          ngli_supersample != 0).x;

    float stroke = 0.0;
    if (ngli_has_stroke != 0) {
        stroke = SlugStroke(ngli_v_local_pos, ngli_stroke_band_transform, ngli_stroke_glyph, ngli_stroke_half_width);
        if (ngli_stroke_alignment == 0)
            stroke *= fill;
        else if (ngli_stroke_alignment == 2)
            stroke *= 1.0 - fill;
    }

    return ngli_coverage_info(ngli_fill_visible != 0 ? fill : 0.0, stroke, 1.0);
}
