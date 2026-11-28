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
    sulfur_svg_info info = {0};
    assert_int_equal(sulfur_svg_get_info(svg, &info), SULFUR_STATUS_SUCCESS);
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
    sulfur_svg_config config;
    sulfur_svg_config_default(&config);
    config.max_xml_depth = 2U;
    assert_int_equal(sulfur_svg_load_memory_config(nested,
        sizeof(nested) - 1U, &config, &svg), SULFUR_STATUS_INVALID_RANGE);
    assert_null(svg);
    config.max_xml_depth = 3U;
    assert_int_equal(sulfur_svg_load_memory_config(nested,
        sizeof(nested) - 1U, &config, &svg), SULFUR_STATUS_SUCCESS);
    sulfur_svg_destroy(svg);
    config.max_source_bytes = 4U;
    assert_int_equal(sulfur_svg_load_memory_config(nested,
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
    sulfur_svg_config config;
    sulfur_svg_config_default(&config);
    config.max_output_dimension = 8U;
    config.max_output_pixels = 16U;
    config.max_output_bytes = 64U;
    sulfur_svg *svg = NULL;
    assert_int_equal(sulfur_svg_load_memory_config(markup,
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
        cmocka_unit_test(test_security_and_limits),
        cmocka_unit_test(test_file_and_source_lifetime),
        cmocka_unit_test(test_bounds_styles_and_output_limits),
        cmocka_unit_test(test_hit_testing_without_graphics),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
