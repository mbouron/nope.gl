#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <nopemedia/nopemedia.h>

/* The source alternates opaque red and transparent blue columns in an 8x4 PNG. */
static int check_decode(const char *filename, int width, int height,
                        enum nmd_pixel_format format, enum nmd_image_alpha_mode alpha)
{
    uint8_t data[4 * (8 * 4 + 4)];
    memset(data, 0xcc, sizeof(data));
    struct nmd_image image = {
        .data = data,
        .data_size = sizeof(data),
        .width = width,
        .height = height,
        .stride = width * 4 + 4,
        .pix_fmt = format,
        .alpha_mode = alpha,
    };
    int ret = nmd_image_decode(filename, &image, NMD_IMAGE_FILTER_AREA);
    if (ret < 0) {
        fprintf(stderr, "decode failed: %d\n", ret);
        return -1;
    }

    const int resizing = width != 8 || height != 4;
    const int tolerance = resizing ? 1 : 0;
    for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) {
            int r, b, a;
            if (resizing) {
                r = alpha == NMD_IMAGE_ALPHA_STRAIGHT ? 255 : 128;
                b = alpha == NMD_IMAGE_ALPHA_OPAQUE ? 127 : 0;
                a = alpha == NMD_IMAGE_ALPHA_OPAQUE ? 255 : 128;
            } else {
                r = x % 2 ? 0 : 255;
                b = x % 2 && alpha != NMD_IMAGE_ALPHA_PREMULTIPLIED ? 255 : 0;
                a = alpha == NMD_IMAGE_ALPHA_OPAQUE || !(x % 2) ? 255 : 0;
            }
            const int expected[] = {
                format == NMD_PIXFMT_BGRA ? b : r, 0,
                format == NMD_PIXFMT_BGRA ? r : b, a,
            };
            const uint8_t *pixel = data + y * image.stride + x * 4;
            for (int c = 0; c < 4; c++) {
                if (abs(pixel[c] - expected[c]) > tolerance) {
                    fprintf(stderr, "%dx%d format=%d alpha=%d pixel=(%d,%d) channel=%d: got %d, expected %d\n",
                            width, height, format, (int)alpha, x, y, c, pixel[c], expected[c]);
                    return -1;
                }
            }
        }
    }
    return 0;
}

static int check_color_decode(const char *filename, int primaries, int trc, int tolerance)
{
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
        return -1;
    }
    if (image.color_primaries != primaries || image.color_trc != trc) {
        fprintf(stderr, "%s: decode did not identify the color space\n", filename);
        return -1;
    }
    if (primaries == NMD_COL_PRI_SMPTE432) {
        struct nmd_image_data *jpeg = NULL;
        if (nmd_image_encode(&image, NMD_IMAGE_FORMAT_JPEG, &jpeg) < 0)
            return -1;
        static const char marker[] = "ICC_PROFILE";
        int found = 0;
        for (size_t i = 0; i + sizeof(marker) <= jpeg->size; i++) {
            if (!memcmp(jpeg->data + i, marker, sizeof(marker))) {
                found = 1;
                break;
            }
        }
        nmd_image_data_freep(&jpeg);
        if (!found) {
            fprintf(stderr, "%s: missing Display P3 profile in JPEG\n", filename);
            return -1;
        }
    }
    const uint8_t expected[] = {64, 127, 191, 255};
    for (size_t i = 0; i < sizeof(data); i += sizeof(expected)) {
        for (size_t c = 0; c < sizeof(expected); c++) {
            if (abs(data[i + c] - expected[c]) > tolerance) {
                fprintf(stderr, "%s: decode changed the colors\n", filename);
                return -1;
            }
        }
    }
    return 0;
}

int main(int argc, char **argv)
{
    if (argc != 7) {
        fprintf(stderr, "Usage: %s <alpha.png> <p3.png> <srgb.jpg> <adobergb.png> <gamma17.png> <invalid_icc.png>\n", argv[0]);
        return 1;
    }
    const enum nmd_pixel_format formats[] = {NMD_PIXFMT_RGBA, NMD_PIXFMT_BGRA};
    const enum nmd_image_alpha_mode modes[] = {
        NMD_IMAGE_ALPHA_STRAIGHT, NMD_IMAGE_ALPHA_PREMULTIPLIED, NMD_IMAGE_ALPHA_OPAQUE,
    };
    for (size_t f = 0; f < sizeof(formats) / sizeof(*formats); f++) {
        for (size_t a = 0; a < sizeof(modes) / sizeof(*modes); a++) {
            if (check_decode(argv[1], 2, 2, formats[f], modes[a]) < 0 ||
                check_decode(argv[1], 8, 4, formats[f], modes[a]) < 0)
                return 1;
        }
    }

    /* Bitmap.compress() wrote these Display P3 and sRGB profiles without chad tags. */
    int ret = check_color_decode(argv[2], NMD_COL_PRI_SMPTE432, NMD_COL_TRC_IEC61966_2_1, 0);
    if (ret < 0)
        return 1;
    ret = check_color_decode(argv[3], NMD_COL_PRI_BT709, NMD_COL_TRC_IEC61966_2_1, 2);
    if (ret < 0)
        return 1;

    /* Unsupported primaries, an unknown transfer curve, and an invalid ICC profile. */
    for (int i = 4; i < argc; i++) {
        ret = check_color_decode(argv[i], NMD_COL_PRI_UNSPECIFIED, NMD_COL_TRC_UNSPECIFIED, 0);
        if (ret < 0)
            return 1;
    }
    return 0;
}
