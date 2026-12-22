#include <sulfur/format/image.h>

#include <setjmp.h>
#include <stdarg.h>
#include <cmocka.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct fixture {
    uint8_t *bytes;
    size_t length;
} fixture;

static fixture read_fixture(const char *name)
{
    char path[128];
    const int length = snprintf(path, sizeof(path), "tests/unit/format/jpeg_fixtures/%s", name);
    assert_true(length > 0 && (size_t)length < sizeof(path));
    FILE *file = fopen(path, "rb");
    assert_non_null(file);
    assert_int_equal(fseek(file, 0, SEEK_END), 0);
    const long end = ftell(file);
    assert_true(end > 0);
    assert_int_equal(fseek(file, 0, SEEK_SET), 0);
    fixture result = {.bytes = malloc((size_t)end), .length = (size_t)end};
    assert_non_null(result.bytes);
    assert_int_equal(fread(result.bytes, 1, result.length, file), result.length);
    assert_int_equal(fclose(file), 0);
    return result;
}

static sulfur_image *decode_fixture(const char *name)
{
    char path[128];
    const int length = snprintf(path, sizeof(path), "tests/unit/format/jpeg_fixtures/%s", name);
    assert_true(length > 0 && (size_t)length < sizeof(path));
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_load_file(path, NULL, &image), SULFUR_STATUS_SUCCESS);
    return image;
}

static const uint8_t *pixels_of(const sulfur_image *image, unsigned width, unsigned height)
{
    sulfur_image_information info;
    const uint8_t *pixels;
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, width);
    assert_int_equal(info.height, height);
    assert_int_equal(info.byte_count, (size_t)width * height * 4U);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA8);
    assert_int_equal(info.alpha_mode, SULFUR_IMAGE_ALPHA_STRAIGHT);
    assert_int_equal(info.color_encoding, SULFUR_IMAGE_COLOR_SRGB);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    return pixels;
}

static void expect_rgb(const uint8_t *pixel, const uint8_t expected[3], int tolerance)
{
    for (size_t i = 0U; i < 3U; ++i) {
        assert_true(abs((int)pixel[i] - expected[i]) <= tolerance);
    }
    assert_int_equal(pixel[3], 255U);
}

static void test_reference_and_progressive(void **state)
{
    (void)state;
    const struct { const char *jpeg, *reference; unsigned horizontal, vertical; } variants[] = {
        {"444.jpg", "444.rgb", 1, 1}, {"422.jpg", "422.rgb", 2, 1}, {"420.jpg", "420.rgb", 2, 2},
    };
    for (size_t i = 0U; i < sizeof(variants) / sizeof(variants[0]); ++i) {
        sulfur_image *baseline = decode_fixture(variants[i].jpeg);
        sulfur_image_jpeg_information info;
        assert_int_equal(sulfur_image_get_jpeg_information(baseline, &info), SULFUR_STATUS_SUCCESS);
        assert_int_equal(info.color, SULFUR_IMAGE_JPEG_YCBCR);
        assert_int_equal(info.scans, 1U);
        assert_false(info.progressive);
        assert_true(info.jfif);
        assert_int_equal(info.precision, 8U);
        assert_int_equal(info.components[0].horizontal_sampling, variants[i].horizontal);
        assert_int_equal(info.components[0].vertical_sampling, variants[i].vertical);
        assert_int_equal(info.density_unit, SULFUR_IMAGE_JPEG_DENSITY_INCH);
        assert_float_equal(info.horizontal_density, 144.0, .01);
        assert_float_equal(info.vertical_density, 96.0, .01);
        const uint8_t *pixels = pixels_of(baseline, 37U, 25U);
        const fixture expected = read_fixture(variants[i].reference);
        assert_int_equal(expected.length, 37U * 25U * 3U);
        for (size_t j = 0U; j < 37U * 25U; ++j) {
            expect_rgb(pixels + 4U * j, expected.bytes + 3U * j, 3);
        }
        free(expected.bytes);
        if (i == 2U) {
            sulfur_image *progressive = decode_fixture("progressive.jpg");
            assert_int_equal(sulfur_image_get_jpeg_information(progressive, &info), SULFUR_STATUS_SUCCESS);
            assert_true(info.progressive);
            assert_int_equal(info.scans, 10U);
            assert_memory_equal(pixels_of(progressive, 37U, 25U), pixels, 37U * 25U * 4U);
            sulfur_image_destroy(progressive);
        }
        sulfur_image_destroy(baseline);
    }
}

