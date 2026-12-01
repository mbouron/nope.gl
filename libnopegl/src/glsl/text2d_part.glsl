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


/*
 * Factor the effects apply to a fragment of a text: their opacity and the
 * coverage of their clip window (x0, y0, x1, y1) at the fragment position,
 * ramping over the soft edges inside it (left, top, right, bottom widths),
 * anti-aliased over a pixel
 */
float text2d_part_alpha(vec2 pos, vec4 clip, vec4 feather, float opacity)
{
    vec2 aa = max(fwidth(pos), 1e-6);
    vec2 lo = clamp((pos - clip.xy + 0.5 * aa) / (feather.xy + aa), 0.0, 1.0);
    vec2 hi = clamp((clip.zw - pos + 0.5 * aa) / (feather.zw + aa), 0.0, 1.0);
    return opacity * lo.x * lo.y * hi.x * hi.y;
}
