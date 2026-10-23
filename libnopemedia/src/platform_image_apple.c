/*
 * Copyright 2026 Matthieu Bouron <matthieu.bouron@gmail.com>
 *
 * SPDX-License-Identifier: Apache-2.0 OR LGPL-2.1-or-later
 *
 * This file is available under the terms of either the Apache License,
 * Version 2.0, or the GNU Lesser General Public License, version 2.1 or (at
 * your option) any later version, at your option.
 */

#include <errno.h>
#include <limits.h>
#include <stdbool.h>

#include <Accelerate/Accelerate.h>
#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <ImageIO/ImageIO.h>
#include <libavutil/error.h>
#include <libavutil/macros.h>

#include "log.h"
#include "platform_image.h"

struct image_ctx {
    void *log_ctx;
    CGImageSourceRef src;
    size_t index;
};

int nmdi_platform_image_is_available(void)
{
    return 1;
}

static int get_int_property(CFDictionaryRef props, CFStringRef key, int default_value)
{
    CFNumberRef number = CFDictionaryGetValue(props, key);
    int value;
    if (!number || CFGetTypeID(number) != CFNumberGetTypeID() ||
        !CFNumberGetValue(number, kCFNumberIntType, &value))
        return default_value;
    return value;
}

/* Image dimensions with orientation applied */
static int get_oriented_size(struct image_ctx *s, int *width, int *height)
{
    CFDictionaryRef props = CGImageSourceCopyPropertiesAtIndex(s->src, s->index, NULL);
    if (!props)
        return AVERROR(ENOSYS);
    const int w = get_int_property(props, kCGImagePropertyPixelWidth, 0);
    const int h = get_int_property(props, kCGImagePropertyPixelHeight, 0);
    const int orientation = get_int_property(props, kCGImagePropertyOrientation, 1);
    CFRelease(props);
    if (w <= 0 || h <= 0)
        return AVERROR(ENOSYS);
    const bool swap = orientation >= 5 && orientation <= 8;
    *width = swap ? h : w;
    *height = swap ? w : h;
    return 0;
}

/* The image with its orientation applied: a thumbnail of the full size */
static CGImageRef create_oriented_image(struct image_ctx *s, int width, int height)
{
    const int max_size = FFMAX(width, height);
    CFNumberRef max_size_number = CFNumberCreate(NULL, kCFNumberIntType, &max_size);
    if (!max_size_number)
        return NULL;
    const void *keys[] = {
        kCGImageSourceCreateThumbnailFromImageAlways,
        kCGImageSourceCreateThumbnailWithTransform,
        kCGImageSourceShouldCacheImmediately,
        kCGImageSourceThumbnailMaxPixelSize,
    };
    const void *values[] = {kCFBooleanTrue, kCFBooleanTrue, kCFBooleanTrue, max_size_number};
    CFDictionaryRef options = CFDictionaryCreate(NULL, keys, values, FF_ARRAY_ELEMS(keys),
                                                 &kCFTypeDictionaryKeyCallBacks,
                                                 &kCFTypeDictionaryValueCallBacks);
    CFRelease(max_size_number);
    if (!options)
        return NULL;
    CGImageRef image = CGImageSourceCreateThumbnailAtIndex(s->src, s->index, options);
    CFRelease(options);
    return image;
}

static int read_pixels(struct image_ctx *s, CGImageRef image, AVFrame **framep)
{
    const size_t width = CGImageGetWidth(image);
    const size_t height = CGImageGetHeight(image);
    if (width > INT_MAX || height > INT_MAX)
        return AVERROR(ENOSYS);

    /* ImageIO may return a thumbnail without backing pixels for an unsupported grid. */
    CFDataRef data = CGDataProviderCopyData(CGImageGetDataProvider(image));
    if (!data)
        return AVERROR(ENOSYS);
    const size_t size = (size_t)CFDataGetLength(data);
    CFRelease(data);
    if (!height || size / height < CGImageGetBytesPerRow(image))
        return AVERROR_INVALIDDATA;

    AVFrame *frame = av_frame_alloc();
    if (!frame)
        return AVERROR(ENOMEM);
    frame->format = AV_PIX_FMT_RGBA;
    frame->width = (int)width;
    frame->height = (int)height;
    int ret = av_frame_get_buffer(frame, 0);
    if (ret < 0) {
        av_frame_free(&frame);
        return ret;
    }

    CGColorSpaceRef colorspace = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
    if (!colorspace) {
        av_frame_free(&frame);
        return AVERROR(ENOMEM);
    }
    vImage_CGImageFormat format = {
        .bitsPerComponent = 8,
        .bitsPerPixel = 32,
        .colorSpace = colorspace,
        .bitmapInfo = kCGImageAlphaLast | kCGBitmapByteOrder32Big,
    };
    vImage_Buffer buffer = {
        .data     = frame->data[0],
        .width    = width,
        .height   = height,
        .rowBytes = (size_t)frame->linesize[0],
    };
    const vImage_Error err = vImageBuffer_InitWithCGImage(&buffer, &format, NULL, image, kvImageNoAllocate);
    CGColorSpaceRelease(colorspace);
    if (err != kvImageNoError) {
        LOG(s, ERROR, "unable to read the image pixels: %ld", (long)err);
        av_frame_free(&frame);
        return AVERROR_EXTERNAL;
    }

    frame->colorspace = AVCOL_SPC_RGB;
    frame->color_range = AVCOL_RANGE_JPEG;
    frame->color_primaries = AVCOL_PRI_BT709;
    frame->color_trc = AVCOL_TRC_IEC61966_2_1;
    frame->pts = 0;
    *framep = frame;
    return 0;
}

static int decode(struct image_ctx *s, AVFrame **framep)
{
    if (!CGImageSourceGetCount(s->src)) {
        LOG(s, INFO, "the image is not supported by the image decoder");
        return AVERROR(ENOSYS);
    }
    s->index = CGImageSourceGetPrimaryImageIndex(s->src);

    int width, height;
    int ret = get_oriented_size(s, &width, &height);
    if (ret < 0)
        return ret;

    CGImageRef image = create_oriented_image(s, width, height);
    if (!image) {
        LOG(s, ERROR, "unable to decode the image");
        return AVERROR_INVALIDDATA;
    }
    ret = read_pixels(s, image, framep);
    CGImageRelease(image);
    return ret;
}

int nmdi_platform_image_decode_buffer(void *log_ctx, const uint8_t *data, size_t size, AVFrame **framep)
{
    struct image_ctx s = {.log_ctx = log_ctx};

    if (size > LONG_MAX)
        return AVERROR(ENOSYS);
    CFDataRef cfdata = CFDataCreateWithBytesNoCopy(NULL, data, (CFIndex)size, kCFAllocatorNull);
    if (!cfdata)
        return AVERROR(ENOMEM);
    s.src = CGImageSourceCreateWithData(cfdata, NULL);
    CFRelease(cfdata);
    int ret = AVERROR(ENOSYS);
    if (s.src) {
        ret = decode(&s, framep);
        CFRelease(s.src);
    }
    return ret;
}
