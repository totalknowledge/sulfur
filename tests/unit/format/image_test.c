#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/image.h>
#include "format/image/image_internal.h"

#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>

#include <lcms2.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

typedef struct buffer {
    uint8_t bytes[8192];
    size_t length;
} buffer;

static void put_be32(uint8_t *destination, uint32_t value)
{
    for (size_t i = 0U; i < 4U; ++i) {
        destination[i] = (uint8_t)(value >> (24U - 8U * i));
    }
}

static void chunk(buffer *png, const char *type, const uint8_t *payload, size_t size)
{
    uint8_t *destination = png->bytes + png->length;
    assert_true(size + 12U <= sizeof(png->bytes) - png->length);
    put_be32(destination, (uint32_t)size);
    memcpy(destination + 4U, type, 4U);
    if (size != 0U) {
        memcpy(destination + 8U, payload, size);
    }
    uint32_t crc = UINT32_MAX;
    for (size_t i = 4U; i < size + 8U; ++i) {
        crc ^= destination[i];
        for (unsigned bit = 0U; bit < 8U; ++bit) {
            crc = (crc >> 1U) ^ ((crc & 1U) != 0U ? UINT32_C(0xedb88320) : 0U);
        }
    }
    put_be32(destination + size + 8U, ~crc);
    png->length += size + 12U;
}

static buffer header(uint32_t width, uint32_t height, uint8_t color, uint8_t depth, bool interlaced)
{
    buffer png = {.bytes = {137, 'P', 'N', 'G', 13, 10, 26, 10}, .length = 8U};
    uint8_t ihdr[13] = {0};
    put_be32(ihdr, width);
    put_be32(ihdr + 4U, height);
    ihdr[8] = depth;
    ihdr[9] = color;
    ihdr[12] = interlaced;
    chunk(&png, "IHDR", ihdr, sizeof(ihdr));
    return png;
}

static buffer stored(const uint8_t *raw, size_t size)
{
    buffer zlib = {.bytes = {0x78, 0x01, 0x01}, .length = size + 11U};
    assert_true(zlib.length <= sizeof(zlib.bytes));
    zlib.bytes[3] = (uint8_t)size;
    zlib.bytes[4] = (uint8_t)(size >> 8U);
    zlib.bytes[5] = (uint8_t)~zlib.bytes[3];
    zlib.bytes[6] = (uint8_t)~zlib.bytes[4];
    memcpy(zlib.bytes + 7, raw, size);
    uint32_t sum = 1U, total = 0U;
    for (size_t i = 0U; i < size; ++i) {
        sum += raw[i];
        total += sum;
    }
    put_be32(zlib.bytes + 7U + size, (total % 65521U) << 16U | (sum % 65521U));
    return zlib;
}

static void finish(buffer *png, const uint8_t *data, size_t size)
{
    const buffer zlib = stored(data, size);
    chunk(png, "IDAT", zlib.bytes, 3U);
    chunk(png, "IDAT", zlib.bytes + 3U, zlib.length - 3U);
    chunk(png, "IEND", NULL, 0U);
}

static void verify_image(const buffer *png, const uint8_t *expected, size_t bytes, uint8_t depth, bool interlaced)
{
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(png->bytes, png->length, 0U, 0U, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_information info;
    sulfur_image_png_information original;
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_png_information(image, &original), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.byte_count, bytes);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA8);
    assert_int_equal(info.alpha_mode, SULFUR_IMAGE_ALPHA_STRAIGHT);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_int_equal(original.bit_depth, depth);
    assert_int_equal(original.interlaced, interlaced);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, expected, bytes);
    sulfur_image_destroy(image);
}

static void test_sample_formats(void **state)
{
    (void)state;
    const uint8_t depths[] = {1, 2, 4, 8, 16};
    const uint8_t types[] = {0, 2, 3, 4, 6};
    const uint8_t palette[] = {25, 50, 75, 200, 125, 100};
    for (size_t t = 0U; t < sizeof(types); ++t) {
        const uint8_t type = types[t];
        for (size_t d = 0U; d < sizeof(depths); ++d) {
            const uint8_t depth = depths[d];
            if ((type == 3U && depth == 16U) || (type != 3U && type != 0U && depth < 8U)) {
                continue;
            }
            const uint16_t high = (uint16_t)((UINT32_C(1) << depth) - 1U);
            const uint16_t middle = (uint16_t)((high + 1U) / 2U);
            const uint16_t samples[2][4] = {{0, middle, high, high}, {high, 0, middle, middle}};
            const size_t channels = type == 2U ? 3U : type == 4U ? 2U : type == 6U ? 4U : 1U;
            uint8_t row[17] = {0}, expected[8];
            buffer png = header(2, 1, type, depth, false);
            if (type == 3U) {
                const uint8_t alpha[] = {0, 103};
                chunk(&png, "PLTE", palette, sizeof(palette));
                chunk(&png, "tRNS", alpha, sizeof(alpha));
            }
            for (size_t x = 0U; x < 2U; ++x) {
                for (size_t channel = 0U; channel < channels; ++channel) {
                    size_t index = x * channels + channel;
                    uint16_t value = type == 3U ? (uint16_t)x : samples[x][channel];
                    if (depth == 16U) {
                        row[1U + 2U * index] = (uint8_t)(value >> 8U);
                        row[2U + 2U * index] = (uint8_t)value;
                    } else {
                        const size_t bit = index * depth;
                        row[1U + bit / 8U] |= (uint8_t)(value << (8U - depth - bit % 8U));
                    }
                }
                if (type == 3U) {
                    memcpy(expected + 4U * x, palette + 3U * x, 3U);
                    expected[4U * x + 3U] = x == 0U ? 0U : 103U;
                    continue;
                }
                const uint8_t middle_byte = depth == 1U ? 255U : depth == 2U ? 170U : depth == 4U ? 136U : 128U;
                const uint8_t first = x == 0U ? 0U : 255U;
                for (size_t channel = 0U; channel < 3U; ++channel) {
                    expected[4U * x + channel] = channels < 3U || channel == 0U ? first :
                        channel == 1U ? (x == 0U ? middle_byte : 0U) : (x == 0U ? 255U : middle_byte);
                }
                expected[4U * x + 3U] = type == 4U ? (x == 0U ? middle_byte : 0U) :
                    type == 6U && x != 0U ? middle_byte : 255U;
            }
            finish(&png, row, 1U + (2U * channels * depth + 7U) / 8U);
            verify_image(&png, expected, sizeof(expected), depth, false);
        }
    }
    buffer gray = header(2, 1, 0, 16, false);
    chunk(&gray, "tRNS", (const uint8_t[]){0x12, 0x34}, 2);
    finish(&gray, (const uint8_t[]){0, 0x12, 0x34, 0x12, 0x35}, 5);
    verify_image(&gray, (const uint8_t[]){18,18,18,0, 18,18,18,255}, 8, 16, false);
    buffer rgb = header(2, 1, 2, 8, false);
    chunk(&rgb, "tRNS", (const uint8_t[]){0, 10, 0, 20, 0, 30}, 6);
    finish(&rgb, (const uint8_t[]){0, 10,20,30, 10,20,31}, 7);
    verify_image(&rgb, (const uint8_t[]){10,20,30,0, 10,20,31,255}, 8, 8, false);
}

