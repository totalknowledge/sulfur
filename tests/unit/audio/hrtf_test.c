#include <sulfur/audio/hrtf.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>

#ifdef __linux__
static unsigned calloc_failure_countdown;

void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (calloc_failure_countdown > 0U && --calloc_failure_countdown == 0U) {
        return NULL;
    }
    return __real_calloc(count, size);
}
#endif

enum { RESPONSE_FRAMES = 256 };

static const double pi = 3.14159265358979323846;

static double energy(const float *response, size_t frames)
{
    double total = 0.0;
    for (size_t frame = 0U; frame < frames; frame++) {
        total += (double)response[frame] * response[frame];
    }
    return total;
}

static double high_energy(const float *response, size_t frames)
{
    double total = 0.0;
    for (size_t frame = 1U; frame < frames; frame++) {
        double difference = (double)response[frame] - response[frame - 1U];
        total += difference * difference;
    }
    return total;
}

static int32_t lag_of(const float *first, const float *second, size_t frames)
{
    int32_t best_lag = 0;
    double best = -INFINITY;
    for (int32_t lag = -64; lag <= 64; lag++) {
        double sum = 0.0;
        for (size_t frame = 0U; frame < frames; frame++) {
            int64_t other = (int64_t)frame + lag;
            if (other >= 0 && other < (int64_t)frames) {
                sum += (double)first[frame] * second[other];
            }
        }
        if (sum > best) {
            best = sum;
            best_lag = lag;
        }
    }
    return best_lag;
}

