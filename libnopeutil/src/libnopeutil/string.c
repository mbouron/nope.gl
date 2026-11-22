/*
 * Copyright 2024-2025 Matthieu Bouron <matthieu.bouron@gmail.com>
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

#include <inttypes.h>
#include <limits.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "bstr.h"
#include "memory.h"
#include "string.h"

char *npriv_strdup(const char *s)
{
    if (!s)
        return NULL;
    const size_t len = strlen(s);
    char *r = npriv_try_malloc(len + 1);
    if (!r)
        return NULL;
    memcpy(r, s, len);
    r[len] = 0;
    return r;
}

char *npriv_asprintf(const char *fmt, ...)
{
    va_list va;

    va_start(va, fmt);
    int len = vsnprintf(NULL, 0, fmt, va);
    va_end(va);
    if (len < 0)
        return NULL;

    const size_t n = (size_t)len + 1;
    char *p = npriv_try_malloc(n);
    if (!p)
        return NULL;

    va_start(va, fmt);
    len = vsnprintf(p, n, fmt, va);
    va_end(va);
    if (len < 0)
        npriv_freep(&p);

    return p;
}
static int count_lines(const char *s)
{
    int count = 0;
    while (*s) {
        const size_t len = strcspn(s, "\n");
        count++;
        if (!s[len])
            break;
        s += len + 1;
    }
    return count;
}

static int count_digits(int x)
{
    int n = 1;
    while (x /= 10)
        n++;
    return n;
}

static const char *skip_blanks(const char *s)
{
    while (*s == ' ' || *s == '\t')
        s++;
    return s;
}

/* Parse a decimal number in [0, INT_MAX] */
static const char *parse_number(const char *s, int *value)
{
    if (*s < '0' || *s > '9')
        return NULL;
    int v = 0;
    while (*s >= '0' && *s <= '9') {
        const int digit = *s++ - '0';
        if (v > (INT_MAX - digit) / 10)
            return NULL;
        v = v * 10 + digit;
    }
    *value = v;
    return s;
}

/* Parse a "#line line [source]" directive, which numbers the next line */
static void parse_line_directive(const char *s, int64_t *line, int *source)
{
    s = skip_blanks(s);
    if (strncmp(s, "#line", 5))
        return;
    int value;
    s = parse_number(skip_blanks(s + 5), &value);
    if (!s)
        return;
    *line = value;
    s = parse_number(skip_blanks(s), &value);
    if (s)
        *source = value;
}

char *npriv_numbered_lines(const char *s)
{
    struct bstr *b = npriv_bstr_create();
    if (!b)
        return NULL;

    const int nb_lines = count_lines(s);
    const int nb_digits = count_digits(nb_lines);
    int64_t line = 1;
    int source = 0;
    while (*s) {
        const size_t len = strcspn(s, "\n");
        npriv_bstr_printf(b, "%d:%*" PRId64 " %.*s\n", source, nb_digits, line++, (int)len, s);
        parse_line_directive(s, &line, &source);
        if (!s[len])
            break;
        s += len + 1;
    }

    char *ret = npriv_bstr_strdup(b);
    npriv_bstr_freep(&b);
    if (!ret)
        return NULL;

    size_t len = strlen(ret);
    while (len && ret[len - 1] == '\n')
        ret[--len] = 0;

    return ret;
}

bool npriv_str_is_empty(const char *s)
{
    return !s || *s == '\0';
}