static void test_interlace_and_filters(void **state)
{
    (void)state;
    const uint8_t raw[] = {0, 1, 0, 5, 0, 21,25, 0, 3, 0, 23, 0, 11,13,15,
        0, 2,4, 0, 12,14, 0, 22,24, 0, 6,7,8,9,10, 0, 16,17,18,19,20};
    uint8_t expected[5U * 5U * 4U];
    for (size_t i = 0U; i < 25U; ++i) {
        memcpy(expected + i * 4U, (const uint8_t[]){(uint8_t)(i + 1U), (uint8_t)(i + 1U), (uint8_t)(i + 1U), 255U}, 4U);
    }
    buffer png = header(5, 5, 0, 8, true);
    finish(&png, raw, sizeof(raw));
    verify_image(&png, expected, sizeof(expected), 8, true);
    png = header(1, 1, 3, 1, true);
    chunk(&png, "PLTE", (const uint8_t[]){0,0,0, 162,117,208}, 6);
    finish(&png, (const uint8_t[]){0, 128}, 2);
    verify_image(&png, (const uint8_t[]){162,117,208,255}, 4, 1, true);

    png = header(3, 5, 0, 8, false);
    const uint8_t filtered[] = {0, 10,15,20, 1, 21,5,5, 2, 11,11,11, 3, 27,8,8, 4, 11,5,5};
    for (size_t i = 0U; i < 15U; ++i) {
        const uint8_t value = (uint8_t)(10U + 11U * (i / 3U) + 5U * (i % 3U));
        memcpy(expected + i * 4U, (const uint8_t[]){value, value, value, 255}, 4U);
    }
    finish(&png, filtered, sizeof(filtered));
    verify_image(&png, expected, 15U * 4U, 8, false);
}

static void test_huffman_blocks(void **state)
{
    (void)state;
    const uint8_t fixed[] = {120,1,99,96,80,108,113,114,106,81,4,81,12,201,75,157,20,157,150,38,131,40,134,
        165,138,199,142,41,46,109,1,81,12,199,146,157,146,143,181,180,128,40,0,121,10,18,46};
    const uint8_t dynamic[] = {120,218,21,197,193,16,0,0,16,2,192,84,82,73,37,149,84,82,57,174,155,246,179,
        0,35,133,11,174,168,122,161,188,99,179,112,150,47,89,15,121,10,18,46};
    uint8_t pixels[11U * 4U * 4U];
    for (size_t y = 0U; y < 4U; ++y) {
        for (size_t x = 0U; x < 11U; ++x) {
            const uint8_t expected = (uint8_t)(((x * x + y * y * 3U + x * y) % 7U) * 33U);
            memcpy(pixels + (y * 11U + x) * 4U, (const uint8_t[]){expected, expected, expected, 255U}, 4);
        }
    }
    for (size_t i = 0U; i < 2U; ++i) {
        buffer png = header(11, 4, 0, 8, false);
        const uint8_t *compressed = i == 0U ? fixed : dynamic;
        const size_t length = i == 0U ? sizeof(fixed) : sizeof(dynamic);
        chunk(&png, "IDAT", compressed, 3U);
        chunk(&png, "IDAT", compressed + 3U, length - 3U);
        chunk(&png, "IEND", NULL, 0U);
        verify_image(&png, pixels, sizeof(pixels), 8, false);
    }
}