static void test_sampling_and_color(void **state)
{
    (void)state;
    const char *const names[] = {"440.jpg", "411.jpg"};
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_image *image = decode_fixture(names[i]);
        sulfur_image_jpeg_information info;
        assert_int_equal(sulfur_image_get_jpeg_information(image, &info), SULFUR_STATUS_SUCCESS);
        assert_int_equal(info.components[0].horizontal_sampling, i == 0U ? 1U : 4U);
        assert_int_equal(info.components[0].vertical_sampling, i == 0U ? 2U : 1U);
        const uint8_t *pixels = pixels_of(image, 71U, 35U);
        expect_rgb(pixels, (const uint8_t[]){61,133,33}, 1);
        expect_rgb(pixels + 4U * (70U + 34U * 71U), (const uint8_t[]){61,118,111}, 2);
        if (i == 0U) {
            expect_rgb(pixels + 4U * (10U + 15U * 71U), (const uint8_t[]){61,131,42}, 2);
            expect_rgb(pixels + 4U * (10U + 16U * 71U), (const uint8_t[]){61,128,62}, 2);
        } else {
            expect_rgb(pixels + 4U * 31U, (const uint8_t[]){61,130,47}, 2);
            expect_rgb(pixels + 4U * 32U, (const uint8_t[]){61,128,57}, 2);
        }
        sulfur_image_destroy(image);
    }
    sulfur_image *rgb = decode_fixture("rgb_scans.jpg");
    sulfur_image_jpeg_information info;
    assert_int_equal(sulfur_image_get_jpeg_information(rgb, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.color, SULFUR_IMAGE_JPEG_RGB);
    assert_int_equal(info.scans, 3U);
    assert_true(info.adobe);
    const uint8_t *pixels = pixels_of(rgb, 17U, 9U);
    expect_rgb(pixels, (const uint8_t[]){20,80,130}, 0);
    expect_rgb(pixels + 4U * (17U * 8U + 16U), (const uint8_t[]){107,167,217}, 0);
    sulfur_image_destroy(rgb);

    const struct { const char *name; sulfur_image_jpeg_color color; uint8_t expected[3]; } ink[] = {
        {"cmyk.jpg", SULFUR_IMAGE_JPEG_CMYK, {141,197,68}},
        {"ycck.jpg", SULFUR_IMAGE_JPEG_YCCK, {1,200,200}},
    };
    for (size_t i = 0U; i < sizeof(ink) / sizeof(ink[0]); ++i) {
        sulfur_image *image = decode_fixture(ink[i].name);
        assert_int_equal(sulfur_image_get_jpeg_information(image, &info), SULFUR_STATUS_SUCCESS);
        assert_int_equal(info.color, ink[i].color);
        expect_rgb(pixels_of(image, 9U, 7U), ink[i].expected, 1);
        sulfur_image_destroy(image);
    }
}

static void test_large_grayscale(void **state)
{
    (void)state;
    sulfur_image *image = decode_fixture("large.jpg");
    sulfur_image_jpeg_information info;
    assert_int_equal(sulfur_image_get_jpeg_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.color, SULFUR_IMAGE_JPEG_GRAYSCALE);
    const uint8_t *pixels = pixels_of(image, 1281U, 721U);
    const unsigned points[][3] = {{0,0,0}, {500,300,199}, {1280,720,240}, {101,700,253}, {879,211,245}};
    for (size_t i = 0U; i < sizeof(points) / sizeof(points[0]); ++i) {
        const uint8_t gray = (uint8_t)points[i][2];
        expect_rgb(pixels + 4U * ((size_t)points[i][1] * 1281U + points[i][0]), (const uint8_t[]){gray,gray,gray}, 1);
    }
    sulfur_image_destroy(image);
}

static fixture insert_segment(fixture base, uint8_t code, const uint8_t *payload, size_t length)
{
    const size_t size = length + 2U;
    fixture result = {.length = base.length + length + 4U, .bytes = malloc(base.length + length + 4U)};
    assert_non_null(result.bytes);
    memcpy(result.bytes, base.bytes, 2U);
    memcpy(result.bytes + 2U, (const uint8_t[]){255U, code, (uint8_t)(size >> 8U), (uint8_t)size}, 4U);
    memcpy(result.bytes + 6U, payload, length);
    memcpy(result.bytes + 6U + length, base.bytes + 2U, base.length - 2U);
    return result;
}

