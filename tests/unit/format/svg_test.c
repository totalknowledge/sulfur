#define _POSIX_C_SOURCE 200809L

#include <stdarg.h>
#include <stddef.h>
#include <setjmp.h>
#include <cmocka.h>

#include <sulfur/format/svg.h>
#include <sulfur/math/geometry.h>
#include <sulfur/math/transform.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void test_dimensions_and_nodes(void **state)
{
    (void)state;
    const char markup[] =
        "<s:svg xmlns:s='http://www.w3.org/2000/svg' width='2in' "
        "height='1in' viewBox='0 0 200 100'>"
        "<s:g id='group'><s:rect id='shape' x='10' y='20' "
        "width='30' height='40'/></s:g></s:svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory(markup, sizeof(markup) - 1U,
        &svg), SULFUR_STATUS_SUCCESS);
    sulfur_svg_information info = {0};
    assert_int_equal(sulfur_svg_get_information(svg, &info), SULFUR_STATUS_SUCCESS);
    assert_true(info.has_intrinsic_pixels);
    assert_true(info.intrinsic_pixel_width == 192.0);
    assert_true(info.intrinsic_pixel_height == 96.0);
    assert_true(info.has_viewbox);
    assert_true(info.aspect_ratio == 2.0);
    bool exists = false;
    assert_int_equal(sulfur_svg_has_element(svg, "shape", &exists),
        SULFUR_STATUS_SUCCESS);
    assert_true(exists);
    const sulfur_svg_node *root = sulfur_svg_root(svg);
    assert_string_equal(sulfur_svg_node_name(root), "svg");
    const sulfur_svg_node *shape = sulfur_svg_find_element(svg, "shape");
    assert_string_equal(sulfur_svg_node_name(shape), "rect");
    assert_string_equal(sulfur_svg_node_attribute(shape, "width"), "30");
    assert_null(sulfur_svg_node_next(shape));
    sulfur_svg_destroy(svg);
}

