/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#include <stdio.h>

#include "aac.h"

int main(void)
{
    /* AAC LC stereo silence, with ID_END followed by two alignment bits */
    uint8_t silence[] = {0x21, 0x10, 0x00, 0x00, 0x00, 0x1c};
    for (unsigned padding = 0; padding < 4; padding++) {
        silence[sizeof(silence) - 1] = (uint8_t)(0x1c | padding);
        if (!nmdi_aac_has_end_marker(silence, sizeof(silence))) {
            fprintf(stderr, "AAC packet rejected with padding bits %u\n", padding);
            return -1;
        }
    }
    if (nmdi_aac_has_end_marker(silence, sizeof(silence) - 1)) {
        fprintf(stderr, "AAC packet accepted after removing its end marker\n");
        return -1;
    }

    static const struct {
        uint8_t data[2];
        size_t size;
        bool expected;
    } cases[] = {
        {{0x07},       1, true},  // no alignment bits
        {{0x0f},       1, true},  // one alignment bit
        {{0x1d},       1, true},  // two alignment bits
        {{0x39},       1, true},  // three alignment bits
        {{0x71},       1, true},  // four alignment bits
        {{0xe1},       1, true},  // five alignment bits
        {{0x01, 0xc1}, 2, true},  // six alignment bits, marker spans two bytes
        {{0x03, 0x81}, 2, true},  // seven alignment bits, marker spans two bytes
        {{0x00},       0, false}, // empty packet
        {{0x00},       1, false}, // zero-filled packet
        {{0x00, 0x00}, 2, false},
        {{0x07, 0x00}, 2, false}, // more than seven bits after the marker
        {{0x55, 0x55}, 2, false}, // nonzero packet without a marker
        {{0x80},       1, false}, // incomplete marker
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        if (nmdi_aac_has_end_marker(cases[i].data, cases[i].size) != cases[i].expected) {
            fprintf(stderr, "unexpected AAC end marker check for case %zu\n", i);
            return -1;
        }
    }
    return 0;
}
