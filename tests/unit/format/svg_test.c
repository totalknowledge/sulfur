#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/format/svg.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static const uint8_t *image_pixels(const sulfur_image *image)
{
    const uint8_t *pixels = NULL;
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    return pixels;
}

static void assert_pixel(const sulfur_image *image, uint32_t x, uint32_t y,
                         uint8_t red, uint8_t green, uint8_t blue, uint8_t alpha)
{
    sulfur_image_info info = {0};
    assert_int_equal(sulfur_image_get_info(image, &info), SULFUR_STATUS_SUCCESS);
    const uint8_t *pixel = image_pixels(image) + (size_t)y * info.stride + (size_t)x * 4U;
    if (pixel[0] != red || pixel[1] != green || pixel[2] != blue || pixel[3] != alpha) {
        fprintf(stderr, "pixel (%u,%u): %u,%u,%u,%u expected %u,%u,%u,%u\n",
            x, y, pixel[0], pixel[1], pixel[2], pixel[3], red, green, blue, alpha);
    }
    assert_int_equal(pixel[0], red);
    assert_int_equal(pixel[1], green);
    assert_int_equal(pixel[2], blue);
    assert_int_equal(pixel[3], alpha);
}

static void test_load_and_dimensions(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='1in' height='2in' "
        "viewBox='2 3 10 20'><rect id='shape' width='10' height='20'/></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_svg_info info = {0};
    assert_int_equal(sulfur_svg_get_info(svg, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.has_intrinsic_pixels);
    assert_true(info.intrinsic_pixel_width == 96.0);
    assert_true(info.intrinsic_pixel_height == 192.0);
    assert_true(info.has_viewbox);
    assert_true(info.viewbox.x == 2.0);
    assert_true(info.viewbox.y == 3.0);
    assert_true(info.aspect_ratio == 0.5);
    assert_int_equal(info.width.unit, SULFUR_SVG_UNIT_IN);
    bool exists = false;
    assert_int_equal(sulfur_svg_has_element(svg, "shape", &exists), SULFUR_STATUS_SUCCESS);
    assert_true(exists);
    assert_int_equal(sulfur_svg_has_element(svg, "missing", &exists), SULFUR_STATUS_SUCCESS);
    assert_false(exists);
    sulfur_svg_destroy(svg);

    sulfur_svg_config config;
    sulfur_svg_config_default(&config);
    config.dpi = 144.0;
    assert_int_equal(sulfur_svg_load_memory_config(markup, sizeof(markup) - 1U,
        &config, &svg), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_get_info(svg, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.intrinsic_pixel_width == 144.0);
    assert_true(info.intrinsic_pixel_height == 288.0);
    sulfur_svg_destroy(svg);

    const char viewbox[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 50'/>";
    assert_int_equal(sulfur_svg_load_memory(viewbox, sizeof(viewbox) - 1U, &svg),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_get_info(svg, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.requires_viewport);
    assert_false(info.has_intrinsic_pixels);
    assert_true(info.aspect_ratio == 2.0);
    sulfur_image *natural = NULL;
    assert_int_equal(sulfur_svg_rasterize_natural(svg, &natural), SULFUR_STATUS_INVALID_RANGE);
    sulfur_svg_destroy(svg);
}

static void test_loading_errors_and_file(void **state)
{
    (void)state;
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory(NULL, 0U, &svg), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_svg_load_string("", &svg), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_svg_load_string("<svg><bad", &svg), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(svg);
    sulfur_svg_config config;
    sulfur_svg_config_default(&config);
    config.max_source_bytes = 4U;
    assert_int_equal(sulfur_svg_load_memory_config("12345", 5U, &config, &svg),
                     SULFUR_STATUS_INVALID_RANGE);
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'>"
        "<rect width='4' height='4' fill='red'/></svg>";
    size_t markup_size = sizeof(markup) - 1U;
    char *unterminated = malloc(markup_size);
    assert_non_null(unterminated);
    memcpy(unterminated, markup, markup_size);
    assert_int_equal(sulfur_svg_load_memory(unterminated, markup_size, &svg),
                     SULFUR_STATUS_SUCCESS);
    free(unterminated);
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_svg_rasterize(svg, 4U, 4U, &image), SULFUR_STATUS_SUCCESS);
    assert_pixel(image, 2U, 2U, 255U, 0U, 0U, 255U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
    svg = NULL;
    char path[] = "/tmp/sulfur-svg-test-XXXXXX";
    int fd = mkstemp(path);
    assert_true(fd >= 0);
    assert_int_equal(write(fd, markup, sizeof(markup) - 1U), sizeof(markup) - 1U);
    assert_int_equal(close(fd), 0);
    assert_int_equal(sulfur_svg_load_file(path, &svg), SULFUR_STATUS_SUCCESS);
    assert_int_equal(unlink(path), 0);
    image = NULL;
    assert_int_equal(sulfur_svg_rasterize(svg, 8U, 8U, &image), SULFUR_STATUS_SUCCESS);
    assert_pixel(image, 4U, 4U, 255U, 0U, 0U, 255U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
    assert_int_equal(sulfur_svg_load_file(path, &svg), SULFUR_STATUS_INITIALIZATION_FAILED);
}

static void test_pixels_and_reuse(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 10 10'>"
        "<rect x='2' y='2' width='6' height='6' fill='#2080f0' "
        "fill-opacity='0.5'/></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory(markup, sizeof(markup) - 1U, &svg),
                     SULFUR_STATUS_SUCCESS);
    sulfur_image *small = NULL;
    sulfur_image *large = NULL;
    assert_int_equal(sulfur_svg_rasterize(svg, 10U, 10U, &small), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_rasterize(svg, 100U, 100U, &large), SULFUR_STATUS_SUCCESS);
    sulfur_svg_destroy(svg);
    sulfur_image_info info = {0};
    assert_int_equal(sulfur_image_get_info(small, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.stride, 40U);
    assert_int_equal(info.byte_count, 400U);
    assert_int_equal(info.pixel_format, SULFUR_IMAGE_RGBA8);
    assert_int_equal(info.alpha_mode, SULFUR_IMAGE_ALPHA_STRAIGHT);
    assert_pixel(small, 0U, 0U, 0U, 0U, 0U, 0U);
    const uint8_t *center = image_pixels(small) + 5U * info.stride + 5U * 4U;
    assert_true(center[0] >= 30U && center[0] <= 34U);
    assert_true(center[1] >= 126U && center[1] <= 130U);
    assert_true(center[2] >= 238U && center[2] <= 242U);
    assert_true(center[3] >= 127U && center[3] <= 129U);
    assert_int_equal(sulfur_image_get_info(large, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.width, 100U);
    assert_int_equal(info.height, 100U);
    sulfur_image_destroy(small);
    sulfur_image_destroy(large);
}

static void test_elements_styles_and_bounds(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
        "<rect id='left' x='0' y='0' width='20' height='100' fill='red'/>"
        "<rect id='right' class='themed' x='80' y='0' width='20' height='100' "
        "fill='blue'/></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_svg_rect bounds = {0};
    assert_int_equal(sulfur_svg_get_bounds(svg, "right", SULFUR_SVG_ELEMENT_LAYER,
        100U, 100U, &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.x >= 79.0 && bounds.x <= 81.0);
    assert_true(bounds.width >= 19.0 && bounds.width <= 21.0);
    sulfur_svg_raster_options options = {
        .width = 100U, .height = 100U,
        .element_id = "right", .element_mode = SULFUR_SVG_ELEMENT_LAYER,
    };
    sulfur_image *layer = NULL;
    assert_int_equal(sulfur_svg_rasterize_with_options(svg, &options, &layer),
                     SULFUR_STATUS_SUCCESS);
    assert_pixel(layer, 10U, 50U, 0U, 0U, 0U, 0U);
    assert_pixel(layer, 90U, 50U, 0U, 0U, 255U, 255U);
    sulfur_image_destroy(layer);
    options.width = 20U;
    options.height = 20U;
    options.element_mode = SULFUR_SVG_ELEMENT_ISOLATED;
    sulfur_image *isolated = NULL;
    assert_int_equal(sulfur_svg_rasterize_with_options(svg, &options, &isolated),
                     SULFUR_STATUS_SUCCESS);
    assert_pixel(isolated, 2U, 10U, 0U, 0U, 255U, 255U);
    sulfur_image_destroy(isolated);
    const char css[] = ".themed { fill: #00ff00 !important; }";
    assert_int_equal(sulfur_svg_set_stylesheet(svg, css, sizeof(css) - 1U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_rasterize_with_options(svg, &options, &isolated),
                     SULFUR_STATUS_SUCCESS);
    assert_pixel(isolated, 2U, 10U, 0U, 255U, 0U, 255U);
    sulfur_image_destroy(isolated);
    assert_int_equal(sulfur_svg_rasterize_with_options(svg,
        &(sulfur_svg_raster_options){.width = 20U, .height = 20U,
        .element_id = "missing"}, &isolated), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_svg_destroy(svg);
}

static void test_limits_and_background(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 4 4'/>";
    sulfur_svg_config config;
    sulfur_svg_config_default(&config);
    config.max_output_dimension = 8U;
    config.max_output_pixels = 16U;
    config.max_output_bytes = 64U;
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory_config(markup, sizeof(markup) - 1U,
        &config, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_svg_rasterize(svg, 9U, 1U, &image), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_svg_rasterize(svg, 8U, 8U, &image), SULFUR_STATUS_INVALID_RANGE);
    sulfur_svg_raster_options options = {
        .width = 4U, .height = 4U, .background_enabled = true,
        .background_rgba = {20U, 40U, 60U, 255U},
    };
    assert_int_equal(sulfur_svg_rasterize_with_options(svg, &options, &image),
                     SULFUR_STATUS_SUCCESS);
    assert_pixel(image, 2U, 2U, 20U, 40U, 60U, 255U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
}

static void test_external_resource_isolation(void **state)
{
    (void)state;
    const uint8_t red_png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
        0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
        0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x01,
        0x08, 0x06, 0x00, 0x00, 0x00, 0x1f, 0x15, 0xc4,
        0x89, 0x00, 0x00, 0x00, 0x0d, 0x49, 0x44, 0x41,
        0x54, 0x78, 0x9c, 0x63, 0xf8, 0xcf, 0xc0, 0xf0,
        0x1f, 0x00, 0x05, 0x00, 0x01, 0xff, 0x89, 0x99,
        0x3d, 0x1d, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45,
        0x4e, 0x44, 0xae, 0x42, 0x60, 0x82,
    };
    char path[] = "/tmp/sulfur-svg-resource-XXXXXX";
    int fd = mkstemp(path);
    assert_true(fd >= 0);
    assert_int_equal(write(fd, red_png, sizeof(red_png)), sizeof(red_png));
    assert_int_equal(close(fd), 0);
    char markup[512];
    int count = snprintf(markup, sizeof(markup),
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'>"
        "<image width='4' height='4' href='file://%s'/></svg>", path);
    assert_true(count > 0 && (size_t)count < sizeof(markup));
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_file(path, &svg), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_svg_rasterize(svg, 4U, 4U, &image), SULFUR_STATUS_SUCCESS);
    assert_pixel(image, 2U, 2U, 0U, 0U, 0U, 0U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
    char svg_path[] = "/tmp/sulfur-svg-document-XXXXXX";
    fd = mkstemp(svg_path);
    assert_true(fd >= 0);
    assert_int_equal(write(fd, markup, (size_t)count), count);
    assert_int_equal(close(fd), 0);
    assert_int_equal(sulfur_svg_load_file(svg_path, &svg), SULFUR_STATUS_SUCCESS);
    assert_int_equal(unlink(svg_path), 0);
    assert_int_equal(sulfur_svg_rasterize(svg, 4U, 4U, &image), SULFUR_STATUS_SUCCESS);
    assert_pixel(image, 2U, 2U, 0U, 0U, 0U, 0U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
    assert_int_equal(unlink(path), 0);

    const char embedded[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'>"
        "<image width='4' height='4' href='data:image/png;base64,"
        "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR4nGP4z8DwHwAFAAH/"
        "iZk9HQAAAABJRU5ErkJggg=='/></svg>";
    assert_int_equal(sulfur_svg_load_string(embedded, &svg), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_rasterize(svg, 4U, 4U, &image), SULFUR_STATUS_SUCCESS);
    assert_pixel(image, 2U, 2U, 255U, 0U, 0U, 255U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
}

static void test_composed_features(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20'>"
        "<defs><linearGradient id='gradient'><stop stop-color='#ff0000'/>"
        "<stop offset='1' stop-color='#0000ff'/></linearGradient>"
        "<clipPath id='clip'><rect x='0' y='0' width='10' height='20'/>"
        "</clipPath><mask id='mask'><rect width='20' height='20' fill='white'/>"
        "</mask></defs><g transform='translate(2 0)' clip-path='url(#clip)' "
        "mask='url(#mask)'><rect width='20' height='20' "
        "fill='url(#gradient)'/></g></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory(markup, sizeof(markup) - 1U, &svg),
                     SULFUR_STATUS_SUCCESS);
    sulfur_image *image = NULL;
    assert_int_equal(sulfur_svg_rasterize(svg, 20U, 20U, &image), SULFUR_STATUS_SUCCESS);
    const uint8_t *pixels = image_pixels(image);
    sulfur_image_info info = {0};
    assert_int_equal(sulfur_image_get_info(image, &info), SULFUR_STATUS_SUCCESS);
    const uint8_t *left = pixels + 10U * info.stride + 4U * 4U;
    const uint8_t *right = pixels + 10U * info.stride + 14U * 4U;
    assert_int_equal(left[3], 255U);
    assert_true(left[0] > left[2]);
    assert_int_equal(right[3], 0U);
    sulfur_image_destroy(image);
    sulfur_svg_destroy(svg);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_load_and_dimensions),
        cmocka_unit_test(test_loading_errors_and_file),
        cmocka_unit_test(test_pixels_and_reuse),
        cmocka_unit_test(test_elements_styles_and_bounds),
        cmocka_unit_test(test_limits_and_background),
        cmocka_unit_test(test_external_resource_isolation),
        cmocka_unit_test(test_composed_features),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