static void test_spherical_head(void **state)
{
    (void)state;
    sulfur_audio_spherical_head head = sulfur_audio_spherical_head_default();
    assert_float_equal(head.head_radius_meters, 0.0875, 0.0);
    sulfur_audio_hrtf *hrtf = NULL;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&head, 48000U, &hrtf), SULFUR_STATUS_SUCCESS);
    sulfur_audio_hrtf_information info;
    assert_int_equal(sulfur_audio_hrtf_get_information(hrtf, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.sample_rate, 48000U);
    assert_int_equal(info.response_frames, RESPONSE_FRAMES);
    assert_true(info.measurement_count > 500U);

    static float left[RESPONSE_FRAMES];
    static float right[RESPONSE_FRAMES];
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 90.0, 0.0, left, right, RESPONSE_FRAMES),
                     SULFUR_STATUS_SUCCESS);
    double expected_lag = head.head_radius_meters / head.speed_of_sound *
                          (1.0 + 170.0 * pi / 180.0 - pi / 2.0 - (1.0 - cos(10.0 * pi / 180.0))) * 48000.0;
    assert_float_equal((double)lag_of(left, right, RESPONSE_FRAMES), expected_lag, 2.0);
    assert_true(energy(left, RESPONSE_FRAMES) > energy(right, RESPONSE_FRAMES));
    assert_true(10.0 * log10(high_energy(left, RESPONSE_FRAMES) / high_energy(right, RESPONSE_FRAMES)) > 10.0);

    static float mirrored_left[RESPONSE_FRAMES];
    static float mirrored_right[RESPONSE_FRAMES];
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, -90.0, 0.0, mirrored_left, mirrored_right,
                                                   RESPONSE_FRAMES),
                     SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < RESPONSE_FRAMES; frame++) {
        assert_float_equal(mirrored_right[frame], left[frame], 1e-5);
        assert_float_equal(mirrored_left[frame], right[frame], 1e-5);
    }

    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 0.0, 0.0, left, right, RESPONSE_FRAMES),
                     SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < RESPONSE_FRAMES; frame++) {
        assert_float_equal(left[frame], right[frame], 1e-5);
    }
    static float raised[RESPONSE_FRAMES];
    static float raised_right[RESPONSE_FRAMES];
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 0.0, 40.0, raised, raised_right, RESPONSE_FRAMES),
                     SULFUR_STATUS_SUCCESS);
    double difference = 0.0;
    for (size_t frame = 0U; frame < RESPONSE_FRAMES; frame++) {
        difference += fabs((double)raised[frame] - left[frame]);
    }
    assert_true(difference > 0.1);

    sulfur_audio_polar direction;
    const float *measured_left = NULL;
    const float *measured_right = NULL;
    assert_int_equal(sulfur_audio_hrtf_get_measurement(hrtf, 0U, &direction, &measured_left, &measured_right),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(direction.elevation_degrees, -80.0, 0.0);
    assert_non_null(measured_left);
    assert_int_equal(sulfur_audio_hrtf_get_measurement(hrtf, info.measurement_count, &direction, &measured_left,
                                                       &measured_right),
                     SULFUR_STATUS_INVALID_RANGE);
    sulfur_audio_hrtf_destroy(hrtf);

    sulfur_audio_hrtf *faster = NULL;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&head, 96000U, &faster), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_hrtf_get_information(faster, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.response_frames, 512U);
    sulfur_audio_hrtf_destroy(faster);

    sulfur_audio_spherical_head invalid = head;
    invalid.head_radius_meters = 0.0;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&invalid, 48000U, &hrtf),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(hrtf);
    invalid = head;
    invalid.shadow_angle_degrees = 45.0;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&invalid, 48000U, &hrtf),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&head, 1000U, &hrtf), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_measured_set(void **state)
{
    (void)state;
    enum { FRAMES = 32 };
    static float left[2 * FRAMES];
    static float right[2 * FRAMES];
    memset(left, 0, sizeof(left));
    memset(right, 0, sizeof(right));
    left[3] = 1.0f;
    right[10] = 0.5f;
    left[FRAMES + 10] = 0.5f;
    right[FRAMES + 3] = 1.0f;
    const sulfur_audio_polar directions[2] = {{90.0, 0.0, 1.0}, {-90.0, 0.0, 1.0}};
    sulfur_audio_hrir_set_description desc = {48000U, 2U, FRAMES, directions, left, right};
    sulfur_audio_hrtf *hrtf = NULL;
    assert_int_equal(sulfur_audio_hrtf_create(&desc, &hrtf), SULFUR_STATUS_SUCCESS);

    float heard_left[FRAMES];
    float heard_right[FRAMES];
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 90.0, 0.0, heard_left, heard_right, FRAMES),
                     SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        assert_float_equal(heard_left[frame], left[frame], 1e-6);
        assert_float_equal(heard_right[frame], right[frame], 1e-6);
    }
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 0.0, 0.0, heard_left, heard_right, FRAMES),
                     SULFUR_STATUS_SUCCESS);
    double sum = 0.0;
    double centroid = 0.0;
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        sum += heard_left[frame];
        centroid += (double)frame * heard_left[frame];
    }
    assert_float_equal(sum, 0.75, 1e-5);
    assert_float_equal(centroid / sum, 6.5, 0.1);

    float shorter_left[4];
    float shorter_right[4];
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 90.0, 0.0, shorter_left, shorter_right, 4U),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(shorter_left[3], 1.0f, 1e-6);

    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, NAN, 0.0, heard_left, heard_right, FRAMES),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 0.0, 0.0, NULL, heard_right, FRAMES),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 0.0, 0.0, heard_left, heard_right, 0U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_hrtf_destroy(hrtf);

    sulfur_audio_hrir_set_description invalid = desc;
    invalid.response_frames = SULFUR_AUDIO_HRIR_MAX_FRAMES + 1U;
    assert_int_equal(sulfur_audio_hrtf_create(&invalid, &hrtf), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = desc;
    invalid.directions = NULL;
    assert_int_equal(sulfur_audio_hrtf_create(&invalid, &hrtf), SULFUR_STATUS_INVALID_ARGUMENT);
    const sulfur_audio_polar steep[2] = {{90.0, 95.0, 1.0}, {-90.0, 0.0, 1.0}};
    invalid = desc;
    invalid.directions = steep;
    assert_int_equal(sulfur_audio_hrtf_create(&invalid, &hrtf), SULFUR_STATUS_INVALID_ARGUMENT);
    left[5] = NAN;
    assert_int_equal(sulfur_audio_hrtf_create(&desc, &hrtf), SULFUR_STATUS_INVALID_ARGUMENT);
    left[5] = 0.0f;
    assert_int_equal(sulfur_audio_hrtf_create(&desc, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
#ifdef __linux__
    for (unsigned failure = 1U; failure <= 7U; failure++) {
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_hrtf_create(&desc, &hrtf), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(hrtf);
    }
    calloc_failure_countdown = 0U;
#endif
    sulfur_audio_hrtf_information info;
    assert_int_equal(sulfur_audio_hrtf_get_information(NULL, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_hrtf_destroy(NULL);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_spherical_head),
        cmocka_unit_test(test_measured_set),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