static void test_image_decoders(void **state)
{
    (void)state;
    const uint8_t png[] = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
        0, 0, 0, 13, 'I','H','D','R', 0,0,0,2, 0,0,0,1, 1,3,0,0,0, 0xce,0xec,0xed,0xc9,
        0, 0, 0, 6, 'P','L','T','E', 255,0,0, 0,255,0, 0xd2,0x87,0xef,0x71,
        0, 0, 0, 2, 't','R','N','S', 0,128, 0x9b,0x2b,0x4e,0x18,
        0, 0, 0, 10, 'I','D','A','T', 0x78,0x9c,0x63,0x70,0,0,0,0x42,0,0x41,
        0x29,0x37,0xf4,0xef, 0,0,0,0,'I','E','N','D',0xae,0x42,0x60,0x82,
    };
    const uint8_t bad_adler[] = {
        0, 0, 0, 10, 'I','D','A','T', 0x78,0x9c,0x63,0x70,0,0,0,0x42,0,0,
        0x28,0xec,0x85,0xe9,
    };
    const uint8_t extra_deflate_byte[] = {
        0, 0, 0, 11, 'I','D','A','T', 0x78,0x9c,0x63,0x70,0,0,0,0,0x42,0,0x41,
        0x48,0x24,0xe1,0xca,
    };
    const uint8_t palette_pixels[] = {255, 0, 0, 0, 0, 255, 0, 128};
    sulfur_image *image = NULL;
    const uint8_t *pixels = NULL;
    sulfur_image_information info;
    assert_int_equal(sulfur_image_decode_memory(png, sizeof(png), 2, 2, &image),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_information(image, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.byte_count, sizeof(palette_pixels));
    assert_int_equal(info.alpha_mode, SULFUR_IMAGE_ALPHA_STRAIGHT);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, palette_pixels, sizeof(palette_pixels));
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory(png, sizeof(png), 1, 2, &image),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_image_decode_memory(png, sizeof(png), 2, 1, &image),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_image_decode_memory(png, sizeof(png) - 1U, 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    uint8_t modified[sizeof(png) + 1U];
    memcpy(modified, png, sizeof(png));
    modified[50] ^= 1U;
    assert_int_equal(sulfur_image_decode_memory(modified, sizeof(png), 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(modified + 33U, png + 51U, 14U);
    memcpy(modified + 47U, png + 33U, 18U);
    assert_int_equal(sulfur_image_decode_memory(modified, sizeof(png), 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(modified, png, 65U);
    memcpy(modified + 65U, bad_adler, sizeof(bad_adler));
    memcpy(modified + 87U, png + 87U, 12U);
    assert_int_equal(sulfur_image_decode_memory(modified, sizeof(png), 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(modified + 65U, extra_deflate_byte, sizeof(extra_deflate_byte));
    memcpy(modified + 88U, png + 87U, 12U);
    assert_int_equal(sulfur_image_decode_memory(modified, sizeof(modified), 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);

    const uint8_t bmp[58] = {
        [0]='B', [1]='M', [2]=58, [10]=54, [14]=40, [18]=1, [22]=1,
        [26]=1, [28]=24, [54]=3, [55]=2, [56]=1,
    };
    const uint8_t color[] = {1, 2, 3, 255};
    assert_int_equal(sulfur_image_decode_memory(bmp, sizeof(bmp), 0, 0, &image),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(pixels, color, sizeof(color));
    sulfur_image_destroy(image);
    assert_int_equal(sulfur_image_decode_memory(bmp, sizeof(bmp) - 1U, 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    const char invalid_pnm[] = "P6\n1x 1\n255\n\1\2\3";
    assert_int_equal(sulfur_image_decode_memory(invalid_pnm, sizeof(invalid_pnm) - 1U,
        0, 0, &image), SULFUR_STATUS_INVALID_ARGUMENT);
    const char overflow_pnm[] = "P6\n4294967295 4294967295\n255\n";
    assert_int_equal(sulfur_image_decode_memory(overflow_pnm, sizeof(overflow_pnm) - 1U,
        UINT32_MAX, UINT64_MAX, &image), SULFUR_STATUS_INVALID_RANGE);
    const char *data_uris[] = {
        "data:image/x-portable-pixmap,P6%0A1%201%0A255%0A%01%02%03",
        "data:image/x-portable-pixmap;base64,UDYKMSAxCjI1NQoBAgM=",
    };
    for (size_t i = 0U; i < sizeof(data_uris) / sizeof(data_uris[0]); ++i) {
        assert_int_equal(sulfur_image_decode_data_uri(data_uris[i], 0, 0, &image),
            SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_image_get_pixels(image, &pixels), SULFUR_STATUS_SUCCESS);
        assert_memory_equal(pixels, color, sizeof(color));
        sulfur_image_destroy(image);
    }
    assert_int_equal(sulfur_image_decode_data_uri("data:;base64,Zg=", 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_image_decode_data_uri("data:,%Q0", 0, 0, &image),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(image);
}

static void test_cpu_curve_and_stroke_geometry(void **state)
{
    (void)state;
    sulfur_vec2d cubics[12];
    size_t segments = 0U;
    assert_int_equal(sulfur_arc_to_cubics_f64((sulfur_vec2d){0, 0}, 5, 3, 0,
        false, true, (sulfur_vec2d){10, 0}, cubics, &segments), SULFUR_STATUS_SUCCESS);
    assert_int_equal(segments, 2U);
    assert_true(fabs(cubics[2].x - 5.0) < 1e-9 && fabs(cubics[2].y + 3.0) < 1e-9);
    assert_true(fabs(cubics[5].x - 10.0) < 1e-9 && fabs(cubics[5].y) < 1e-9);
    const double identity[] = {1, 0, 0, 1, 0, 0};
    const double scaled[] = {16, 0, 0, 16, 0, 0};
    size_t counts[2];
    for (size_t i = 0U; i < 2U; ++i) {
        sulfur_vec2d *points = NULL;
        size_t count = 0U, capacity = 0U;
        assert_int_equal(sulfur_bezier_cubic_flatten_f64(
            (sulfur_vec2d){0, 0}, (sulfur_vec2d){0, 10}, (sulfur_vec2d){10, 10},
            (sulfur_vec2d){10, 0}, i == 0U ? identity : scaled, 0.25,
            &points, &count, &capacity, 1024U), SULFUR_STATUS_SUCCESS);
        assert_true(count > 0U && points[count - 1U].x == 10.0);
        counts[i] = count;
        free(points);
    }
    assert_true(counts[1] > counts[0]);
    sulfur_vec2d line[] = {{0, 0}, {10, 0}};
    const sulfur_contour_f64 contour = {.points = line, .count = 2U};
    const double dash[] = {3, 2};
    const sulfur_stroke_style_f64 style = {
        .width = 2.0, .miter_limit = 4.0, .cap = SULFUR_LINE_CAP_ROUND,
        .join = SULFUR_LINE_JOIN_ROUND, .dash_array = dash, .dash_count = 2U,
        .tolerance = 0.05,
    };
    sulfur_contour_f64 *outline = NULL;
    size_t count = 0U;
    assert_int_equal(sulfur_stroke_expand_contours_f64(
        &contour, 1U, &style, &outline, &count, 1024U), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_point_in_contours_f64((sulfur_vec2d){-0.5, 0}, outline, count, false));
    assert_false(sulfur_point_in_contours_f64((sulfur_vec2d){4, 0.5}, outline, count, false));
    sulfur_contours_free_f64(outline, count);
}

static void test_svg_path_cascade_and_reference(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
        "<style>g { --op:.8 } g > path[data-name~='ink']{fill-opacity:var(--op)}"
        "#donut {fill-rule:evenodd}</style>"
        "<defs><symbol id='tile' viewBox='0 0 20 20'><rect width='20' height='20'/></symbol></defs>"
        "<g><path id='donut' data-name='ink art' d='M0 0h40v40H0z M10 10 l20 0 v20 h-20Z'/>"
        "<path id='curves' d='M0 50 C5 50 7 50 10 50 S15 50 20 50 q5 0 10 0 t10 0"
        " a5 3 0 0 1 10 0' fill='none' stroke='red' stroke-width='2'/>"
        "<use id='placed' href='#tile' x='50' y='10' width='40' height='20'/></g></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    bool hit = false;
    assert_int_equal(sulfur_svg_hit_test(svg, "donut", 100, 100, 5, 5, 160, &hit),
        SULFUR_STATUS_SUCCESS);
    assert_true(hit);
    assert_int_equal(sulfur_svg_hit_test(svg, "donut", 100, 100, 20, 20, 0, &hit),
        SULFUR_STATUS_SUCCESS);
    assert_false(hit);
    sulfur_svg_rect bounds;
    assert_int_equal(sulfur_svg_get_bounds(svg, "placed", SULFUR_SVG_ELEMENT_LAYER, 100, 100,
        &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.x == 60.0 && bounds.y == 10.0 && bounds.width == 20.0 && bounds.height == 20.0);
    assert_int_equal(sulfur_svg_get_bounds(svg, "curves", SULFUR_SVG_ELEMENT_LAYER, 100, 100,
        &bounds), SULFUR_STATUS_SUCCESS);
    assert_true(bounds.x == 0.0 && bounds.y <= 47.0 && bounds.width >= 50.0);
    uint64_t revision = sulfur_svg_revision(svg);
    const char override[] = "#donut {fill-rule:nonzero; fill-opacity:.25}";
    assert_int_equal(sulfur_svg_set_stylesheet(svg, override, sizeof(override) - 1U),
        SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_svg_revision(svg) != revision);
    assert_int_equal(sulfur_svg_hit_test(svg, "donut", 100, 100, 20, 20, 32, &hit),
        SULFUR_STATUS_SUCCESS);
    assert_true(hit);
    const char unsupported[] = "#donut {mix-blend-mode:multiply}";
    assert_int_equal(sulfur_svg_set_stylesheet(svg, unsupported, sizeof(unsupported) - 1U),
        SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_svg_hit_test(svg, "donut", 100, 100, 5, 5, 0, &hit),
        SULFUR_STATUS_UNSUPPORTED);
    assert_non_null(strstr(sulfur_svg_last_diagnostic(svg), "mix-blend-mode"));
    sulfur_svg_destroy(svg);
}

static void test_security_and_limits(void **state)
{
    (void)state;
    sulfur_svg *svg = NULL;
    const char doctype[] = "<!DOCTYPE svg [<!ENTITY item 'unsafe'>]>"
        "<svg xmlns='http://www.w3.org/2000/svg'>&item;</svg>";
    assert_int_equal(sulfur_svg_load_string(doctype, &svg),
        SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(svg);
    const char nested[] = "<svg xmlns='http://www.w3.org/2000/svg'>"
        "<g><rect id='shape' width='1' height='1'/></g></svg>";
    sulfur_svg_configuration config;
    sulfur_svg_configuration_default(&config);
    config.max_xml_depth = 2U;
    assert_int_equal(sulfur_svg_load_memory_configuration(nested,
        sizeof(nested) - 1U, &config, &svg), SULFUR_STATUS_INVALID_RANGE);
    assert_null(svg);
    config.max_xml_depth = 3U;
    assert_int_equal(sulfur_svg_load_memory_configuration(nested,
        sizeof(nested) - 1U, &config, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_svg_destroy(svg);
    config.max_source_bytes = 4U;
    assert_int_equal(sulfur_svg_load_memory_configuration(nested,
        sizeof(nested) - 1U, &config, &svg), SULFUR_STATUS_INVALID_RANGE);
    assert_null(svg);
}

static void test_file_and_source_lifetime(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' width='4' height='4'>"
        "<rect id='red' width='4' height='4' fill='red'/></svg>";
    size_t length = sizeof(markup) - 1U;
    char *bytes = malloc(length);
    assert_non_null(bytes);
    memcpy(bytes, markup, length);
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory(bytes, length, &svg),
        SULFUR_STATUS_SUCCESS);
    free(bytes);
    assert_string_equal(sulfur_svg_node_attribute(
        sulfur_svg_find_element(svg, "red"), "fill"), "red");
    sulfur_svg_destroy(svg);
    char path[] = "/tmp/sulfur-svg-test-XXXXXX";
    int fd = mkstemp(path);
    assert_true(fd >= 0);
    assert_int_equal(write(fd, markup, length), length);
    assert_int_equal(close(fd), 0);
    assert_int_equal(sulfur_svg_load_file(path, &svg), SULFUR_STATUS_SUCCESS);
    assert_int_equal(unlink(path), 0);
    assert_non_null(sulfur_svg_find_element(svg, "red"));
    sulfur_svg_destroy(svg);
    assert_int_equal(sulfur_svg_load_file(path, &svg),
        SULFUR_STATUS_INITIALIZATION_FAILED);
}

static void test_bounds_styles_and_output_limits(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 100'>"
        "<rect id='left' width='20' height='100'/>"
        "<rect id='right' class='themed' x='80' width='20' "
        "height='100' fill='blue'/></svg>";
    sulfur_svg_configuration config;
    sulfur_svg_configuration_default(&config);
    config.max_output_dimension = 8U;
    config.max_output_pixels = 16U;
    config.max_output_bytes = 64U;
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory_configuration(markup,
        sizeof(markup) - 1U, &config, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_svg_rect bounds = {0};
    assert_int_equal(sulfur_svg_get_bounds(svg, "right",
        SULFUR_SVG_ELEMENT_LAYER, 100U, 100U, &bounds),
        SULFUR_STATUS_SUCCESS);
    assert_true(fabs(bounds.x - 80.0) < 0.001);
    assert_true(fabs(bounds.width - 20.0) < 0.001);
    assert_int_equal(sulfur_svg_get_bounds(svg, "right",
        SULFUR_SVG_ELEMENT_ISOLATED, 0U, 0U, &bounds),
        SULFUR_STATUS_SUCCESS);
    assert_true(bounds.x == 80.0 && bounds.width == 20.0);
    assert_int_equal(sulfur_svg_validate_output(svg, 9U, 1U),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_svg_validate_output(svg, 8U, 8U),
        SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_svg_validate_output(svg, 4U, 4U),
        SULFUR_STATUS_SUCCESS);
    const char css[] = ".themed { fill: #00ff00 !important; }";
    assert_int_equal(sulfur_svg_set_stylesheet(svg, css,
        sizeof(css) - 1U), SULFUR_STATUS_SUCCESS);
    assert_string_equal(sulfur_svg_stylesheet(svg), css);
    sulfur_svg_destroy(svg);
}

static void test_gradient_hit_testing_without_graphics(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 60 20'>"
        "<defs><linearGradient id='g' x2='50%' spreadMethod='reflect'>"
        "<stop stop-opacity='0'/><stop offset='1'/></linearGradient></defs>"
        "<rect id='r' width='30' height='20' transform='translate(12 0)' fill='url(#g)'/>"
        "</svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    const double coordinates[] = {13, 24, 30, 41};
    const bool expected[] = {false, true, true, false};
    for (size_t i = 0U; i < sizeof(expected) / sizeof(expected[0]); ++i) {
        bool hit = !expected[i];
        assert_int_equal(sulfur_svg_hit_test(svg, "r", 60.0, 20.0,
            coordinates[i], 10.0, 127U, &hit), SULFUR_STATUS_SUCCESS);
        assert_int_equal(hit, expected[i]);
    }
    sulfur_svg_destroy(svg);
}

static void test_hit_testing_without_graphics(void **state)
{
    (void)state;
    const char markup[] =
        "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 100 40'>"
        "<circle id='disc' cx='50' cy='20' r='18' fill='white'/></svg>";
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_string(markup, &svg), SULFUR_STATUS_SUCCESS);
    bool inside = true;
    assert_int_equal(sulfur_svg_hit_test(svg, NULL, 100.0, 40.0,
        1.0, 1.0, 128U, &inside), SULFUR_STATUS_SUCCESS);
    assert_false(inside);
    assert_int_equal(sulfur_svg_hit_test(svg, "disc", 100.0, 40.0,
        50.0, 20.0, 128U, &inside), SULFUR_STATUS_SUCCESS);
    assert_true(inside);
    sulfur_svg_destroy(svg);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_dimensions_and_nodes),
        cmocka_unit_test(test_image_decoders),
        cmocka_unit_test(test_cpu_curve_and_stroke_geometry),
        cmocka_unit_test(test_svg_path_cascade_and_reference),
        cmocka_unit_test(test_security_and_limits),
        cmocka_unit_test(test_file_and_source_lifetime),
        cmocka_unit_test(test_bounds_styles_and_output_limits),
        cmocka_unit_test(test_hit_testing_without_graphics),
        cmocka_unit_test(test_gradient_hit_testing_without_graphics),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
