#include <sulfur/audio/ambisonics.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>

static const double pi = 3.14159265358979323846;

static double radians(double degrees)
{
    return degrees * pi / 180.0;
}

static void test_channel_numbering(void **state)
{
    (void)state;
    uint32_t count = 0U;
    uint32_t order = 0U;
    int32_t degree = 0;
    for (uint32_t expected = 0U; expected <= SULFUR_AUDIO_AMBISONICS_MAX_ORDER; expected++) {
        assert_int_equal(sulfur_audio_ambisonics_channel_count(expected, &count), SULFUR_STATUS_SUCCESS);
        assert_int_equal(count, (expected + 1U) * (expected + 1U));
        assert_int_equal(sulfur_audio_ambisonics_order_from_channels(count, &order), SULFUR_STATUS_SUCCESS);
        assert_int_equal(order, expected);
    }
    assert_int_equal(sulfur_audio_ambisonics_channel_count(8U, &count), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_order_from_channels(5U, &order), SULFUR_STATUS_UNSUPPORTED);
    for (uint32_t channel = 0U; channel < SULFUR_AUDIO_MAX_CHANNELS; channel++) {
        assert_int_equal(sulfur_audio_ambisonics_component(channel, &order, &degree), SULFUR_STATUS_SUCCESS);
        assert_int_equal(order, (uint32_t)floor(sqrt((double)channel)));
        assert_int_equal(degree, (int32_t)channel - (int32_t)(order * (order + 1U)));
    }
    assert_int_equal(sulfur_audio_ambisonics_component(64U, &order, &degree), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_encoding(void **state)
{
    (void)state;
    float coefficients[SULFUR_AUDIO_MAX_CHANNELS];
    double azimuth = 40.0;
    double elevation = 25.0;
    assert_int_equal(sulfur_audio_ambisonics_encode(2U, SULFUR_AUDIO_AMBISONICS_SN3D, azimuth, elevation,
                                                    coefficients),
                     SULFUR_STATUS_SUCCESS);
    double a = radians(azimuth);
    double e = radians(elevation);
    double root3 = sqrt(3.0);
    double expected[9] = {
        1.0,
        sin(a) * cos(e),
        sin(e),
        cos(a) * cos(e),
        root3 / 2.0 * cos(e) * cos(e) * sin(2.0 * a),
        root3 / 2.0 * sin(2.0 * e) * sin(a),
        (3.0 * sin(e) * sin(e) - 1.0) / 2.0,
        root3 / 2.0 * sin(2.0 * e) * cos(a),
        root3 / 2.0 * cos(e) * cos(e) * cos(2.0 * a),
    };
    for (uint32_t channel = 0U; channel < 9U; channel++) {
        assert_float_equal(coefficients[channel], expected[channel], 1e-6);
    }
    float full[SULFUR_AUDIO_MAX_CHANNELS];
    assert_int_equal(sulfur_audio_ambisonics_encode(7U, SULFUR_AUDIO_AMBISONICS_N3D, azimuth, elevation, full),
                     SULFUR_STATUS_SUCCESS);
    for (uint32_t channel = 0U; channel < 9U; channel++) {
        float gain = 0.0f;
        assert_int_equal(sulfur_audio_ambisonics_normalization_gain(channel, SULFUR_AUDIO_AMBISONICS_SN3D,
                                                                    SULFUR_AUDIO_AMBISONICS_N3D, &gain),
                         SULFUR_STATUS_SUCCESS);
        assert_float_equal(full[channel], coefficients[channel] * gain, 1e-5);
        assert_int_equal(sulfur_audio_ambisonics_normalization_gain(channel, SULFUR_AUDIO_AMBISONICS_N3D,
                                                                    SULFUR_AUDIO_AMBISONICS_SN3D, &gain),
                         SULFUR_STATUS_SUCCESS);
        assert_float_equal(full[channel] * gain, coefficients[channel], 1e-5);
    }
    assert_int_equal(sulfur_audio_ambisonics_encode(8U, SULFUR_AUDIO_AMBISONICS_SN3D, 0.0, 0.0, coefficients),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_encode(1U, (sulfur_audio_ambisonics_normalization)0, 0.0, 0.0,
                                                    coefficients),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_encode(1U, SULFUR_AUDIO_AMBISONICS_SN3D, NAN, 0.0, coefficients),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_orthogonality(void **state)
{
    (void)state;
    enum { RINGS = 90, SEGMENTS = 180 };
    static double products[SULFUR_AUDIO_MAX_CHANNELS][SULFUR_AUDIO_MAX_CHANNELS];
    memset(products, 0, sizeof(products));
    double total_weight = 0.0;
    for (uint32_t ring = 0U; ring < RINGS; ring++) {
        double elevation = -90.0 + 180.0 * ((double)ring + 0.5) / RINGS;
        double weight = cos(radians(elevation));
        for (uint32_t segment = 0U; segment < SEGMENTS; segment++) {
            double azimuth = 360.0 * (double)segment / SEGMENTS;
            float coefficients[SULFUR_AUDIO_MAX_CHANNELS];
            sulfur_audio_ambisonics_encode(7U, SULFUR_AUDIO_AMBISONICS_N3D, azimuth, elevation, coefficients);
            for (uint32_t row = 0U; row < SULFUR_AUDIO_MAX_CHANNELS; row++) {
                for (uint32_t column = 0U; column < SULFUR_AUDIO_MAX_CHANNELS; column++) {
                    products[row][column] += weight * coefficients[row] * coefficients[column];
                }
            }
            total_weight += weight;
        }
    }
    for (uint32_t row = 0U; row < SULFUR_AUDIO_MAX_CHANNELS; row++) {
        for (uint32_t column = 0U; column < SULFUR_AUDIO_MAX_CHANNELS; column++) {
            assert_float_equal(products[row][column] / total_weight, row == column ? 1.0 : 0.0, 2e-3);
        }
    }
}

static sulfur_quatd axis_angle(double x, double y, double z, double degrees)
{
    double length = sqrt(x * x + y * y + z * z);
    double half = radians(degrees) / 2.0;
    return (sulfur_quatd){.x = x / length * sin(half), .y = y / length * sin(half), .z = z / length * sin(half),
                          .w = cos(half)};
}

static void listener_direction(double azimuth, double elevation, sulfur_vec3d *direction)
{
    double a = radians(azimuth);
    double e = radians(elevation);
    *direction = sulfur_vec3d_make(-sin(a) * cos(e), sin(e), -cos(a) * cos(e));
}

static void polar_of(sulfur_vec3d direction, double *azimuth, double *elevation)
{
    *azimuth = atan2(-direction.x, -direction.z) * 180.0 / pi;
    *elevation = asin(fmax(-1.0, fmin(1.0, direction.y))) * 180.0 / pi;
}

static void test_rotation(void **state)
{
    (void)state;
    sulfur_audio_ambisonics_rotation rotation;
    assert_int_equal(sulfur_audio_ambisonics_rotation_create(1U, axis_angle(0.0, 1.0, 0.0, 90.0), &rotation),
                     SULFUR_STATUS_SUCCESS);
    float front[SULFUR_AUDIO_MAX_CHANNELS];
    float turned[SULFUR_AUDIO_MAX_CHANNELS];
    sulfur_audio_ambisonics_encode(1U, SULFUR_AUDIO_AMBISONICS_SN3D, 0.0, 0.0, front);
    assert_int_equal(sulfur_audio_ambisonics_rotate(&rotation, front, turned), SULFUR_STATUS_SUCCESS);
    assert_float_equal(turned[0], 1.0f, 1e-6);
    assert_float_equal(turned[1], 1.0f, 1e-6);
    assert_float_equal(turned[2], 0.0f, 1e-6);
    assert_float_equal(turned[3], 0.0f, 1e-6);

    const sulfur_quatd orientations[] = {
        axis_angle(0.0, 1.0, 0.0, 37.0),
        axis_angle(1.0, 0.0, 0.0, -64.0),
        axis_angle(0.3, -0.8, 0.5, 123.0),
        axis_angle(-0.7, 0.2, 0.9, 250.0),
    };
    const double directions[][2] = {{0.0, 0.0}, {75.0, 20.0}, {-140.0, -35.0}, {10.0, 80.0}};
    for (size_t turn = 0U; turn < sizeof(orientations) / sizeof(orientations[0]); turn++) {
        assert_int_equal(sulfur_audio_ambisonics_rotation_create(7U, orientations[turn], &rotation),
                         SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < sizeof(directions) / sizeof(directions[0]); index++) {
            sulfur_vec3d source;
            sulfur_vec3d moved;
            listener_direction(directions[index][0], directions[index][1], &source);
            sulfur_quatd_rotate_vec3(orientations[turn], source, &moved);
            double azimuth = 0.0;
            double elevation = 0.0;
            polar_of(moved, &azimuth, &elevation);
            float original[SULFUR_AUDIO_MAX_CHANNELS];
            float expected[SULFUR_AUDIO_MAX_CHANNELS];
            sulfur_audio_ambisonics_encode(7U, SULFUR_AUDIO_AMBISONICS_SN3D, directions[index][0],
                                           directions[index][1], original);
            sulfur_audio_ambisonics_encode(7U, SULFUR_AUDIO_AMBISONICS_SN3D, azimuth, elevation, expected);
            assert_int_equal(sulfur_audio_ambisonics_rotate(&rotation, original, turned), SULFUR_STATUS_SUCCESS);
            for (uint32_t channel = 0U; channel < SULFUR_AUDIO_MAX_CHANNELS; channel++) {
                assert_float_equal(turned[channel], expected[channel], 2e-4);
            }
        }
    }

    float planes[4][3];
    for (uint32_t channel = 0U; channel < 4U; channel++) {
        for (uint32_t frame = 0U; frame < 3U; frame++) {
            planes[channel][frame] = front[channel];
        }
    }
    sulfur_audio_buffer_view field = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                 .layout = SULFUR_AUDIO_PLANAR,
                                                 .sample_rate = 48000U,
                                                 .channel_count = 4U},
                                      .planes = {planes[0], planes[1], planes[2], planes[3]},
                                      .frames = 3U};
    assert_int_equal(sulfur_audio_ambisonics_rotation_create(1U, axis_angle(0.0, 1.0, 0.0, -90.0), &rotation),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_ambisonics_rotate_view(&rotation, &field), SULFUR_STATUS_SUCCESS);
    assert_float_equal(planes[1][2], -1.0f, 1e-6);
    assert_float_equal(planes[3][2], 0.0f, 1e-6);
    field.format.channel_count = 3U;
    assert_int_equal(sulfur_audio_ambisonics_rotate_view(&rotation, &field), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_ambisonics_rotate(&rotation, front, front), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_rotation_create(1U, (sulfur_quatd){0}, &rotation),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_rotation_create(8U, sulfur_quatd_identity(), &rotation),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_scene_based_elements(void **state)
{
    (void)state;
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_PLANAR,
                                  .sample_rate = 48000U,
                                  .channel_count = 16U};
    static float samples[16 * 8];
    memset(samples, 0, sizeof(samples));
    sulfur_audio_buffer_view view = {.format = format, .frames = 8U};
    for (uint32_t channel = 0U; channel < 16U; channel++) {
        view.planes[channel] = &samples[channel * 8U];
    }
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);

    sulfur_audio_element *element = NULL;
    assert_int_equal(sulfur_audio_element_create_scene_based(sound, SULFUR_AUDIO_AMBISONICS_N3D, &element),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_element_kind kind;
    assert_int_equal(sulfur_audio_element_get_kind(element, &kind), SULFUR_STATUS_SUCCESS);
    assert_int_equal(kind, SULFUR_AUDIO_ELEMENT_SCENE_BASED);
    uint32_t order = 0U;
    sulfur_audio_ambisonics_normalization normalization = SULFUR_AUDIO_AMBISONICS_SN3D;
    assert_int_equal(sulfur_audio_element_get_ambisonics(element, &order, &normalization), SULFUR_STATUS_SUCCESS);
    assert_int_equal(order, 3U);
    assert_int_equal(normalization, SULFUR_AUDIO_AMBISONICS_N3D);
    sulfur_quatd orientation;
    assert_int_equal(sulfur_audio_element_get_orientation(element, &orientation), SULFUR_STATUS_SUCCESS);
    assert_float_equal(orientation.w, 1.0, 0.0);
    assert_int_equal(sulfur_audio_element_set_orientation(element, (sulfur_quatd){.y = 2.0}), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_get_orientation(element, &orientation), SULFUR_STATUS_SUCCESS);
    assert_float_equal(orientation.y, 1.0, 1e-12);
    assert_int_equal(sulfur_audio_element_set_orientation(element, (sulfur_quatd){0}),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_polar position = {.distance = 1.0};
    assert_int_equal(sulfur_audio_element_set_position(element, &position), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_element_set_follows_sound(element, true), SULFUR_STATUS_UNSUPPORTED);

    sulfur_audio_element *channels = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(sound, &channels), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_element_create_scene_based(sound, (sulfur_audio_ambisonics_normalization)9,
                                                             &channels),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(channels);
    assert_int_equal(sulfur_audio_element_create_channel_based(sound, &channels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_get_ambisonics(channels, &order, &normalization), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_element_get_orientation(channels, &orientation), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_element_destroy(channels);
    sulfur_audio_element_destroy(element);
    sulfur_audio_sound_destroy(sound);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_channel_numbering),
        cmocka_unit_test(test_encoding),
        cmocka_unit_test(test_orthogonality),
        cmocka_unit_test(test_rotation),
        cmocka_unit_test(test_scene_based_elements),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
