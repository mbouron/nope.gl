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

#include <stdbool.h>

#include "unicode.h"
#include "unicode_data.h"
#include "libnopeutil/utils.h"

static int find_range(const struct unicode_range *ranges, size_t nb_ranges, uint32_t cp)
{
    size_t lo = 0, hi = nb_ranges;
    while (lo < hi) {
        const size_t mid = lo + (hi - lo) / 2;
        if (cp < ranges[mid].start)
            hi = mid;
        else if (cp > ranges[mid].end)
            lo = mid + 1;
        else
            return (int)mid;
    }
    return -1;
}

#define IN_RANGES(ranges, cp) (find_range(ranges, NGLI_ARRAY_SIZE(ranges), cp) >= 0)

static enum unicode_lb get_lb(uint32_t cp)
{
    const int i = find_range(unicode_lb_ranges, NGLI_ARRAY_SIZE(unicode_lb_ranges), cp);
    return i < 0 ? UNICODE_LB_AL : (enum unicode_lb)unicode_lb_ranges[i].value;
}

static enum unicode_gb get_gb(uint32_t cp)
{
    const int i = find_range(unicode_gb_ranges, NGLI_ARRAY_SIZE(unicode_gb_ranges), cp);
    return i < 0 ? UNICODE_GB_OTHER : (enum unicode_gb)unicode_gb_ranges[i].value;
}

#define IS(c, ...) is_one_of((c), (const enum unicode_lb[]){__VA_ARGS__}, \
                             sizeof((const enum unicode_lb[]){__VA_ARGS__}) / sizeof(enum unicode_lb))

static bool is_one_of(enum unicode_lb c, const enum unicode_lb *set, size_t n)
{
    for (size_t i = 0; i < n; i++)
        if (c == set[i])
            return true;
    return false;
}

/* State of the line breaking, along the code points */
struct lb_state {
    enum unicode_lb a;      /* class before the position, combining marks attached (LB9, LB10) */
    uint32_t a_cp;          /* code point of that class */
    enum unicode_lb before_a;
    enum unicode_lb before_sp; /* last class other than SP */
    bool zw_before_sp;      /* LB8: ZW SP* */
    bool after_zwj;         /* LB8a: the previous code point is ZWJ */
    size_t nb_ri;           /* consecutive regional indicators ending at a */
    enum {
        NUM_NONE,
        NUM_IN,             /* NU (NU | SY | IS)* */
        NUM_CLOSED,         /* NU (NU | SY | IS)* (CL | CP) */
    } num;
};

/* Class of the code point following i, combining marks attached to it skipped (LB9) */
static enum unicode_lb next_class(const uint32_t *cps, size_t count, size_t i)
{
    for (size_t j = i + 1; j < count; j++) {
        const enum unicode_lb c = get_lb(cps[j]);
        if (c != UNICODE_LB_CM && c != UNICODE_LB_ZWJ)
            return c;
    }
    return UNICODE_LB_AL; /* none: no rule looking ahead matches */
}

/*
 * Break between the class a (state) and b, the class of code point i; b is
 * replaced by AL when LB10 applies. Return the break, and through absorbed
 * whether b attaches to a (LB9).
 */
