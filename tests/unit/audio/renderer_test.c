#include <sulfur/audio.h>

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

enum {
    SAMPLE_RATE = 48000,
    BLOCK_FRAMES = 256,
};

static const double pi = 3.14159265358979323846;

static sulfur_audio_format planar_format(uint32_t channel_count)
{
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_PLANAR,
                                  .sample_rate = SAMPLE_RATE,
                                  .channel_count = channel_count};
    for (uint32_t channel = 0U; channel < channel_count; channel++) {
        format.channels[channel] = channel_count == 1U ? SULFUR_AUDIO_CHANNEL_FRONT_CENTER
                                                       : SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    }
    return format;
}

static sulfur_audio_layout standard_layout(sulfur_audio_standard_layout standard)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(standard, &layout), SULFUR_STATUS_SUCCESS);
    return layout;
}

static sulfur_audio_sound *samples_sound(const sulfur_audio_format *format, const float *samples, size_t frames)
{
    sulfur_audio_buffer_view view = {.format = *format, .frames = frames};
    for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
        view.planes[channel] = (void *)&samples[channel * frames];
    }
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static sulfur_audio_sound *impulse_sound(void)
{
    static float samples[1024];
    memset(samples, 0, sizeof(samples));
    samples[0] = 1.0f;
    sulfur_audio_format format = planar_format(1U);
    return samples_sound(&format, samples, 1024U);
}

typedef struct sine_generator {
    double frequency;
} sine_generator;

static sulfur_status generate_sine(void *user, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                   size_t *frames_generated)
{
    const sine_generator *sine = user;
    float *samples = destination->planes[0];
    for (size_t index = 0U; index < destination->frames; index++) {
        samples[index] = (float)sin(2.0 * pi * sine->frequency * (double)(frame + index) / SAMPLE_RATE);
    }
    *frames_generated = destination->frames;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_audio_sound *sine_sound(sine_generator *sine)
{
    sulfur_audio_format format = planar_format(1U);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create_generator(&format, generate_sine, sine, &sound),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static void render_planar(sulfur_audio_renderer *renderer, uint64_t frame, float *samples, size_t frames)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_renderer_get_layout(renderer, &layout), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE},
                                     .frames = frames};
    sulfur_audio_layout_fill_format(&layout, &view.format);
    for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
        view.planes[speaker] = &samples[speaker * frames];
    }
    assert_int_equal(sulfur_audio_renderer_render(renderer, frame, &view), SULFUR_STATUS_SUCCESS);
}

static double rising_crossing_rate(const float *samples, size_t frames)
{
    size_t first = 0U;
    size_t last = 0U;
    size_t crossings = 0U;
    for (size_t index = 1U; index < frames; index++) {
        if (samples[index - 1U] < 0.0f && samples[index] >= 0.0f) {
            if (crossings == 0U) {
                first = index;
            }
            last = index;
            crossings++;
        }
    }
    assert_true(crossings > 2U);
    return (double)(crossings - 1U) * SAMPLE_RATE / (double)(last - first);
}

static void test_motion_delays_by_distance(void **state)
{
    (void)state;
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_sound *click = impulse_sound();
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(click, &object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_polar left = {.azimuth_degrees = 30.0, .distance = 2.0};
    assert_int_equal(sulfur_audio_element_set_position(object, &left), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 2U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);

    sulfur_audio_motion motion;
    bool enabled = true;
    assert_int_equal(sulfur_audio_renderer_get_motion(renderer, &motion, &enabled), SULFUR_STATUS_SUCCESS);
    assert_false(enabled);
    assert_float_equal(motion.speed_of_sound, 343.0, 0.0);
    assert_float_equal(motion.doppler_factor, 1.0, 0.0);
    motion.speed_of_sound = SAMPLE_RATE / 50.0;
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &motion), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_motion(renderer, &motion, &enabled), SULFUR_STATUS_SUCCESS);
    assert_true(enabled);

    static float output[2 * BLOCK_FRAMES];
    render_planar(renderer, 0U, output, BLOCK_FRAMES);
    for (size_t frame = 0U; frame < BLOCK_FRAMES; frame++) {
        assert_float_equal(output[frame], frame == 100U ? 1.0f : 0.0f, 1e-6);
        assert_float_equal(output[BLOCK_FRAMES + frame], 0.0f, 1e-6);
    }

    motion.doppler_factor = 0.5;
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &motion), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(click, BLOCK_FRAMES), SULFUR_STATUS_SUCCESS);
    render_planar(renderer, BLOCK_FRAMES, output, BLOCK_FRAMES);
    for (size_t frame = 0U; frame < BLOCK_FRAMES; frame++) {
        assert_float_equal(output[frame], frame == 50U ? 1.0f : 0.0f, 1e-6);
    }

    assert_int_equal(sulfur_audio_renderer_disable_motion(renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(click, 2U * BLOCK_FRAMES), SULFUR_STATUS_SUCCESS);
    render_planar(renderer, 2U * BLOCK_FRAMES, output, BLOCK_FRAMES);
    assert_float_equal(output[0], 1.0f, 1e-6);

    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(click);
}

