#include <sulfur/audio/reverb.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cmocka.h>

enum { SAMPLE_RATE = 48000, FRAMES = SAMPLE_RATE * 2 };

static float left[FRAMES];
static float right[FRAMES];

static sulfur_audio_buffer_view stereo_view(void)
{
    return (sulfur_audio_buffer_view){.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                 .layout = SULFUR_AUDIO_PLANAR,
                                                 .sample_rate = SAMPLE_RATE,
                                                 .channel_count = 2U,
                                                 .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
                                                              SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
                                      .planes = {left, right},
                                      .frames = FRAMES};
}

static double window_energy(size_t first, size_t last)
{
    double energy = 0.0;
    for (size_t frame = first; frame < last; frame++) {
        energy += (double)left[frame] * left[frame] + (double)right[frame] * right[frame];
    }
    return energy;
}

static double measured_decay(const sulfur_audio_reverb_description *desc)
{
    sulfur_audio_reverb *reverb = NULL;
    assert_int_equal(sulfur_audio_reverb_create(desc, 2U, SAMPLE_RATE, &reverb), SULFUR_STATUS_SUCCESS);
    memset(left, 0, sizeof(left));
    memset(right, 0, sizeof(right));
    left[0] = 1.0f;
    right[0] = 1.0f;
    sulfur_audio_buffer_view view = stereo_view();
    assert_int_equal(sulfur_audio_reverb_process(reverb, &view), SULFUR_STATUS_SUCCESS);
    sulfur_audio_reverb_destroy(reverb);
    double early = window_energy(SAMPLE_RATE / 5U, 2U * SAMPLE_RATE / 5U);
    double late = window_energy(3U * SAMPLE_RATE / 5U, 4U * SAMPLE_RATE / 5U);
    double decibels_per_second = 10.0 * log10(early / late) / 0.4;
    return 60.0 / decibels_per_second;
}

static void test_decay_follows_reverberation_time(void **state)
{
    (void)state;
    sulfur_audio_reverb_description desc = sulfur_audio_reverb_description_default();
    desc.dry = 0.0f;
    desc.wet = 1.0f;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        desc.decay_seconds[band] = 1.0;
    }
    double uniform = measured_decay(&desc);
    assert_true(fabs(uniform - 1.0) < 0.2);
    for (uint32_t band = 3U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        desc.decay_seconds[band] = 0.3;
    }
    assert_true(measured_decay(&desc) < uniform);
}

static void test_dry_path_and_pre_delay(void **state)
{
    (void)state;
    sulfur_audio_reverb_description desc = sulfur_audio_reverb_description_default();
    desc.pre_delay_seconds = 0.1;
    sulfur_audio_reverb *reverb = NULL;
    assert_int_equal(sulfur_audio_reverb_create(&desc, 2U, SAMPLE_RATE, &reverb), SULFUR_STATUS_SUCCESS);
    memset(left, 0, sizeof(left));
    memset(right, 0, sizeof(right));
    left[0] = 1.0f;
    sulfur_audio_buffer_view view = stereo_view();
    assert_int_equal(sulfur_audio_reverb_process(reverb, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(left[0], 1.0f, 1e-6);
    for (size_t frame = 1U; frame < SAMPLE_RATE / 10U; frame++) {
        assert_float_equal(left[frame], 0.0f, 0.0f);
        assert_float_equal(right[frame], 0.0f, 0.0f);
    }
    assert_true(window_energy(SAMPLE_RATE / 10U, SAMPLE_RATE) > 0.0);

    desc.wet = 0.0f;
    desc.dry = 0.5f;
    assert_int_equal(sulfur_audio_reverb_set_description(reverb, &desc), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_reverb_reset(reverb), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        left[frame] = (float)sin(0.01 * (double)frame);
        right[frame] = 0.25f;
    }
    assert_int_equal(sulfur_audio_reverb_process(reverb, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(left[1000], 0.5f * (float)sin(10.0), 1e-6);
    assert_float_equal(right[1000], 0.125f, 1e-6);

    desc.size = 2.0;
    assert_int_equal(sulfur_audio_reverb_set_description(reverb, &desc), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_reverb_description current;
    assert_int_equal(sulfur_audio_reverb_get_description(reverb, &current), SULFUR_STATUS_SUCCESS);
    assert_float_equal(current.size, 1.0, 0.0);
    view.format.channel_count = 1U;
    assert_int_equal(sulfur_audio_reverb_process(reverb, &view), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_reverb_destroy(reverb);
}

static void test_room_and_contract(void **state)
{
    (void)state;
    const double seconds[SULFUR_AUDIO_ACOUSTIC_BANDS] = {1.2, 1.1, 1.0, 0.9, 0.8, 0.7};
    sulfur_audio_reverb_description desc;
    assert_int_equal(sulfur_audio_reverb_description_from_room(seconds, 1000.0, &desc), SULFUR_STATUS_SUCCESS);
    assert_float_equal(desc.size, 1.0, 1e-9);
    assert_float_equal(desc.pre_delay_seconds, 10.0 / 343.0, 1e-9);
    assert_float_equal(desc.decay_seconds[5], 0.7, 0.0);
    assert_int_equal(sulfur_audio_reverb_description_from_room(seconds, 0.0, &desc), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_reverb *reverb = NULL;
    desc.decay_seconds[0] = 0.0;
    assert_int_equal(sulfur_audio_reverb_create(&desc, 2U, SAMPLE_RATE, &reverb), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(reverb);
    desc = sulfur_audio_reverb_description_default();
    desc.pre_delay_seconds = 1.0;
    assert_int_equal(sulfur_audio_reverb_create(&desc, 2U, SAMPLE_RATE, &reverb), SULFUR_STATUS_INVALID_ARGUMENT);
    desc = sulfur_audio_reverb_description_default();
    assert_int_equal(sulfur_audio_reverb_create(&desc, 0U, SAMPLE_RATE, &reverb), SULFUR_STATUS_INVALID_ARGUMENT);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_decay_follows_reverberation_time),
        cmocka_unit_test(test_dry_path_and_pre_delay),
        cmocka_unit_test(test_room_and_contract),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