static enum ngli_line_break lb_pair(const struct lb_state *s, enum unicode_lb *bp, uint32_t b_cp,
                                    const uint32_t *cps, size_t count, size_t i, bool *absorbed)
{
    const enum unicode_lb a = s->a;
    enum unicode_lb b = *bp;

    /*
     * LB9: X (CM | ZWJ)* is X; LB10: remaining CM and ZWJ are AL. The class
     * treatment holds whatever rule decides the break.
     */
    *absorbed = false;
    if (b == UNICODE_LB_CM || b == UNICODE_LB_ZWJ) {
        if (!IS(a, UNICODE_LB_BK, UNICODE_LB_CR, UNICODE_LB_LF, UNICODE_LB_NL, UNICODE_LB_SP, UNICODE_LB_ZW))
            *absorbed = true;
        else
            b = *bp = UNICODE_LB_AL;
    }

    /* LB4, LB5: mandatory breaks */
    if (a == UNICODE_LB_BK)
        return NGLI_LINE_BREAK_MANDATORY;
    if (a == UNICODE_LB_CR)
        return b == UNICODE_LB_LF ? NGLI_LINE_BREAK_PROHIBITED : NGLI_LINE_BREAK_MANDATORY;
    if (a == UNICODE_LB_LF || a == UNICODE_LB_NL)
        return NGLI_LINE_BREAK_MANDATORY;

    /* LB6, LB7 */
    if (IS(b, UNICODE_LB_BK, UNICODE_LB_CR, UNICODE_LB_LF, UNICODE_LB_NL, UNICODE_LB_SP, UNICODE_LB_ZW))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB8: ZW SP* ÷ */
    if (s->zw_before_sp)
        return NGLI_LINE_BREAK_ALLOWED;

    /* LB8a: ZWJ × */
    if (s->after_zwj)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB9 */
    if (*absorbed)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB11 */
    if (a == UNICODE_LB_WJ || b == UNICODE_LB_WJ)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB12, LB12a */
    if (a == UNICODE_LB_GL)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (b == UNICODE_LB_GL && !IS(a, UNICODE_LB_SP, UNICODE_LB_BA, UNICODE_LB_HY))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB13 */
    if (IS(b, UNICODE_LB_CL, UNICODE_LB_CP, UNICODE_LB_EX, UNICODE_LB_IS, UNICODE_LB_SY))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB14 to LB17: the class before the spaces, a itself without spaces */
    if (s->before_sp == UNICODE_LB_OP)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (s->before_sp == UNICODE_LB_QU && b == UNICODE_LB_OP)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (IS(s->before_sp, UNICODE_LB_CL, UNICODE_LB_CP) && b == UNICODE_LB_NS)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (s->before_sp == UNICODE_LB_B2 && b == UNICODE_LB_B2)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB18 */
    if (a == UNICODE_LB_SP)
        return NGLI_LINE_BREAK_ALLOWED;

    /* LB19, LB20 */
    if (a == UNICODE_LB_QU || b == UNICODE_LB_QU)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (a == UNICODE_LB_CB || b == UNICODE_LB_CB)
        return NGLI_LINE_BREAK_ALLOWED;

    /* LB21, LB21a, LB21b */
    if (IS(b, UNICODE_LB_BA, UNICODE_LB_HY, UNICODE_LB_NS) || a == UNICODE_LB_BB)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (IS(a, UNICODE_LB_HY, UNICODE_LB_BA) && s->before_a == UNICODE_LB_HL)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (a == UNICODE_LB_SY && b == UNICODE_LB_HL)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB22 */
    if (b == UNICODE_LB_IN)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB23, LB23a, LB24 */
    if ((IS(a, UNICODE_LB_AL, UNICODE_LB_HL) && b == UNICODE_LB_NU) ||
        (a == UNICODE_LB_NU && IS(b, UNICODE_LB_AL, UNICODE_LB_HL)))
        return NGLI_LINE_BREAK_PROHIBITED;
    if ((a == UNICODE_LB_PR && IS(b, UNICODE_LB_ID, UNICODE_LB_EB, UNICODE_LB_EM)) ||
        (IS(a, UNICODE_LB_ID, UNICODE_LB_EB, UNICODE_LB_EM) && b == UNICODE_LB_PO))
        return NGLI_LINE_BREAK_PROHIBITED;
    if ((IS(a, UNICODE_LB_PR, UNICODE_LB_PO) && IS(b, UNICODE_LB_AL, UNICODE_LB_HL)) ||
        (IS(a, UNICODE_LB_AL, UNICODE_LB_HL) && IS(b, UNICODE_LB_PR, UNICODE_LB_PO)))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB25, regular expression form: (PR | PO)? (OP | HY)? NU (NU | SY | IS)* (CL | CP)? (PR | PO)? */
    if (IS(a, UNICODE_LB_PR, UNICODE_LB_PO) &&
        (b == UNICODE_LB_NU || (IS(b, UNICODE_LB_OP, UNICODE_LB_HY) && next_class(cps, count, i) == UNICODE_LB_NU)))
        return NGLI_LINE_BREAK_PROHIBITED;
    if (IS(a, UNICODE_LB_OP, UNICODE_LB_HY) && b == UNICODE_LB_NU)
        return NGLI_LINE_BREAK_PROHIBITED;
    if (s->num == NUM_IN && IS(b, UNICODE_LB_NU, UNICODE_LB_SY, UNICODE_LB_IS, UNICODE_LB_CL, UNICODE_LB_CP))
        return NGLI_LINE_BREAK_PROHIBITED;
    if (s->num != NUM_NONE && IS(b, UNICODE_LB_PO, UNICODE_LB_PR))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB26, LB27: Korean syllables */
    if ((a == UNICODE_LB_JL && IS(b, UNICODE_LB_JL, UNICODE_LB_JV, UNICODE_LB_H2, UNICODE_LB_H3)) ||
        (IS(a, UNICODE_LB_JV, UNICODE_LB_H2) && IS(b, UNICODE_LB_JV, UNICODE_LB_JT)) ||
        (IS(a, UNICODE_LB_JT, UNICODE_LB_H3) && b == UNICODE_LB_JT))
        return NGLI_LINE_BREAK_PROHIBITED;
    if ((IS(a, UNICODE_LB_JL, UNICODE_LB_JV, UNICODE_LB_JT, UNICODE_LB_H2, UNICODE_LB_H3) && b == UNICODE_LB_PO) ||
        (a == UNICODE_LB_PR && IS(b, UNICODE_LB_JL, UNICODE_LB_JV, UNICODE_LB_JT, UNICODE_LB_H2, UNICODE_LB_H3)))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB28, LB29 */
    if (IS(a, UNICODE_LB_AL, UNICODE_LB_HL) && IS(b, UNICODE_LB_AL, UNICODE_LB_HL))
        return NGLI_LINE_BREAK_PROHIBITED;
    if (a == UNICODE_LB_IS && IS(b, UNICODE_LB_AL, UNICODE_LB_HL))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB30: not with East Asian opening and closing punctuation */
    if (IS(a, UNICODE_LB_AL, UNICODE_LB_HL, UNICODE_LB_NU) && b == UNICODE_LB_OP &&
        !IN_RANGES(unicode_lb30_east_asian_ranges, b_cp))
        return NGLI_LINE_BREAK_PROHIBITED;
    if (a == UNICODE_LB_CP && IS(b, UNICODE_LB_AL, UNICODE_LB_HL, UNICODE_LB_NU) &&
        !IN_RANGES(unicode_lb30_east_asian_ranges, s->a_cp))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB30a: regional indicators pairs */
    if (a == UNICODE_LB_RI && b == UNICODE_LB_RI && s->nb_ri % 2 == 1)
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB30b: emoji modifiers */
    if (b == UNICODE_LB_EM && (a == UNICODE_LB_EB || IN_RANGES(unicode_lb30b_pictographic_ranges, s->a_cp)))
        return NGLI_LINE_BREAK_PROHIBITED;

    /* LB31 */
    return NGLI_LINE_BREAK_ALLOWED;
}

