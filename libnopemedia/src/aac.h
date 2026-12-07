/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#ifndef NOPE_MEDIA_AAC_H
#define NOPE_MEDIA_AAC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <libavutil/intreadwrite.h>

/*
 * A raw_data_block() ends with ID_END (0b111) followed by up to seven alignment bits.
 * Those bits can have any value. Look for a possible marker in the last ten bits;
 * this does not validate the rest of the access unit.
 */
static inline bool nmdi_aac_has_end_marker(const uint8_t *data, size_t size)
{
    if (!size)
        return false;
    const uint32_t bits = size > 1 ? AV_RB16(data + size - 2) : data[0];
    for (uint32_t padding = 0; padding < 8; padding++) {
        if ((bits >> padding & 7) == 7)
            return true;
    }
    return false;
}

#endif
