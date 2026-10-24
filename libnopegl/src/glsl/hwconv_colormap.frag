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
 * Colors converted to sRGB in linear light: decoding curves of the input (ICC
 * profile or transfer function), primaries matrix, clipping, sRGB encoding
 */

float decode(float v, int c)
{
    float last = float(textureSize(curves, 0).x - 1);
    float x = clamp(v, 0.0, 1.0) * last;
    float i = min(floor(x), last - 1.0);
    float a = texelFetch(curves, ivec2(int(i), 0), 0)[c];
    float b = texelFetch(curves, ivec2(int(i) + 1, 0), 0)[c];
    return mix(a, b, x - i);
}

void main()
{
    vec4 color = ngl_texvideo(tex, tex_coord);
    vec3 lin = vec3(decode(color.r, 0), decode(color.g, 1), decode(color.b, 2));
    lin = clamp((colormap.matrix * vec4(lin, 0.0)).rgb, 0.0, 1.0);
    vec3 srgb = mix(lin * 12.92, 1.055 * pow(lin, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, lin));
    ngl_out_color = vec4(srgb, color.a);
}