static double doppler_rate(double speed_ratio)
{
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sine_generator sine = {.frequency = 1000.0};
    sulfur_audio_sound *tone = sine_sound(&sine);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(tone, &object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_follows_sound(object, true), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_motion motion = sulfur_audio_motion_default();
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &motion), SULFUR_STATUS_SUCCESS);

    sulfur_audio_sound_spatial spatial;
    assert_int_equal(sulfur_audio_sound_get_spatial(tone, &spatial), SULFUR_STATUS_SUCCESS);
    spatial.min_front = spatial.min_back = 1000.0;
    spatial.max_front = spatial.max_back = 2000.0;
    double speed = speed_ratio * motion.speed_of_sound;
    double start = 100.0;
    enum { BLOCKS = 80 };
    static float output[2 * BLOCK_FRAMES];
    static float left[BLOCKS * BLOCK_FRAMES];
    for (size_t block = 0U; block < BLOCKS; block++) {
        double seconds = (double)((block + 1U) * BLOCK_FRAMES) / SAMPLE_RATE;
        double distance = start + speed * seconds;
        spatial.position[0] = -distance * 0.5;
        spatial.position[2] = -distance * 0.8660254037844386;
        assert_int_equal(sulfur_audio_sound_set_spatial(tone, &spatial), SULFUR_STATUS_SUCCESS);
        render_planar(renderer, block * BLOCK_FRAMES, output, BLOCK_FRAMES);
        memcpy(&left[block * BLOCK_FRAMES], output, BLOCK_FRAMES * sizeof(float));
    }
    double rate = rising_crossing_rate(&left[8U * BLOCK_FRAMES], (BLOCKS - 8U) * BLOCK_FRAMES);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(tone);
    return rate;
}

static void test_doppler_shift(void **state)
{
    (void)state;
    assert_float_equal(doppler_rate(0.1), 900.0, 2.0);
    assert_float_equal(doppler_rate(-0.1), 1100.0, 2.0);
    assert_float_equal(doppler_rate(0.0), 1000.0, 2.0);
    assert_float_equal(doppler_rate(-0.9), 1750.0, 3.0);
}

static void test_motion_contract(void **state)
{
    (void)state;
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 3U, &renderer), SULFUR_STATUS_SUCCESS);
    sulfur_audio_motion motion = sulfur_audio_motion_default();
    sulfur_audio_motion invalid = motion;
    invalid.speed_of_sound = 0.0;
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = motion;
    invalid.doppler_factor = -1.0;
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = motion;
    invalid.max_delay_seconds = NAN;
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_enable_motion(NULL, &motion), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_disable_motion(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    bool enabled = false;
    assert_int_equal(sulfur_audio_renderer_get_motion(renderer, NULL, &enabled), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_motion(renderer, &motion, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
#ifdef __linux__
    calloc_failure_countdown = 3U;
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &motion), SULFUR_STATUS_ALLOCATION_FAILED);
    calloc_failure_countdown = 0U;
    assert_int_equal(sulfur_audio_renderer_get_motion(renderer, &motion, &enabled), SULFUR_STATUS_SUCCESS);
    assert_false(enabled);
#endif

    sulfur_audio_sound *first = impulse_sound();
    sulfur_audio_sound *second = impulse_sound();
    sulfur_audio_element *near = NULL;
    sulfur_audio_element *far = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(first, &near), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_create_object_based(second, &far), SULFUR_STATUS_SUCCESS);
    sulfur_audio_polar left_near = {.azimuth_degrees = 30.0, .distance = 1.0};
    sulfur_audio_polar right_far = {.azimuth_degrees = -30.0, .distance = 1.5};
    assert_int_equal(sulfur_audio_element_set_position(near, &left_near), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_position(far, &right_far), SULFUR_STATUS_SUCCESS);
    motion.speed_of_sound = SAMPLE_RATE / 100.0;
    assert_int_equal(sulfur_audio_renderer_add(renderer, near), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_enable_motion(renderer, &motion), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, far), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_remove(renderer, near), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, near), SULFUR_STATUS_SUCCESS);
    static float output[2 * BLOCK_FRAMES];
    render_planar(renderer, 0U, output, BLOCK_FRAMES);
    assert_float_equal(output[100], 1.0f, 1e-6);
    assert_float_equal(output[BLOCK_FRAMES + 150], 1.0f, 1e-6);

    sulfur_audio_polar far_away = {.azimuth_degrees = 30.0, .distance = 1000.0};
    assert_int_equal(sulfur_audio_element_set_position(near, &far_away), SULFUR_STATUS_SUCCESS);
    render_planar(renderer, BLOCK_FRAMES, output, BLOCK_FRAMES);
    assert_int_equal(sulfur_audio_renderer_disable_motion(renderer), SULFUR_STATUS_SUCCESS);

    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(far);
    sulfur_audio_element_destroy(near);
    sulfur_audio_sound_destroy(second);
    sulfur_audio_sound_destroy(first);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_motion_delays_by_distance),
        cmocka_unit_test(test_doppler_shift),
        cmocka_unit_test(test_motion_contract),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
