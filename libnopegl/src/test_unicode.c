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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unicode.h"
#include "libnopeutil/utils.h"

#define MAX_CODEPOINTS 64

/*
 * Run a Unicode conformance test file: each line alternates break markers
 * (÷ allowed, × prohibited) and hexadecimal code points.
 */
static int run_conformance(const char *path, int line_breaks)
{
    FILE *f = fopen(path, "r");
    if (!f) {
        fprintf(stderr, "could not open %s\n", path);
        return 1;
    }

    char line[4096];
    int nb_cases = 0, nb_failures = 0;
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#')
            continue;

        uint32_t cps[MAX_CODEPOINTS];
        int expected[MAX_CODEPOINTS];
        size_t n = 0;
        char *p = line;
        while (*p) {
            if (!strncmp(p, "\xc3\xb7", 2)) { /* ÷ */
                if (n)
                    expected[n - 1] = 1;
                p += 2;
            } else if (!strncmp(p, "\xc3\x97", 2)) { /* × */
                if (n)
                    expected[n - 1] = 0;
                p += 2;
            } else if ((*p >= '0' && *p <= '9') || (*p >= 'A' && *p <= 'F')) {
                if (n == MAX_CODEPOINTS) {
                    fprintf(stderr, "too many code points: %s", line);
                    fclose(f);
                    return 1;
                }
                cps[n++] = (uint32_t)strtoul(p, &p, 16);
            } else {
                p++;
            }
        }
        if (!n)
            continue;

        uint8_t breaks[MAX_CODEPOINTS];
        if (line_breaks)
            ngli_unicode_get_line_breaks(cps, n, breaks);
        else
            ngli_unicode_get_grapheme_breaks(cps, n, breaks);

        nb_cases++;
        for (size_t i = 0; i < n; i++) {
            const int got = breaks[i] != 0;
            if (got != expected[i]) {
                if (nb_failures < 20)
                    fprintf(stderr, "%s: break after code point %zu is %d, expected %d: %s",
                            path, i, got, expected[i], line);
                nb_failures++;
                break;
            }
        }
    }
    fclose(f);
    printf("%s: %d/%d cases pass\n", path, nb_cases - nb_failures, nb_cases);
    return nb_failures != 0 || nb_cases == 0;
}

static int test_utf8(void)
{
    /* Valid sequences of every length, then invalid ones: lone continuation,
     * truncated, overlong, surrogate */
    const char str[] = "a\xc3\xa9\xe2\x82\xac\xf0\x9f\x98\x80" "\x80" "\xe2\x82" "z" "\xc0\xaf" "\xed\xa0\x80";
    const uint32_t expected[] = {'a', 0xE9, 0x20AC, 0x1F600, 0xFFFD, 0xFFFD, 'z', 0xFFFD, 0xFFFD, 0xFFFD};
    const size_t expected_offsets[] = {0, 1, 3, 6, 10, 11, 13, 14, 15, 16};
    uint32_t cps[16];
    size_t offsets[16];
    const size_t n = ngli_utf8_decode(str, sizeof(str) - 1, cps, offsets);
    int ret = n != NGLI_ARRAY_SIZE(expected) || ngli_utf8_decode(str, sizeof(str) - 1, NULL, NULL) != n;
    for (size_t i = 0; !ret && i < n; i++)
        ret |= cps[i] != expected[i] || offsets[i] != expected_offsets[i];
    printf("utf8: %s\n", ret ? "FAIL" : "pass");
    return ret;
}

static int test_emoji_presentation(void)
{
    static const struct {
        uint32_t cps[8];
        size_t count;
        int emoji;
    } cases[] = {
        {{'a'}, 1, 0},
        {{0x2764}, 1, 0},                  /* heavy black heart: text by default */
        {{0x2764, 0xFE0F}, 2, 1},          /* with the emoji presentation selector */
        {{0x2615}, 1, 1},                  /* hot beverage: emoji by default */
        {{0x2615, 0xFE0E}, 2, 0},          /* with the text presentation selector */
        {{'1'}, 1, 0},
        {{'1', 0xFE0F, 0x20E3}, 3, 1},     /* keycap */
        {{'1', 0x20E3}, 2, 1},
        {{0x1F1EB, 0x1F1F7}, 2, 1},        /* flag */
        {{0x1F44D, 0x1F3FD}, 2, 1},        /* skin tone */
        {{0x1F468, 0x200D, 0x1F469}, 3, 1}, /* ZWJ sequence */
        {{0x1F321}, 1, 0},                 /* thermometer: text by default */
    };
    int ret = 0;
    for (size_t i = 0; i < NGLI_ARRAY_SIZE(cases); i++)
        ret |= ngli_unicode_is_emoji_presentation(cases[i].cps, cases[i].count) != cases[i].emoji;
    printf("emoji presentation: %s\n", ret ? "FAIL" : "pass");
    return ret;
}

int main(int ac, char **av)
{
    if (ac != 3) {
        fprintf(stderr, "usage: %s LineBreakTest.txt GraphemeBreakTest.txt\n", av[0]);
        return 1;
    }
    int ret = test_utf8();
    ret |= test_emoji_presentation();
    ret |= run_conformance(av[1], 1);
    ret |= run_conformance(av[2], 0);
    return ret;
}