void ngli_unicode_get_line_breaks(const uint32_t *cps, size_t count, uint8_t *breaks)
{
    if (!count)
        return;

    /* LB2: no break at the start, the first code point starts the state */
    enum unicode_lb first = get_lb(cps[0]);
    if (first == UNICODE_LB_CM || first == UNICODE_LB_ZWJ)
        first = UNICODE_LB_AL; /* LB10 */
    struct lb_state s = {
        .a          = first,
        .a_cp       = cps[0],
        .before_a   = UNICODE_LB_AL,
        .before_sp  = first == UNICODE_LB_SP ? UNICODE_LB_AL : first,
        .zw_before_sp = first == UNICODE_LB_ZW,
        .after_zwj  = get_lb(cps[0]) == UNICODE_LB_ZWJ,
        .nb_ri      = first == UNICODE_LB_RI,
        .num        = first == UNICODE_LB_NU ? NUM_IN : NUM_NONE,
    };

    for (size_t i = 1; i < count; i++) {
        const enum unicode_lb actual = get_lb(cps[i]);
        enum unicode_lb b = actual;
        bool absorbed;
        breaks[i - 1] = (uint8_t)lb_pair(&s, &b, cps[i], cps, count, i, &absorbed);

        s.after_zwj = actual == UNICODE_LB_ZWJ;
        if (absorbed)
            continue;

        s.before_a = s.a;
        s.a = b;
        s.a_cp = cps[i];
        if (b != UNICODE_LB_SP) {
            s.before_sp = b;
            s.zw_before_sp = b == UNICODE_LB_ZW;
        }
        s.nb_ri = b == UNICODE_LB_RI ? s.nb_ri + 1 : 0;
        if (b == UNICODE_LB_NU)
            s.num = NUM_IN;
        else if (s.num == NUM_IN && IS(b, UNICODE_LB_SY, UNICODE_LB_IS))
            s.num = NUM_IN;
        else if (s.num == NUM_IN && IS(b, UNICODE_LB_CL, UNICODE_LB_CP))
            s.num = NUM_CLOSED;
        else
            s.num = NUM_NONE;
    }

    /* LB3: always break at the end */
    breaks[count - 1] = NGLI_LINE_BREAK_MANDATORY;
}

int ngli_unicode_is_emoji_presentation(const uint32_t *cps, size_t count)
{
    if (!count)
        return 0;
    int emoji = IN_RANGES(unicode_emoji_presentation_ranges, cps[0]) ||
                (cps[0] >= 0x1F1E6 && cps[0] <= 0x1F1FF); /* regional indicators: flags */
    for (size_t i = 0; i < count; i++) {
        const uint32_t cp = cps[i];
        if (cp == 0xFE0E)
            return 0;
        if (cp == 0xFE0F || cp == 0x20E3 || (cp >= 0x1F3FB && cp <= 0x1F3FF) ||
            (cp == 0x200D && IN_RANGES(unicode_extended_pictographic_ranges, cps[0])))
            emoji = 1;
    }
    return emoji;
}