static void test_color_metadata(void **state)
{
    (void)state;
    uint8_t gamma[4];
    put_be32(gamma, 100000U);
    const uint8_t row[] = {0, 128,128,128,127};
    buffer png = header(1, 1, 6, 8, false);
    chunk(&png, "gAMA", gamma, sizeof(gamma));
    finish(&png, row, sizeof(row));
    verify_image(&png, (const uint8_t[]){188,188,188,127}, 4, 8, false);
    sulfur_image *image = NULL;
    sulfur_image_information info;
    sulfur_image_limits limits = {.retain_png_samples = true, .max_decoded_bytes = 7U};
    assert_int_equal(sulfur_image_decode_memory_with_limits(png.bytes, png.length, &limits, &image),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
    limits.max_decoded_bytes = 8U;
    assert_int_equal(sulfur_image_decode_memory_with_limits(png.bytes, png.length, &limits, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.has_separate_data);
    const uint8_t *samples, *pixels;
    assert_int_equal(sulfur_image_get_data_pixels(image, &samples), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(samples, row + 1U, 4U);
    assert_memory_equal(pixels, ((const uint8_t[]){188,188,188,127}), 4U);
    sulfur_image_destroy(image);
    png = header(1, 1, 6, 8, false);
    chunk(&png, "gAMA", gamma, sizeof(gamma));
    chunk(&png, "sRGB", (const uint8_t[]){0}, 1);
    finish(&png, row, sizeof(row));
    verify_image(&png, row + 1U, 4, 8, false);
    assert_int_equal(sulfur_image_decode_memory_with_limits(png.bytes, png.length, &limits, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_false(info.has_separate_data);
    assert_int_equal(sulfur_image_get_data_pixels(image, &samples), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(samples, pixels);
    sulfur_image_destroy(image);
    png = header(1, 1, 2, 8, false);
    const uint32_t primaries[] = {31270,32900, 30000,60000, 64000,33000, 15000,6000};
    uint8_t chroma[32];
    for (size_t i = 0U; i < 8U; ++i) {
        put_be32(chroma + 4U * i, primaries[i]);
    }
    chunk(&png, "cHRM", chroma, sizeof(chroma));
    finish(&png, (const uint8_t[]){0, 255,0,0}, 4);
    verify_image(&png, (const uint8_t[]){0,255,0,255}, 4, 8, false);
    png = header(1, 1, 6, 8, false);
    chunk(&png, "iCCP", (const uint8_t[]){'P', 0, 0, 0x78, 0x01, 0, 0, 0, 0}, 9U);
    finish(&png, row, sizeof(row));
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length, 0, 0, &image), SULFUR_STATUS_UNSUPPORTED);
    assert_null(image);
}

static void test_malformed_and_limits(void **state)
{
    (void)state;
    buffer png = header(2, 1, 0, 8, false);
    const uint8_t row[] = {0, 100, 30};
    finish(&png, row, sizeof(row));
    sulfur_image *image = NULL;
    const sulfur_image_limits limits[] = {{.max_source_bytes = png.length - 1U}, {.max_dimension = 1U},
        {.max_pixels = 1U}, {.max_decoded_bytes = 7U}, {.max_temporary_bytes = 16U}};
    for (size_t i = 0U; i < sizeof(limits) / sizeof(limits[0]); ++i) {
        assert_int_equal(sulfur_image_decode_memory_with_limits(png.bytes, png.length, &limits[i], &image),
            SULFUR_STATUS_INVALID_RANGE);
        assert_null(image);
    }
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length - 1U, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    png.bytes[png.length - 1U] ^= 1U;
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    png = header(2, 1, 0, 8, false);
    buffer zlib = stored(row, sizeof(row));
    zlib.bytes[zlib.length - 1U] ^= 1U;
    chunk(&png, "IDAT", zlib.bytes, zlib.length);
    chunk(&png, "IEND", NULL, 0U);
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    png = header(2, 1, 0, 8, false);
    chunk(&png, "ABCD", NULL, 0U);
    finish(&png, row, sizeof(row));
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length, 0, 0, &image), SULFUR_STATUS_UNSUPPORTED);
    png = header(1, 1, 3, 1, false);
    chunk(&png, "PLTE", (const uint8_t[]){0,0,0}, 3U);
    finish(&png, (const uint8_t[]){0,128}, 2U);
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    png = header(2, 1, 0, 8, false);
    finish(&png, (const uint8_t[]){5,100,30}, 3U);
    assert_int_equal(sulfur_image_decode_memory(png.bytes, png.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_file_and_uri(void **state)
{
    (void)state;
    buffer png = header(1, 1, 6, 8, false);
    finish(&png, (const uint8_t[]){0,20,30,40,80}, 5U);
    const char *directory = getenv("TEST_TMPDIR");
    assert_non_null(directory);
    char path[1024];
    const int length = snprintf(path, sizeof(path), "%s/image-XXXXXX", directory);
    assert_true(length > 0 && (size_t)length < sizeof(path));
    const int descriptor = mkstemp(path);
    assert_true(descriptor >= 0);
    assert_int_equal(write(descriptor, png.bytes, png.length), png.length);
    assert_int_equal(close(descriptor), 0);
    sulfur_image *from_file = NULL, *from_uri = NULL;
    assert_int_equal(sulfur_image_load_file(path, NULL, &from_file), SULFUR_STATUS_SUCCESS);
    assert_int_equal(unlink(path), 0);
    const char prefix[] = "data:application/octet-stream,";
    char uri[768];
    memcpy(uri, prefix, sizeof(prefix));
    for (size_t i = 0U; i < png.length; ++i) {
        (void)snprintf(uri + sizeof(prefix) - 1U + i * 3U, 4U, "%%%02X", (unsigned)png.bytes[i]);
    }
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(uri, NULL, &from_uri), SULFUR_STATUS_SUCCESS);
    const uint8_t *file_pixels, *uri_pixels;
    assert_int_equal(sulfur_image_get_pixels(from_file, &file_pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(from_uri, &uri_pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(file_pixels, ((const uint8_t[]){20,30,40,80}), 4U);
    assert_memory_equal(uri_pixels, file_pixels, 4U);
    sulfur_image_destroy(from_uri);
    sulfur_image_destroy(from_file);
}

static void test_hdr_rgbe(void **state)
{
    (void)state;
    const char header[] = "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n+Y 2 -X 8\n";
    uint8_t encoded[sizeof(header) - 1U + 24U];
    memcpy(encoded, header, sizeof(header) - 1U);
    const uint8_t rows[] = {2,2,0,8, 136,128, 136,64, 136,32, 136,132,
        2,2,0,8, 136,64, 136,32, 136,16, 136,130};
    memcpy(encoded + sizeof(header) - 1U, rows, sizeof(rows));
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(encoded, sizeof(encoded), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_information info;
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA32F);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_LINEAR);
    assert_int_equal(info.stride, 128U);
    const float *pixels;
    assert_int_equal(sulfur_image_get_pixels_rgba32f(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pixels[0], 64.5f / 64.f, .00001f);
    assert_float_equal(pixels[32], 128.5f / 16.f, .00001f);
    assert_float_equal(pixels[63], 1.f, .00001f);
    const uint8_t *ldr;
    assert_int_equal(sulfur_image_get_pixels(image, &ldr), SULFUR_STATUS_UNSUPPORTED);
    assert_null(ldr);
    bool inside = false;
    assert_int_equal(sulfur_image_alpha_hit_test(image, 3U, 1U, 254U, &inside), SULFUR_STATUS_SUCCESS);
    assert_true(inside);
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory(encoded, sizeof(encoded) - 1U, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    const sulfur_image_limits limits = {.max_decoded_bytes = 128U};
    assert_int_equal(sulfur_image_decode_memory_with_limits(encoded, sizeof(encoded), &limits, &image),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
}

static void test_raw_image(void **state)
{
    (void)state;
    uint8_t source[] = {1,2,3,4, 5,6,7,8, 99,99,99,99,
        9,10,11,12, 13,14,15,16};
    const uint8_t expected[] = {1,2,3,4, 5,6,7,8, 9,10,11,12, 13,14,15,16};
    const sulfur_image_information desc = {.width = 2, .height = 2, .stride = 12, .byte_count = sizeof(source),
        .pixel_format = SULFUR_IMAGE_RGBA8, .color_encoding = SULFUR_IMAGE_COLOR_LINEAR};
    sulfur_image *image;
    assert_int_equal(sulfur_image_create(&desc, source, NULL, &image), SULFUR_STATUS_SUCCESS);
    memset(source, 0, sizeof(source));
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, expected, sizeof(expected));
    sulfur_image_information info;
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.stride, 8);
    assert_int_equal(info.byte_count, 16);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_LINEAR);
    assert_int_equal(info.alpha_mode, SULFUR_IMAGE_ALPHA_STRAIGHT);
    bool hit;
    assert_int_equal(sulfur_image_alpha_hit_test(image, 1, 1, 15, &hit), SULFUR_STATUS_SUCCESS);
    assert_true(hit);
    sulfur_image_destroy(image);

    const float hdr[] = {4, .5f, .25f, .8f, -1, -1, -1, -1, .2f, .3f, 2, .1f};
    sulfur_image_information floats = {.width = 1, .height = 2, .stride = 8 * sizeof(float), .byte_count = sizeof(hdr),
        .pixel_format = SULFUR_IMAGE_RGBA32F, .color_encoding = SULFUR_IMAGE_COLOR_LINEAR};
    const float *fp;
    assert_int_equal(sulfur_image_create(&floats, hdr, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels_rgba32f(image, &fp), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(fp, hdr, 4 * sizeof(float));
    assert_memory_equal(fp + 4, hdr + 8, 4 * sizeof(float));
    sulfur_image *converted;
    assert_int_equal(sulfur_image_convert(image, SULFUR_IMAGE_RGBA8, SULFUR_IMAGE_COLOR_SRGB, &converted),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(converted, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pixels[0], 255);
    assert_int_equal(pixels[1], 188);
    assert_int_equal(pixels[2], 137);
    assert_int_equal(pixels[3], 204);
    sulfur_image *restored;
    assert_int_equal(sulfur_image_convert(converted, SULFUR_IMAGE_RGBA32F, SULFUR_IMAGE_COLOR_LINEAR, &restored),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels_rgba32f(restored, &fp), SULFUR_STATUS_SUCCESS);
    assert_float_equal(fp[1], .5f, .005f);
    assert_float_equal(fp[3], .8f, .005f);
    sulfur_image_destroy(restored);
    assert_int_equal(sulfur_image_convert(converted, SULFUR_IMAGE_RGBA32F, SULFUR_IMAGE_COLOR_SRGB, &restored),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(restored);
    assert_int_equal(sulfur_image_convert(converted, SULFUR_IMAGE_BC7, SULFUR_IMAGE_COLOR_LINEAR, &restored),
        SULFUR_STATUS_UNSUPPORTED);
    sulfur_image_destroy(converted);
    sulfur_image_destroy(image);
    sulfur_image_information wrong = desc;
    wrong.width = 0;
    assert_int_equal(sulfur_image_create(&wrong, source, NULL, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    wrong = desc;
    wrong.stride = 7;
    assert_int_equal(sulfur_image_create(&wrong, source, NULL, &image), SULFUR_STATUS_INVALID_RANGE);
    wrong = desc;
    wrong.byte_count -= 1;
    assert_int_equal(sulfur_image_create(&wrong, source, NULL, &image), SULFUR_STATUS_INVALID_RANGE);
    wrong = desc;
    wrong.stride = SIZE_MAX;
    assert_int_equal(sulfur_image_create(&wrong, source, NULL, &image), SULFUR_STATUS_INVALID_RANGE);
    const sulfur_image_limits dimensions = {.max_dimension = 1};
    assert_int_equal(sulfur_image_create(&desc, source, &dimensions, &image), SULFUR_STATUS_INVALID_RANGE);
    const sulfur_image_limits bytes = {.max_decoded_bytes = 31};
    assert_int_equal(sulfur_image_create(&floats, hdr, &bytes, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
}

static void test_raw_compressed_image(void **state)
{
    (void)state;
    uint8_t source[104];
    memset(source, 27, 48);
    memset(source + 48, 0, 8);
    memset(source + 56, 53, 48);
    sulfur_image_information info = {.width = 11, .height = 7, .stride = 56, .byte_count = sizeof(source),
        .pixel_format = SULFUR_IMAGE_ASTC_5X4, .color_encoding = SULFUR_IMAGE_COLOR_SRGB};
    sulfur_image *image;
    assert_int_equal(sulfur_image_create(&info, source, &(sulfur_image_limits){.max_decoded_bytes = 96}, &image),
        SULFUR_STATUS_SUCCESS);
    const void *blocks;
    sulfur_image_information stored;
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &stored, &blocks), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stored.width, 11);
    assert_int_equal(stored.height, 7);
    assert_int_equal(stored.stride, 48);
    assert_int_equal(stored.byte_count, 96);
    assert_memory_equal(blocks, source, 48);
    assert_memory_equal((const uint8_t *)blocks + 48, source + 56, 48);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_UNSUPPORTED);
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_create(&info, source, &(sulfur_image_limits){.max_decoded_bytes = 95}, &image),
        SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
    --info.byte_count;
    assert_int_equal(sulfur_image_create(&info, source, NULL, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
    info.pixel_format = SULFUR_IMAGE_BC4_UNORM;
    assert_int_equal(sulfur_image_create(&info, source, NULL, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
}

#ifdef __linux__
static unsigned fail_allocation;

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);

void *__wrap_malloc(size_t size)
{
    return fail_allocation != 0 && --fail_allocation == 0 ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size)
{
    return fail_allocation != 0 && --fail_allocation == 0 ? NULL : __real_calloc(count, size);
}

static void test_raw_image_allocation(void **state)
{
    (void)state;
    const uint8_t pixels[] = {1,2,3,4};
    const sulfur_image_information info = {.width = 1, .height = 1, .stride = 4, .byte_count = 4};
    for (unsigned fail = 1; fail <= 2; ++fail) {
        fail_allocation = fail;
        sulfur_image *image;
        const sulfur_status status = sulfur_image_create(&info, pixels, NULL, &image);
        fail_allocation = 0;
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(image);
    }
}
#endif

static void webp_write_size(uint8_t *destination, uint32_t size)
{
    for (unsigned i = 0; i < 4; ++i) {
        destination[i] = (uint8_t)(size >> (8U * i));
    }
}

static buffer webp_embed_linear_profile(const uint8_t *file, size_t size)
{
    assert_memory_equal(file + 12, "VP8X", 4);
    buffer encoded = {.length = 38};
    memcpy(encoded.bytes, file, 30);
    encoded.bytes[20] |= 0x20;
    memcpy(encoded.bytes + 30, "ICCP", 4);
    const cmsCIExyY white = {.x = .3127, .y = .3290, .Y = 1};
    const cmsCIExyYTRIPLE primaries = {
        .Red = {.x = .64, .y = .33, .Y = 1}, .Green = {.x = .30, .y = .60, .Y = 1},
        .Blue = {.x = .15, .y = .06, .Y = 1},
    };
    cmsToneCurve *linear = cmsBuildGamma(NULL, 1.0);
    assert_non_null(linear);
    cmsToneCurve *curves[] = {linear, linear, linear};
    cmsHPROFILE profile = cmsCreateRGBProfile(&white, &primaries, curves);
    assert_non_null(profile);
    cmsUInt32Number profile_size = 0;
    assert_true(cmsSaveProfileToMem(profile, NULL, &profile_size));
    assert_true(profile_size < sizeof(encoded.bytes) - encoded.length - (size - 30));
    assert_true(cmsSaveProfileToMem(profile, encoded.bytes + encoded.length, &profile_size));
    cmsCloseProfile(profile);
    cmsFreeToneCurve(linear);
    webp_write_size(encoded.bytes + 34, profile_size);
    encoded.length += profile_size + (profile_size & 1U);
    memcpy(encoded.bytes + encoded.length, file + 30, size - 30);
    encoded.length += size - 30;
    webp_write_size(encoded.bytes + 4, (uint32_t)encoded.length - 8U);
    return encoded;
}

static void test_webp(void **state)
{
    (void)state;
    const uint8_t lossless[] = {
        0x52,0x49,0x46,0x46,0x44,0,0,0,0x57,0x45,0x42,0x50,0x56,0x50,0x38,0x4c,
        0x38,0,0,0,0x2f,0x01,0x40,0,0x10,0x1f,0x40,0x20,0x40,0x11,0xfe,0x3f,
        0x71,0xc3,0x15,0x9b,0x84,0x02,0x88,0x42,0x1a,0xf9,0x63,0x65,0xd0,0x12,0x12,0x10,
        0xd5,0x20,0x2b,0x2d,0x16,0x85,0x04,0xc4,0x59,0xdd,0x17,0x87,0x45,0xe6,0x61,0x35,
        0xdf,0x40,0x49,0x80,0,0x28,0xca,0x48,0x44,0xff,0x63,0,
    };
    const uint8_t expected[] = {250,3,8,255, 30,90,190,100, 10,200,60,145, 51,116,198,0};
    sulfur_image *image;
    sulfur_image_information info;
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_decode_memory(lossless, sizeof(lossless), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 2);
    assert_int_equal(info.height, 2);
    assert_int_equal(info.alpha_mode, SULFUR_IMAGE_ALPHA_STRAIGHT);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, expected, sizeof(expected));
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory(lossless, sizeof(lossless) - 1, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    const sulfur_image_limits limits[] = {{.max_source_bytes = 75}, {.max_dimension = 1}, {.max_pixels = 3},
        {.max_decoded_bytes = 15}, {.max_temporary_bytes = 128}};
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); ++i) {
        assert_int_equal(sulfur_image_decode_memory_with_limits(lossless, sizeof(lossless), &limits[i], &image),
            SULFUR_STATUS_INVALID_RANGE);
        assert_null(image);
    }
    const char lossy[] = "data:image/webp;base64,"
        "UklGRmYAAABXRUJQVlA4WAoAAAAQAAAAAQAAAQAAQUxQSAUAAAAA/2SRAABWUDggOgAAADACAJ0BKgIAAgAAwBIlmAJ0ugH4AAN3XRwAAP733nSEz8cMCQ4d5Mf/xZyMR2eb/6gz5BnyDPzjAAA=";
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(lossy, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(pixels[3], 255);
    assert_int_equal(pixels[7], 100);
    assert_int_equal(pixels[11], 145);
    assert_int_equal(pixels[15], 0);
    sulfur_image_destroy(image);

    uint8_t extended[sizeof(lossless) + 18] = {
        'R','I','F','F',0,0,0,0,'W','E','B','P','V','P','8','X',10,0,0,0,16,0,0,0,1,0,0,1,0,0,
    };
    memcpy(extended + 30, lossless + 12, sizeof(lossless) - 12);
    const buffer managed = webp_embed_linear_profile(extended, sizeof(extended));
    assert_int_equal(sulfur_image_decode_memory(managed.bytes, managed.length, 0, 0, &image),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_in_range(pixels[4], 95, 97);
    assert_in_range(pixels[5], 159, 161);
    assert_in_range(pixels[6], 223, 225);
    for (size_t i = 3; i < sizeof(expected); i += 4) {
        assert_int_equal(pixels[i], expected[i]);
    }
    sulfur_image_animation_information animation;
    assert_int_equal(sulfur_image_get_animation_information(image, &animation), SULFUR_STATUS_UNSUPPORTED);
    sulfur_image_destroy(image);
    assert_int_equal(asset_image_decode_texture(managed.bytes, managed.length, "image/webp",
        &(sulfur_image_limits){.max_source_bytes = managed.length}, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, expected, sizeof(expected));
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory_with_limits(managed.bytes, managed.length,
        &(sulfur_image_limits){.max_temporary_bytes = 256}, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);

    buffer malformed = managed;
    malformed.bytes[38 + 36] = 'x';
    assert_int_equal(sulfur_image_decode_memory(malformed.bytes, malformed.length, 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    webp_write_size(extended + 4, (uint32_t)sizeof(extended) - 8U);
    extended[20] |= 0x20;
    assert_int_equal(sulfur_image_decode_memory(extended, sizeof(extended), 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
}

static void test_animated_webp(void **state)
{
    (void)state;
    uint8_t bytes[] = {
        'R','I','F','F',180,0,0,0,'W','E','B','P','V','P','8','X',10,0,0,0,18,0,0,0,3,0,0,1,0,0,
        'A','N','I','M',6,0,0,0,0,0,0,0,2,0,
        'A','N','M','F',40,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,40,0,0,2,
        'V','P','8','L',15,0,0,0,0x2f,1,0x40,0,0,7,0x10,0xfd,0x8f,0xfe,7,0x22,0xa2,0xff,1,0,
        'A','N','M','F',40,0,0,0,0,0,0,0,0,0,1,0,0,1,0,0,90,0,0,1,
        'V','P','8','L',15,0,0,0,0x2f,1,0x40,0,0x10,7,0x10,0xd1,0xff,2,6,0x22,0xa2,0xff,1,0,
        'A','N','M','F',40,0,0,0,1,0,0,0,0,0,1,0,0,1,0,0,0,0,0,2,
        'V','P','8','L',15,0,0,0,0x2f,1,0x40,0,0,7,0xd0,0xff,0x88,0xfe,7,0x22,0xa2,0xff,1,0,
    };
    sulfur_image *image;
    assert_int_equal(sulfur_image_decode_memory(bytes, sizeof(bytes), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_animation_information info;
    assert_int_equal(sulfur_image_get_animation_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.frame_count, 3);
    assert_int_equal(info.loop_count, 2);
    assert_int_equal(info.duration_ms, 140);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    sulfur_image_frame frame;
    assert_int_equal(sulfur_image_get_animation_frame(image, 0, &frame), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(frame.pixels, pixels);
    assert_int_equal(frame.start_ms, 0);
    assert_int_equal(frame.duration_ms, 40);
    const uint8_t first[] = {255,0,0,255, 255,0,0,255, 0,0,0,0, 0,0,0,0};
    assert_memory_equal(frame.pixels, first, sizeof(first));
    assert_int_equal(sulfur_image_get_animation_frame(image, 1, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame.start_ms, 40);
    assert_int_equal(frame.duration_ms, 90);
    assert_in_range(frame.pixels[0], 125, 128);
    assert_in_range(frame.pixels[2], 127, 129);
    assert_int_equal(frame.pixels[3], 255);
    assert_int_equal(sulfur_image_get_animation_frame(image, 2, &frame), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame.start_ms, 130);
    assert_int_equal(frame.duration_ms, 10);
    const uint8_t last[] = {0,0,0,0, 0,0,0,0, 0,255,0,255, 0,255,0,255};
    assert_memory_equal(frame.pixels, last, sizeof(last));
    assert_int_equal(sulfur_image_get_animation_frame(image, 3, &frame), SULFUR_STATUS_INVALID_RANGE);
    const struct { uint64_t elapsed; uint32_t index; } timings[] = {
        {0,0}, {39,0}, {40,1}, {129,1}, {130,2}, {139,2}, {140,0}, {179,0}, {180,1}, {280,2}, {UINT64_MAX,2},
    };
    for (size_t i = 0; i < sizeof(timings) / sizeof(*timings); ++i) {
        uint32_t index;
        assert_int_equal(sulfur_image_animation_frame_at(image, timings[i].elapsed, &index), SULFUR_STATUS_SUCCESS);
        assert_int_equal(index, timings[i].index);
    }
    size_t retained = 0;
    assert_false(sulfur_image_charge_retention(image, 0, sizeof(*image) + 96, &retained));
    assert_int_equal(retained, 0);
    sulfur_image_destroy(image);

    bytes[42] = 0;
    assert_int_equal(sulfur_image_decode_memory(bytes, sizeof(bytes), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    uint32_t index;
    assert_int_equal(sulfur_image_animation_frame_at(image, 280, &index), SULFUR_STATUS_SUCCESS);
    assert_int_equal(index, 0);
    sulfur_image_destroy(image);
    const sulfur_image_limits limits[] = {{.max_decoded_bytes = 95}, {.max_temporary_bytes = 256}};
    for (size_t i = 0; i < sizeof(limits) / sizeof(*limits); ++i) {
        assert_int_equal(sulfur_image_decode_memory_with_limits(bytes, sizeof(bytes), &limits[i], &image),
            SULFUR_STATUS_INVALID_RANGE);
        assert_null(image);
    }
    assert_int_equal(sulfur_image_decode_memory(bytes, sizeof(bytes) - 1, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    const buffer managed = webp_embed_linear_profile(bytes, sizeof(bytes));
    assert_int_equal(sulfur_image_decode_memory(managed.bytes, managed.length, 0, 0, &image),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_animation_frame(image, 1, &frame), SULFUR_STATUS_SUCCESS);
    assert_true(frame.pixels[0] > 170);
    assert_true(frame.pixels[2] > 170);
    assert_int_equal(frame.pixels[3], 255);
    sulfur_image_destroy(image);
}

static void test_ktx2(void **state)
{
    (void)state;
    uint8_t ktx[284] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 43, [16] = 1, [20] = 2, [24] = 2, [36] = 1, [40] = 2,
        [48] = 128, [52] = 92, [56] = 220, [60] = 44,
        [80] = 12, 1, [88] = 16, [96] = 16, [104] = 8, 1, [112] = 4, [120] = 4,
        [128] = 92, [136] = 2, [138] = 88, [140] = 1, 1, 2, [148] = 4,
        [158] = 7, [168] = 255, [172] = 8, [174] = 7, 1, [184] = 255,
        [188] = 16, [190] = 7, 2, [200] = 255, [204] = 24, [206] = 7, 31, [216] = 255,
        [220] = 18, [244] = 16,
        [264] = 12,34,230,180, 10,11,12,13, 14,15,16,17, 18,19,20,21, 22,23,24,25,
    };
    memcpy(ktx + 224, "KTXorientation\0ru", 18);
    memcpy(ktx + 248, "KTXswizzle\0bgra", 16);
    sulfur_image *image;
    sulfur_image_information info;
    const void *bytes;
    const uint8_t *pixels;
    const uint8_t base[] = {20,19,18,21, 24,23,22,25, 12,11,10,13, 16,15,14,17};
    const uint8_t low[] = {230,34,12,180};
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_mip_level_count(image), 2);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, base, sizeof(base));
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 1);
    assert_int_equal(info.height, 1);
    assert_int_equal(info.stride, 4);
    assert_int_equal(info.byte_count, sizeof(low));
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_memory_equal(bytes, low, sizeof(low));
    assert_int_equal(sulfur_image_get_mip_level(image, 2, &info, &bytes), SULFUR_STATUS_INVALID_RANGE);
    assert_null(bytes);
    sulfur_image_destroy(image);

    assert_int_equal(sulfur_image_decode_memory_with_limits(ktx, sizeof(ktx),
        &(sulfur_image_limits){.max_decoded_bytes = 19}, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx) - 1, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);

    const buffer small = stored(ktx + 264, 4);
    const buffer large = stored(ktx + 268, 16);
    uint8_t encoded[336];
    memcpy(encoded, ktx, 264);
    encoded[44] = 3;
    encoded[80] = (uint8_t)(264 + small.length);
    encoded[88] = (uint8_t)large.length;
    encoded[112] = (uint8_t)small.length;
    memcpy(encoded + 264, small.bytes, small.length);
    memcpy(encoded + 264 + small.length, large.bytes, large.length);
    const size_t encoded_size = 264 + small.length + large.length;
    assert_int_equal(sulfur_image_decode_memory(encoded, encoded_size, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, base, sizeof(base));
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory_with_limits(encoded, encoded_size,
        &(sulfur_image_limits){.max_temporary_bytes = 15}, &image), SULFUR_STATUS_INVALID_RANGE);

    memcpy(ktx + 259, "agbr", 4);
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(bytes, ((const uint8_t[]){219,34,230,1}), 4);
    sulfur_image_destroy(image);

    ktx[80] = 8;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
}

static void test_ktx2_compressed_block_layout(void **state)
{
    (void)state;
    uint8_t ktx[288] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 160, [16] = 1, [20] = 11, [24] = 6, [36] = 1, [40] = 2,
        [48] = 128, [52] = 44,
        [80] = 192, [88] = 96, [96] = 96, [104] = 176, [112] = 16, [120] = 16,
        [128] = 44, [136] = 2, [138] = 40, [140] = 162, 1, 2, [144] = 4, 3, [148] = 16,
        [158] = 127, [168] = 255, 255, 255, 255,
        [176] = 0xfc,0xfd,0xff,0xff,0xff,0xff,0xff,0xff,0,0,0,0,0xff,0xff,0xff,0xff,
    };
    for (size_t i = 192; i < sizeof(ktx); i += 16) {
        memcpy(ktx + i, ktx + 176, 16);
    }
    sulfur_image *image;
    sulfur_image_information info;
    const void *bytes;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ASTC_5X4);
    assert_int_equal(info.stride, 48);
    assert_int_equal(info.byte_count, 96);
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 5);
    assert_int_equal(info.height, 3);
    assert_int_equal(info.stride, 16);
    assert_memory_equal(bytes, ktx + 176, 16);
    sulfur_image_destroy(image);
    ktx[144] = 3;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);

    ktx[12] = 148;
    ktx[88] = ktx[96] = 48;
    ktx[140] = 161;
    ktx[144] = 3;
    ktx[148] = 8;
    ktx[158] = 63;
    ktx[159] = 2;
    memset(ktx + 176, 0, 64);
    assert_int_equal(sulfur_image_decode_memory(ktx, 240, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ETC2_RGB);
    assert_int_equal(info.stride, 16);
    assert_int_equal(info.byte_count, 16);
    sulfur_image_destroy(image);
}

static void test_ktx2_zstandard(void **state)
{
    (void)state;
    uint8_t ktx[268] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 37, [16] = 1, [20] = 8, [24] = 8, [36] = 1, [40] = 2, [44] = 2,
        [48] = 128, [52] = 92,
        [80] = 239, [88] = 21, [96] = 0,1, [104] = 220, [112] = 19, [120] = 64,
        [128] = 92, [136] = 2, [138] = 88, [140] = 1, 1, 1, [148] = 4,
        [158] = 7, [168] = 255, [172] = 8, [174] = 7, 1, [184] = 255,
        [188] = 16, [190] = 7, 2, [200] = 255, [204] = 24, [206] = 7, 31, [216] = 255,
        [220] = 0x28,0xb5,0x2f,0xfd,0x20,0x40,0x55,0,0,0x20,0xea,0x13,0x21,0xff,1,0,0x59,0x72,0x44,
        [239] = 0x28,0xb5,0x2f,0xfd,0x60,0,0,0x5d,0,0,0x20,0x32,0x3c,0x46,0xff,1,0,0xf9,0x29,0x47,4,
        [260] = 0x50,0x2a,0x4d,0x18,0,0,0,0,
    };
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(ktx, 260, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    const uint8_t expected[][4] = {{50,60,70,255}, {234,19,33,255}};
    for (uint32_t level = 0; level < 2; ++level) {
        sulfur_image_information info;
        const void *bytes;
        assert_int_equal(sulfur_image_get_mip_level(image, level, &info, &bytes), SULFUR_STATUS_SUCCESS);
        assert_int_equal(info.byte_count, 256U >> (2U * level));
        for (size_t offset = 0; offset < info.byte_count; offset += 4U) {
            assert_memory_equal((const uint8_t *)bytes + offset, expected[level], 4);
        }
    }
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory_with_limits(ktx, 260,
        &(sulfur_image_limits){.max_temporary_bytes = 1024}, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
    assert_int_equal(sulfur_image_decode_memory(ktx, 259, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    ktx[225] = 128;
    assert_int_equal(sulfur_image_decode_memory(ktx, 260, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    ktx[225] = 64;
    ktx[88] = 22;
    assert_int_equal(sulfur_image_decode_memory(ktx, 261, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    ktx[88] = 29;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
}

static void test_ktx2_subresource_layout(void **state)
{
    (void)state;
    uint8_t ktx[344] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [12] = 37, [16] = 1, [20] = 2, [24] = 2, [36] = 6, [40] = 2,
        [48] = 128, [52] = 92,
        [80] = 244, [88] = 96, [96] = 96, [104] = 220, [112] = 24, [120] = 24,
        [128] = 92, [136] = 2, [138] = 88, [140] = 1, 1, 1, [148] = 4,
        [158] = 7, [168] = 255, [172] = 8, [174] = 7, 1, [184] = 255,
        [188] = 16, [190] = 7, 2, [200] = 255, [204] = 24, [206] = 7, 31, [216] = 255,
    };
    ktx[220] = 10;
    ktx[224] = 20;
    ktx[260] = 30;
    sulfur_image *image;
    sulfur_image_layout layout;
    sulfur_image_information info;
    const void *bytes;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_layout(image, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.dimensions, 2);
    assert_int_equal(layout.faces, 6);
    assert_false(layout.array);
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.stride, 4);
    assert_int_equal(info.byte_count, 24);
    assert_int_equal(((const uint8_t *)bytes)[4], 20);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.stride, 8);
    assert_int_equal(((const uint8_t *)bytes)[16], 30);
    sulfur_image_destroy(image);

    ktx[36] = 1;
    ktx[32] = 6;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_layout(image, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.faces, 1);
    assert_int_equal(layout.layers, 6);
    assert_true(layout.array);
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 23, &image), SULFUR_STATUS_INVALID_RANGE);

    ktx[32] = 0;
    ktx[28] = 2;
    ktx[56] = 220;
    ktx[60] = 24;
    ktx[80] = 248;
    ktx[88] = ktx[96] = 32;
    ktx[104] = 244;
    ktx[112] = ktx[120] = 4;
    memset(ktx + 220, 0, sizeof(ktx) - 220);
    ktx[220] = 19;
    memcpy(ktx + 224, "KTXorientation\0rdo", 19);
    ktx[248] = 42;
    ktx[264] = 99;
    assert_int_equal(sulfur_image_decode_memory(ktx, 280, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_layout(image, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.dimensions, 3);
    assert_int_equal(layout.depth, 2);
    assert_false(layout.flip_z);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.byte_count, 32);
    assert_int_equal(((const uint8_t *)bytes)[0], 99);
    assert_int_equal(((const uint8_t *)bytes)[16], 42);
    sulfur_image_destroy(image);
    ktx[36] = 6;
    assert_int_equal(sulfur_image_decode_memory(ktx, 280, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_basis_ktx2(void **state)
{
    (void)state;
    const char uastc[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAAAAAAAAQAAAAIAAAAAAAAAgAAAACwAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAADAAAAAAAAAABAAAAAAAAAAEAAAAAAAAACwAAAAAAAAABAAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQIAAwMAABAAAAAAAAAAAAB/AwAAAAAAAAAA/////wAAAAAPAAAA/gEA/gH+ARABAAAAV8TUXBUAAAAAAAAAAAAAAA==";
    const char etc1s[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAAAAAAAAQAAAAEAAAABAAAAaAAAADwAAAAAAAAAAAAAAKgAAAAAAAAAdQAAAAAAAAAdAQAAAAAAAAIAAAAAAAAAAAAAAAAAAAA8AAAAAAAAAAIAOACjAQIAAwMAAAgIAAAAAAAAAAA/AAAAAAAAAAAA/////0AAPw8AAAAAAAAAAP////8AAAAAAQABACcAAAAFAAAAIQAAAAAAAAAAAAAAAAAAAAEAAAABAAAAAQAAAAHABIAAAAAAADIAmAAQAAAAAEAGABMAAgAAAADIAGACQAAAAAAAGVRVVVUFBMAEgAAAAAAAggHABIAAAAAAADIAmAAQAAAAAEACAAAAAAA=";
    const char uastc_volume[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAIAAAAAAAAAAQAAAAIAAAACAAAAgAAAACwAAACsAAAALAAAAAAAAAAAAAAAAAAAAAAAA"
        "ADxAAAAAAAAACUAAAAAAAAAIAAAAAAAAADYAAAAAAAAABkAAAAAAAAAEAAAAAAAAAAsAAAAAAAAAAIAKACmAQIAAwMAABAAAAAAAAAAAA"
        "B/AwAAAAAAAAAA/////xMAAABLVFhvcmllbnRhdGlvbgByZG8AABAAAABLVFhzd2l6emxlAGJncmEAKLUv/SAQgQAADwAAAP4BAP4B/gE"
        "QAQAAACi1L/0gIOUAALBXxNRcFQAPAAAA/gEA/gH+ARABAAAAAQAbKAI=";
    const char etc1s_array[] = "data:image/ktx2;base64,"
        "q0tUWCAyMLsNChoKAAAAAAEAAAAEAAAABAAAAAAAAAACAAAAAQAAAAEAAAABAAAAaAAAADwAAAAAAAAAAAAAAKgAAAAAAAAAiQAAAAAAA"
        "AAxAQAAAAAAAAQAAAAAAAAAAAAAAAAAAAA8AAAAAAAAAAIAOACjAQIAAwMAAAgIAAAAAAAAAAA/AAAAAAAAAAAA/////0AAPw8AAAAAAA"
        "AAAP////8AAAAAAQABACcAAAAFAAAAIQAAAAAAAAAAAAAAAAAAAAEAAAABAAAAAQAAAAAAAAACAAAAAQAAAAMAAAABAAAAAcAEgAAAAAA"
        "AMgCYABAAAAAAQAYAEwACAAAAAMgAYAJAAAAAAAAZVFVVVQUEwASAAAAAAACCAcAEgAAAAAAAMgCYABAAAAAAQAIAAAAAAAAA";
    sulfur_image *image;
    sulfur_image_information info;
    const void *pixels;
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(uastc, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA8);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_int_equal(info.stride, 16);
    for (size_t i = 0; i < 16; ++i) {
        assert_memory_equal((const uint8_t *)pixels + i * 4, ((const uint8_t[]){34,166,230,170}), 4);
    }
    assert_int_equal(sulfur_image_get_mip_level(image, 1, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 2);
    assert_int_equal(info.height, 2);
    assert_memory_equal(pixels, ((const uint8_t[]){255,0,0,255}), 4);
    assert_non_null(image->gpu_variant);
    assert_int_equal(sulfur_image_get_mip_level(image->gpu_variant, 1, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_BC7);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_int_equal(info.width, 2);
    assert_int_equal(info.byte_count, 16);
    assert_int_equal(((const uint8_t *)pixels)[0], 128);
    const sulfur_image *astc = image->gpu_variant->gpu_variant;
    assert_non_null(astc);
    assert_int_equal(sulfur_image_get_mip_level(astc, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ASTC_4X4);
    assert_memory_equal(pixels, ((const uint8_t[]){
        0xfc,0xfd,0xff,0xff,0xff,0xff,0xff,0xff,34,34,166,166,230,230,170,170}), 16);
    assert_int_equal(sulfur_image_get_mip_level(astc, 1, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, ((const uint8_t[]){
        0x42,0x88,0x03,0xf8,0x1f,0,0xe0,0x1f,0xe0,0x1f,0,0x11,0,0,0,0}), 16);
    const sulfur_image *etc = astc->gpu_variant;
    assert_non_null(etc);
    assert_int_equal(sulfur_image_get_mip_level(etc, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ETC2_RGBA8);
    assert_memory_equal(pixels, ((const uint8_t[]){170,0x1d,0x92,0x49,0x24,0x92,0x49,0x24}), 8);
    sulfur_image_destroy(image);

    assert_int_equal(sulfur_image_decode_data_uri_with_limits(etc1s, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.byte_count, 64);
    for (size_t i = 0; i < info.byte_count; ++i) {
        assert_int_equal(((const uint8_t *)pixels)[i], 134);
    }
    assert_non_null(image->gpu_variant);
    assert_int_equal(sulfur_image_get_mip_level(image->gpu_variant, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_BC7);
    assert_int_equal(((const uint8_t *)pixels)[0], 32);
    etc = image->gpu_variant->gpu_variant;
    assert_non_null(etc);
    assert_int_equal(sulfur_image_get_mip_level(etc, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ETC2_RGBA8);
    assert_memory_equal(pixels, ((const uint8_t[]){134,0x1d,0x92,0x49,0x24,0x92,0x49,0x24}), 8);
    uint8_t etc1s_block[16];
    memcpy(etc1s_block, pixels, sizeof(etc1s_block));
    sulfur_image_destroy(image);

    assert_int_equal(sulfur_image_decode_data_uri_with_limits(uastc,
        &(sulfur_image_limits){.max_decoded_bytes = 80}, &image), SULFUR_STATUS_SUCCESS);
    assert_null(image->gpu_variant);
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(uastc,
        &(sulfur_image_limits){.max_decoded_bytes = 79}, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(etc1s,
        &(sulfur_image_limits){.max_temporary_bytes = 4096}, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_null(image);

    sulfur_image_layout layout;
    assert_int_equal(sulfur_image_decode_data_uri_with_limits(uastc_volume, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_layout(image, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.depth, 2);
    assert_false(layout.flip_z);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.byte_count, 128);
    assert_memory_equal(pixels, ((const uint8_t[]){0,0,255,255}), 4);
    assert_memory_equal((const uint8_t *)pixels + 64, ((const uint8_t[]){230,166,34,170}), 4);
    sulfur_image_destroy(image);

    assert_int_equal(sulfur_image_decode_data_uri_with_limits(etc1s_array, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_layout(image, &layout), SULFUR_STATUS_SUCCESS);
    assert_true(layout.array);
    assert_int_equal(layout.layers, 2);
    assert_int_equal(sulfur_image_get_mip_level(image, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.byte_count, 128);
    for (size_t i = 0; i < info.byte_count; ++i) {
        assert_int_equal(((const uint8_t *)pixels)[i], 134);
    }
    assert_non_null(image->gpu_variant);
    etc = image->gpu_variant->gpu_variant;
    assert_non_null(etc);
    assert_int_equal(sulfur_image_get_layout(etc, &layout), SULFUR_STATUS_SUCCESS);
    assert_true(layout.array);
    assert_int_equal(layout.layers, 2);
    assert_int_equal(sulfur_image_get_mip_level(etc, 0, &info, &pixels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.stride, 16);
    assert_int_equal(info.byte_count, 32);
    assert_memory_equal(pixels, etc1s_block, sizeof(etc1s_block));
    assert_memory_equal((const uint8_t *)pixels + 16, etc1s_block, sizeof(etc1s_block));
    sulfur_image_destroy(image);
}

static void test_basis_astc_blocks(void **state)
{
    (void)state;
    const uint8_t ktx[192] = {
        0xab,'K','T','X',' ','2','0',0xbb,13,10,26,10,
        [16] = 1, [20] = 8, [24] = 4, [36] = 1, [40] = 1,
        [48] = 104, [52] = 44, [80] = 160, [88] = 32, [96] = 32,
        [104] = 44, [112] = 2, [114] = 40, [116] = 166,1,1, [120] = 3,3, [124] = 16,
        [134] = 127, [144] = 255,255,255,255,
        [160] = 0x01,0x00,0x30,0x33,0x20,0x0e,0xa5,0x81,0x22,0x43,0x65,0x87,0xa9,0xcb,0xed,0x0f,
        [176] = 0x13,0x00,0x00,0x6e,0x17,0x6b,0x27,0xbc,0x8a,0x39,0xbc,0x9a,0x9c,0x9c,0x1c,0x00,
    };
    const uint8_t expected[] = {
        0x42,0x02,0x89,0x82,0x95,0x07,0x90,0x26,0x0f,0x48,0x2c,0x6a,0x1e,0x59,0x3d,0x7b,
        0x42,0x88,0x03,0x90,0x09,0xfa,0x06,0xd5,0x5e,0x34,0x53,0x07,0x63,0x63,0x63,0x67,
    };
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(ktx, sizeof(ktx), 0, 0, &image), SULFUR_STATUS_SUCCESS);
    assert_non_null(image->gpu_variant);
    const sulfur_image *astc = image->gpu_variant->gpu_variant;
    assert_non_null(astc);
    sulfur_image_information info;
    const void *bytes;
    assert_int_equal(sulfur_image_get_mip_level(astc, 0, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ASTC_4X4);
    assert_memory_equal(bytes, expected, sizeof(expected));
    sulfur_image_layout layout;
    assert_int_equal(sulfur_image_get_layout(astc, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.swizzle[3], SULFUR_IMAGE_SWIZZLE_ONE);
    assert_non_null(astc->gpu_variant);
    assert_int_equal(sulfur_image_get_mip_level(astc->gpu_variant, 0, &info, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_ETC2_RGB);
    assert_int_equal(info.byte_count, 16);
    sulfur_image_destroy(image);
}

static const sulfur_image *test_image_lookup(uint32_t index, const void *user)
{
    const sulfur_image *const *images = user;
    return images[index];
}

static void test_packed_texture_retention(void **state)
{
    (void)state;
    const uint32_t packed[] = {0x20ffU, 0x8000U};
    sulfur_image *image, *copy;
    assert_int_equal(sulfur_image_create_packed_u32(1, 2, 2, packed, 2, true, NULL, &image), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_create_packed_u32(1, 2, 2, packed, 2, true, NULL, &copy), SULFUR_STATUS_SUCCESS);
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    const uint8_t expected[] = {0x80, 0x80, 0x80, 0, 0x20, 0x20, 0x20, 255};
    assert_memory_equal(pixels, expected, sizeof(expected));
    const sulfur_image *entries[] = {NULL, image};
    assert_int_equal(sulfur_image_find_equivalent(copy, 2, test_image_lookup, entries), 1);
    size_t used = 13;
    assert_false(sulfur_image_charge_retention(image, 0, 14, &used));
    assert_int_equal(used, 13);
    assert_true(sulfur_image_charge_retention(image, 5, SIZE_MAX, &used));
    assert_true(used >= 26);
    sulfur_image_destroy(copy);
    sulfur_image_destroy(image);
}

int main(void)
{
    const struct CMUnitTest tests[] = {cmocka_unit_test(test_sample_formats),
        cmocka_unit_test(test_interlace_and_filters), cmocka_unit_test(test_huffman_blocks),
        cmocka_unit_test(test_color_metadata), cmocka_unit_test(test_malformed_and_limits),
        cmocka_unit_test(test_file_and_uri), cmocka_unit_test(test_hdr_rgbe), cmocka_unit_test(test_raw_image),
        cmocka_unit_test(test_webp), cmocka_unit_test(test_animated_webp), cmocka_unit_test(test_ktx2),
        cmocka_unit_test(test_ktx2_zstandard),
        cmocka_unit_test(test_ktx2_compressed_block_layout), cmocka_unit_test(test_ktx2_subresource_layout),
        cmocka_unit_test(test_basis_ktx2), cmocka_unit_test(test_basis_astc_blocks),
        cmocka_unit_test(test_raw_compressed_image),
#ifdef __linux__
        cmocka_unit_test(test_raw_image_allocation),
        cmocka_unit_test(test_packed_texture_retention),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
