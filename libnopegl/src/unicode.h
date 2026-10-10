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

#ifndef UNICODE_H
#define UNICODE_H

#include <stddef.h>
#include <stdint.h>

enum ngli_line_break {
    NGLI_LINE_BREAK_PROHIBITED,
    NGLI_LINE_BREAK_ALLOWED,
    NGLI_LINE_BREAK_MANDATORY,
};

/*
 * Line breaking opportunities, as the Unicode line breaking algorithm
 * (UAX #14) defines them, with the regular expression form of LB25 its
 * conformance tests use: breaks[i] is the break after code point i, the end
 * of the text being a mandatory break.
 */
void ngli_unicode_get_line_breaks(const uint32_t *codepoints, size_t count, uint8_t *breaks);

/*
 * Extended grapheme cluster boundaries (UAX #29): breaks[i] is set when a
 * boundary follows code point i, the end of the text being a boundary.
 */
void ngli_unicode_get_grapheme_breaks(const uint32_t *codepoints, size_t count, uint8_t *breaks);

/*
 * Whether a grapheme cluster presents as an emoji (UTS #51): a code point of
 * default emoji presentation, or an emoji presentation selector (U+FE0F), a
 * keycap, a ZWJ sequence, a flag, a skin tone; the text presentation selector
 * (U+FE0E) makes it text.
 */
int ngli_unicode_is_emoji_presentation(const uint32_t *codepoints, size_t count);

/*
 * Decode UTF-8 into code points: invalid sequences decode as U+FFFD. With dst
 * NULL, return the number of code points only. offsets, if not NULL, receives
 * the byte offset of each code point.
 */
size_t ngli_utf8_decode(const char *str, size_t len, uint32_t *dst, size_t *offsets);

#endif
