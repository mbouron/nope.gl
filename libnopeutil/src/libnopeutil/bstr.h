/*
 * Copyright 2023-2025 Matthieu Bouron <matthieu.bouron@gmail.com>
 * Copyright 2016-2022 GoPro Inc.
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

#ifndef NPRIV_BSTR_H
#define NPRIV_BSTR_H

#include <stdarg.h>
#include <stddef.h>

#include "nopeutil_prefix.h"
#include "utils.h"

struct bstr;

struct bstr *npriv_bstr_create(void);
void npriv_bstr_write(struct bstr *b, const char *str, size_t len);
void npriv_bstr_print(struct bstr *b, const char *str);
void npriv_bstr_printf(struct bstr *b, const char *fmt, ...) npriv_printf_format(2, 3);
void npriv_bstr_clear(struct bstr *b);
int npriv_bstr_truncate(struct bstr *b, size_t len);
char *npriv_bstr_strdup(const struct bstr *b);
const char *npriv_bstr_strptr(const struct bstr *b);
size_t npriv_bstr_len(const struct bstr *b);
int npriv_bstr_check(const struct bstr *b);
void npriv_bstr_freep(struct bstr **bp);

#endif