static void test_orientation(void **state)
{
    (void)state;
    const fixture base = read_fixture("rgb_scans.jpg");
    const uint8_t corners[8][4] = {
        {20,70,57,107}, {70,20,107,57}, {107,57,70,20}, {57,107,20,70},
        {20,57,70,107}, {57,20,107,70}, {107,70,57,20}, {70,107,20,57},
    };
    for (uint8_t orientation = 1U; orientation <= 8U; ++orientation) {
        uint8_t big[] = {'E','x','i','f',0,0, 'M','M',0,42,0,0,0,8,0,1,
            1,18,0,3,0,0,0,1,0,orientation,0,0,0,0,0,0};
        uint8_t little[] = {'E','x','i','f',0,0, 'I','I',42,0,8,0,0,0,1,0,
            18,1,3,0,1,0,0,0,orientation,0,0,0,0,0,0,0};
        const fixture encoded = insert_segment(base, 0xe1U, orientation % 2U != 0U ? big : little, sizeof(big));
        sulfur_image *image = NULL;
        assert_int_equal(sulfur_image_decode_memory(encoded.bytes, encoded.length, 0, 0, &image), SULFUR_STATUS_SUCCESS);
        sulfur_image_jpeg_information info;
        assert_int_equal(sulfur_image_get_jpeg_information(image, &info), SULFUR_STATUS_SUCCESS);
        assert_int_equal(info.orientation, orientation);
        assert_int_equal(info.source_width, 17U);
        assert_int_equal(info.source_height, 9U);
        assert_true(info.exif);
        const unsigned w = orientation < 5U ? 17U : 9U, h = orientation < 5U ? 9U : 17U;
        const uint8_t *pixels = pixels_of(image, w, h);
        const size_t offsets[] = {0U, 4U * (w - 1U), 4U * w * (h - 1U), 4U * (w * h - 1U)};
        for (size_t i = 0U; i < 4U; ++i) {
            assert_int_equal(pixels[offsets[i]], corners[orientation - 1U][i]);
        }
        sulfur_image_destroy(image);
        free(encoded.bytes);
    }
    const uint8_t invalid[] = {'E','x','i','f',0,0,'I','I',42,0,255,255,255,255};
    const fixture malformed = insert_segment(base, 0xe1U, invalid, sizeof(invalid));
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(malformed.bytes, malformed.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    free(malformed.bytes);
    free(base.bytes);
}

static size_t find_marker(fixture jpeg, uint8_t marker)
{
    for (size_t i = 2U; i + 1U < jpeg.length; ++i) {
        if (jpeg.bytes[i] == 255U && jpeg.bytes[i + 1U] == marker) {
            return i;
        }
    }
    fail();
    return 0U;
}

static void test_exif_density(void **state)
{
    (void)state;
    const fixture base = read_fixture("rgb_scans.jpg");
    uint8_t exif[] = {'E','x','i','f',0,0, 'M','M',0,42,0,0,0,8,0,2,
        1,26,0,5,0,0,0,1,0,0,0,38,
        1,27,0,5,0,0,0,1,0,0,0,46,
        0,0,0,0, 0,0,0,225,0,0,0,2, 0,0,0,144,0,0,0,1};
    fixture encoded = insert_segment(base, 0xe1U, exif, sizeof(exif));
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(encoded.bytes, encoded.length, 0, 0, &image), SULFUR_STATUS_SUCCESS);
    sulfur_image_jpeg_information info;
    assert_int_equal(sulfur_image_get_jpeg_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.density_unit, SULFUR_IMAGE_JPEG_DENSITY_INCH);
    assert_float_equal(info.horizontal_density, 112.5, .01);
    assert_float_equal(info.vertical_density, 144.0, .01);
    sulfur_image_destroy(image);
    free(encoded.bytes);

    exif[sizeof(exif) - 1U] = 0U;
    encoded = insert_segment(base, 0xe1U, exif, sizeof(exif));
    assert_int_equal(sulfur_image_decode_memory(encoded.bytes, encoded.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    free(encoded.bytes);
    free(base.bytes);
}

static void test_limits_and_corruption(void **state)
{
    (void)state;
    fixture jpeg = read_fixture("progressive.jpg");
    const sulfur_image_limits limits[] = {
        {.max_source_bytes = jpeg.length - 1U}, {.max_dimension = 36U}, {.max_pixels = 924U},
        {.max_decoded_bytes = 3699U}, {.max_jpeg_coefficient_bytes = 127U},
        {.max_temporary_bytes = 255U}, {.max_jpeg_scans = 2U},
    };
    sulfur_image *image = NULL;
    for (size_t i = 0U; i < sizeof(limits) / sizeof(limits[0]); ++i) {
        assert_int_equal(sulfur_image_decode_memory_with_limits(jpeg.bytes, jpeg.length, &limits[i], &image),
            SULFUR_STATUS_INVALID_RANGE);
        assert_null(image);
    }
    for (size_t i = 2U; i < jpeg.length; ++i) {
        assert_int_not_equal(sulfur_image_decode_memory(jpeg.bytes, i, 0, 0, &image), SULFUR_STATUS_SUCCESS);
        assert_null(image);
    }
    const size_t restart = find_marker(jpeg, 0xd0U);
    jpeg.bytes[restart + 1U] = 0xd2U;
    assert_int_equal(sulfur_image_decode_memory(jpeg.bytes, jpeg.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    jpeg.bytes[restart + 1U] = 0xd0U;
    const size_t scan = find_marker(jpeg, 0xdaU);
    const unsigned scan_size = ((unsigned)jpeg.bytes[scan + 2U] << 8U) | jpeg.bytes[scan + 3U];
    const size_t progressive_quantization = find_marker(jpeg, 0xdbU);
    const size_t quantization_size = 2U +
        ((unsigned)jpeg.bytes[progressive_quantization + 2U] << 8U) + jpeg.bytes[progressive_quantization + 3U];
    const size_t entropy = scan + scan_size + 2U;
    const size_t second_scan = entropy + find_marker((fixture){jpeg.bytes + entropy, jpeg.length - entropy}, 0xdaU);
    uint8_t *changed = malloc(jpeg.length + quantization_size);
    assert_non_null(changed);
    memcpy(changed, jpeg.bytes, second_scan);
    memcpy(changed + second_scan, jpeg.bytes + progressive_quantization, quantization_size);
    memcpy(changed + second_scan + quantization_size, jpeg.bytes + second_scan, jpeg.length - second_scan);
    assert_int_equal(sulfur_image_decode_memory(changed, jpeg.length + quantization_size, 0, 0, &image),
        SULFUR_STATUS_SUCCESS);
    sulfur_image_destroy(image);
    changed[second_scan + 5U] ^= 2U;
    assert_int_equal(sulfur_image_decode_memory(changed, jpeg.length + quantization_size, 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
    free(changed);

    jpeg.bytes[scan + scan_size + 1U] = 0x10U;
    assert_int_equal(sulfur_image_decode_memory(jpeg.bytes, jpeg.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    free(jpeg.bytes);

    jpeg = read_fixture("444.jpg");
    const size_t frame = find_marker(jpeg, 0xc0U);
    jpeg.bytes[frame + 1U] = 0xc9U;
    assert_int_equal(sulfur_image_decode_memory(jpeg.bytes, jpeg.length, 0, 0, &image), SULFUR_STATUS_UNSUPPORTED);
    jpeg.bytes[frame + 1U] = 0xc0U;
    const size_t huffman = find_marker(jpeg, 0xc4U);
    const uint8_t saved = jpeg.bytes[huffman + 5U];
    jpeg.bytes[huffman + 5U] = 2U;
    assert_int_equal(sulfur_image_decode_memory(jpeg.bytes, jpeg.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    jpeg.bytes[huffman + 5U] = saved;
    const size_t quantization = find_marker(jpeg, 0xdbU);
    jpeg.bytes[quantization + 5U] = 0U;
    assert_int_equal(sulfur_image_decode_memory(jpeg.bytes, jpeg.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    free(jpeg.bytes);
}

static void test_profiles_and_data_uri(void **state)
{
    (void)state;
    const fixture base = read_fixture("rgb_scans.jpg");
    const uint8_t first[] = {'I','C','C','_','P','R','O','F','I','L','E',0,1,2,5};
    const uint8_t second[] = {'I','C','C','_','P','R','O','F','I','L','E',0,2,2,6};
    const fixture partial = insert_segment(base, 0xe2U, first, sizeof(first));
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_image_decode_memory(partial.bytes, partial.length, 0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    const fixture complete = insert_segment(partial, 0xe2U, second, sizeof(second));
    assert_int_equal(sulfur_image_decode_memory(complete.bytes, complete.length, 0, 0, &image), SULFUR_STATUS_UNSUPPORTED);
    assert_null(image);
    free(complete.bytes);
    free(partial.bytes);

    const char prefix[] = "data:application/octet-stream,";
    char *uri = malloc(sizeof(prefix) + 3U * base.length);
    assert_non_null(uri);
    memcpy(uri, prefix, sizeof(prefix));
    for (size_t i = 0U; i < base.length; ++i) {
        (void)snprintf(uri + sizeof(prefix) - 1U + 3U * i, 4U, "%%%02X", (unsigned)base.bytes[i]);
    }
    assert_int_equal(sulfur_image_decode_data_uri(uri, 17, 153, &image), SULFUR_STATUS_SUCCESS);
    expect_rgb(pixels_of(image, 17, 9), (const uint8_t[]){20,80,130}, 0);
    sulfur_image_destroy(image);
    free(uri);
    free(base.bytes);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_reference_and_progressive),
        cmocka_unit_test(test_sampling_and_color),
        cmocka_unit_test(test_large_grayscale),
        cmocka_unit_test(test_orientation),
        cmocka_unit_test(test_exif_density),
        cmocka_unit_test(test_limits_and_corruption),
        cmocka_unit_test(test_profiles_and_data_uri),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
