/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2023 Clément Bœsch <u pkh.me>
 * Copyright 2023 Nope Forge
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

#ifndef PRNG_H
#define PRNG_H

#include <stddef.h>
#include <stdint.h>

#include "libnopeutil/utils.h"

/*
 * SplitMix64, public domain code from Sebastiano Vigna (2015)
 * See https://xoshiro.di.unimi.it/splitmix64.c
 */
static inline uint64_t ngli_prng64_next(uint64_t *state)
{
    uint64_t z = *state;
    *state += 0x9e3779b97f4a7c15;
    z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9;
    z = (z ^ (z >> 27)) * 0x94d049bb133111eb;
    return z ^ (z >> 31);
}

/* Fisher-Yates shuffle */
#define NGLI_PRNG_SHUFFLE(state, values, n) do {                        \
    for (size_t i_ = 0; i_ + 1 < (n); i_++) {                           \
        const size_t r_ = i_ + (size_t)ngli_prng64_next(state) % ((n) - i_); \
        NGLI_SWAP((values)[i_], (values)[r_]);                          \
    }                                                                   \
} while (0)

#endif
