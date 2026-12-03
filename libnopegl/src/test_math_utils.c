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

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "math_utils.h"
#include "libnopeutil/utils.h"

static const struct {
    float value;
    uint32_t half;
} halves[] = {
    {0.f,             0x0000},
    {-0.f,            0x8000},
    {1.f,             0x3c00},
    {-2.f,            0xc000},
    {0.5f,            0x3800},
    {0.1f,            0x2e66},
    {1.f / 3.f,       0x3555},
    {0x1.002p0f,      0x3c00}, /* tie, to the even 1 */
    {0x1.0021p0f,     0x3c01},
    {0x1.006p0f,      0x3c02}, /* tie, to the even mantissa */
    {65504.f,         0x7bff}, /* largest */
    {65519.f,         0x7bff},
    {65520.f,         0x7c00}, /* tie, to infinity */
    {1e10f,           0x7c00},
    {-1e10f,          0xfc00},
    {INFINITY,        0x7c00},
    {-INFINITY,       0xfc00},
    {0x1p-14f,        0x0400}, /* smallest normal */
    {0x1.ff8p-15f,    0x03ff}, /* largest subnormal */
    {0x1.ffcp-15f,    0x0400}, /* tie, to the even smallest normal */
    {0x1p-24f,        0x0001}, /* smallest subnormal */
    {0x1.4p-24f,      0x0001},
    {0x1.8p-24f,      0x0002}, /* tie, to the even 2^-23 */
    {0x1.8p-25f,      0x0001},
    {0x1p-25f,        0x0000}, /* tie, to the even zero */
    {-0x1p-25f,       0x8000},
    {0x1p-30f,        0x0000},
};

int main(void)
{
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(halves); i++) {
        const uint32_t half = ngli_pack_half2x16(halves[i].value, 0.f);
        if (half != halves[i].half) {
            fprintf(stderr, "%a: 0x%04x instead of 0x%04x\n", halves[i].value, half, halves[i].half);
            return EXIT_FAILURE;
        }
    }

    /* A quiet NaN keeps its sign */
    const uint32_t nan = ngli_pack_half2x16(-NAN, 0.f);
    ngli_assert((nan & 0xfe00U) == 0xfe00U);

    /* x in the low bits */
    ngli_assert(ngli_pack_half2x16(1.f, -2.f) == 0xc0003c00U);
    return EXIT_SUCCESS;
}
