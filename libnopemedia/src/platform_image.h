/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#ifndef PLATFORM_IMAGE_H
#define PLATFORM_IMAGE_H

#include <stddef.h>
#include <stdint.h>

#include <libavutil/frame.h>

struct media_info;
struct nmdi_opts;

/*
 * Read, decode and filter a HEIF or AVIF file with the platform decoder.
 * Report the oriented dimensions before filtering. Return AVERROR(ENOSYS)
 * when the input should be handled by the demuxer; decoding errors must not
 * fall back to FFmpeg.
 */
int nmdi_platform_image_decode_file(void *log_ctx, const char *filename, const struct nmdi_opts *o,
                                   AVFrame **framep, struct media_info *info);

int nmdi_platform_image_is_available(void);

/*
 * Decode an encoded buffer to an RGBA image with orientation applied and
 * straight alpha.
 * ImageIO converts to sRGB. Android preserves the color tags and ICC profile.
 * Return AVERROR(ENOSYS) for unsupported images.
 */
int nmdi_platform_image_decode_buffer(void *log_ctx, const uint8_t *data, size_t size, AVFrame **framep);

#endif