void ngli_unicode_get_grapheme_breaks(const uint32_t *cps, size_t count, uint8_t *breaks)
{
    if (!count)
        return;

    enum unicode_gb prev = get_gb(cps[0]);
    /* GB11: an extended pictographic followed by Extend*, then ZWJ */
    bool pict_seq = IN_RANGES(unicode_extended_pictographic_ranges, cps[0]);
    bool pict_zwj = false;
    size_t nb_ri = prev == UNICODE_GB_REGIONAL_INDICATOR;

    for (size_t i = 1; i < count; i++) {
        const enum unicode_gb cur = get_gb(cps[i]);
        const bool pict = IN_RANGES(unicode_extended_pictographic_ranges, cps[i]);
        bool brk;

        if (prev == UNICODE_GB_CR && cur == UNICODE_GB_LF)
            brk = false; /* GB3 */
        else if (prev == UNICODE_GB_CONTROL || prev == UNICODE_GB_CR || prev == UNICODE_GB_LF)
            brk = true; /* GB4 */
        else if (cur == UNICODE_GB_CONTROL || cur == UNICODE_GB_CR || cur == UNICODE_GB_LF)
            brk = true; /* GB5 */
        else if (prev == UNICODE_GB_L &&
                 (cur == UNICODE_GB_L || cur == UNICODE_GB_V || cur == UNICODE_GB_LV || cur == UNICODE_GB_LVT))
            brk = false; /* GB6 */
        else if ((prev == UNICODE_GB_LV || prev == UNICODE_GB_V) && (cur == UNICODE_GB_V || cur == UNICODE_GB_T))
            brk = false; /* GB7 */
        else if ((prev == UNICODE_GB_LVT || prev == UNICODE_GB_T) && cur == UNICODE_GB_T)
            brk = false; /* GB8 */
        else if (cur == UNICODE_GB_EXTEND || cur == UNICODE_GB_ZWJ)
            brk = false; /* GB9 */
        else if (cur == UNICODE_GB_SPACINGMARK)
            brk = false; /* GB9a */
        else if (prev == UNICODE_GB_PREPEND)
            brk = false; /* GB9b */
        else if (pict_zwj && pict)
            brk = false; /* GB11 */
        else if (prev == UNICODE_GB_REGIONAL_INDICATOR && cur == UNICODE_GB_REGIONAL_INDICATOR && nb_ri % 2 == 1)
            brk = false; /* GB12, GB13 */
        else
            brk = true; /* GB999 */
        breaks[i - 1] = brk;

        pict_zwj = pict_seq && cur == UNICODE_GB_ZWJ;
        if (pict)
            pict_seq = true;
        else if (cur != UNICODE_GB_EXTEND)
            pict_seq = false;
        nb_ri = cur == UNICODE_GB_REGIONAL_INDICATOR ? nb_ri + 1 : 0;
        prev = cur;
    }
    breaks[count - 1] = 1;
}

size_t ngli_utf8_decode(const char *str, size_t len, uint32_t *dst, size_t *offsets)
{
    const uint8_t *s = (const uint8_t *)str;
    size_t n = 0, i = 0;
    while (i < len) {
        const size_t start = i;
        const uint8_t c = s[i++];
        uint32_t cp = 0xFFFD;
        size_t nb_cont = 0;
        uint32_t min = 0;
        if (c < 0x80) {
            cp = c;
        } else if (c >= 0xC2 && c <= 0xDF) {
            cp = c & 0x1F; nb_cont = 1; min = 0x80;
        } else if (c >= 0xE0 && c <= 0xEF) {
            cp = c & 0x0F; nb_cont = 2; min = 0x800;
        } else if (c >= 0xF0 && c <= 0xF4) {
            cp = c & 0x07; nb_cont = 3; min = 0x10000;
        }
        if (nb_cont) {
            size_t k;
            for (k = 0; k < nb_cont && i < len && (s[i] & 0xC0) == 0x80; k++)
                cp = cp << 6 | (s[i++] & 0x3F);
            /* Truncated, overlong, surrogate or out of range: one replacement */
            if (k < nb_cont || cp < min || (cp >= 0xD800 && cp <= 0xDFFF) || cp > 0x10FFFF)
                cp = 0xFFFD;
        }
        if (dst)
            dst[n] = cp;
        if (offsets)
            offsets[n] = start;
        n++;
    }
    return n;
}
