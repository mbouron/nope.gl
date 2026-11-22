/*
 * Copyright 2024-2025 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#ifndef NPRIV_HMAP_H
#define NPRIV_HMAP_H

#include <stdint.h>
#include <stdlib.h>

#include "nopeutil_prefix.h"
#include "utils.h"

#ifndef HMAP_SIZE_NBIT
#define HMAP_SIZE_NBIT 3
#endif

struct hmap;

union hmap_key {
    void *ptr;
    char *str;
    uint64_t u64;
    uint8_t u8_8[8];
};

struct hmap_key_funcs {
    uint32_t (*hash)(union hmap_key x);             // mixing/hashing of a key
    int (*cmp)(union hmap_key a, union hmap_key b); // compare 2 keys (0 if identical)
    union hmap_key (*dup)(union hmap_key x);        // create a copy of the key
    int (*check)(union hmap_key x);                 // check whether the key is valid or not
    void (*free)(union hmap_key x);                 // free a key
};

struct hmap_entry {
    union hmap_key key;
    void *data;
    uint32_t hash;
};

enum hmap_type {
    NPRIV_HMAP_TYPE_PTR,
    NPRIV_HMAP_TYPE_STR,
    NPRIV_HMAP_TYPE_U64,
    NPRIV_HMAP_TYPE_NB
};

struct hmap *npriv_hmap_create(enum hmap_type type);
struct hmap *npriv_hmap_create_ptr(const struct hmap_key_funcs *key_funcs);
struct hmap *npriv_hmap_try_create(enum hmap_type type);
struct hmap *npriv_hmap_try_create_ptr(const struct hmap_key_funcs *key_funcs);
void npriv_hmap_set_free_func(struct hmap *hm, npriv_user_free_func_type user_free_func, void *user_arg);
size_t npriv_hmap_count(const struct hmap *hm);
void npriv_hmap_set_ptr(struct hmap *hm, const void *ptr, void *data);
void npriv_hmap_set_str(struct hmap *hm, const char *str, void *data);
void npriv_hmap_set_u64(struct hmap *hm, uint64_t u64, void *data);
int npriv_hmap_try_set_ptr(struct hmap *hm, const void *ptr, void *data);
int npriv_hmap_try_set_str(struct hmap *hm, const char *str, void *data);
int npriv_hmap_try_set_u64(struct hmap *hm, uint64_t u64, void *data);
void *npriv_hmap_get_ptr(const struct hmap *hm, const void *ptr);
void *npriv_hmap_get_str(const struct hmap *hm, const char *str);
void *npriv_hmap_get_u64(const struct hmap *hm, uint64_t u64);
struct hmap_entry *npriv_hmap_next(const struct hmap *hm, const struct hmap_entry *prev);
void npriv_hmap_freep(struct hmap **hmp);

#endif
