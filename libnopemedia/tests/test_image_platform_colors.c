/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

/*
 * Colors of a HEIF or AVIF image decoded by the platform image decoder of
 * Android: the pixels keep the colors of the file (64, 127, 191), which the
 * color fields describe, and a JPEG of the image describes them with an ICC
 * profile unless they are sRGB.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <nopemedia/nopemedia.h>

static int parse(const char *name, int p3, int srgb, int unspecified)
{
    if (!strcmp(name, "p3"))
        return p3;
    if (!strcmp(name, "srgb"))
        return srgb;
    if (!strcmp(name, "unspecified"))
        return unspecified;
    return -1;
}

static int has_icc_profile(const struct nmd_image_data *jpeg)
{
    static const char marker[] = "ICC_PROFILE";
    for (size_t i = 0; i + sizeof(marker) <= jpeg->size; i++)
        if (!memcmp(jpeg->data + i, marker, sizeof(marker)))
            return 1;
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 4) {
        fprintf(stderr, "Usage: %s <image> <p3|srgb|unspecified primaries> <srgb|unspecified transfer>\n", argv[0]);
        return 1;
    }
    const char *filename = argv[1];
    const int primaries = parse(argv[2], NMD_COL_PRI_SMPTE432, NMD_COL_PRI_BT709, NMD_COL_PRI_UNSPECIFIED);
    const int trc = parse(argv[3], -1, NMD_COL_TRC_IEC61966_2_1, NMD_COL_TRC_UNSPECIFIED);
    if (primaries < 0 || trc < 0) {
        fprintf(stderr, "invalid expected colors\n");
        return 1;
    }

    uint8_t data[4 * 4 * 4];
    struct nmd_image image = {
        .data = data,
        .data_size = sizeof(data),
        .width = 4,
        .height = 4,
        .stride = 4 * 4,
        .pix_fmt = NMD_PIXFMT_RGBA,
        .alpha_mode = NMD_IMAGE_ALPHA_STRAIGHT,
    };
    int ret = nmd_image_decode(filename, &image, NMD_IMAGE_FILTER_AREA);
    if (ret < 0) {
        fprintf(stderr, "%s: decode failed: %d\n", filename, ret);
        return 1;
    }
    if (image.color_primaries != primaries || image.color_trc != trc) {
        fprintf(stderr, "%s: primaries %d and transfer %d, expected %d and %d\n",
                filename, image.color_primaries, image.color_trc, primaries, trc);
        return 1;
    }

    /* Lossy 4:2:0 coding of a flat color */
    const uint8_t expected[] = {64, 127, 191, 255};
    for (size_t i = 0; i < sizeof(data); i += sizeof(expected)) {
        for (size_t c = 0; c < sizeof(expected); c++) {
            if (abs(data[i + c] - expected[c]) > 3) {
                fprintf(stderr, "%s: channel %zu is %d, expected %d: the colors were converted\n",
                        filename, c, data[i + c], expected[c]);
                return 1;
            }
        }
    }

    struct nmd_image_data *jpeg = NULL;
    ret = nmd_image_resize(filename, 4, 4, NMD_IMAGE_FILTER_AREA, NMD_IMAGE_FORMAT_JPEG, &jpeg);
    if (ret < 0) {
        fprintf(stderr, "%s: resize failed: %d\n", filename, ret);
        return 1;
    }
    const int icc = has_icc_profile(jpeg);
    nmd_image_data_freep(&jpeg);
    const int srgb = primaries == NMD_COL_PRI_BT709 && trc == NMD_COL_TRC_IEC61966_2_1;
    if (icc == srgb) {
        fprintf(stderr, "%s: the JPEG %s an ICC profile\n", filename, icc ? "has" : "lacks");
        return 1;
    }
    return 0;
}
