#include <sulfur/audio/acoustics.h>
#include <sulfur/audio/ambisonics.h>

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

static void assert_speaker(const sulfur_audio_layout *layout, uint32_t index, sulfur_audio_channel channel,
                           double azimuth, double elevation)
{
    assert_int_equal(layout->speakers[index].channel, channel);
    assert_float_equal(layout->speakers[index].azimuth_degrees, azimuth, 0.0);
    assert_float_equal(layout->speakers[index].elevation_degrees, elevation, 0.0);
}

static uint32_t speaker_index(const sulfur_audio_layout *layout, sulfur_audio_channel channel)
{
    for (uint32_t index = 0U; index < layout->speaker_count; index++) {
        if (layout->speakers[index].channel == channel) {
            return index;
        }
    }
    fail();
    return 0U;
}

static void pan_gains(sulfur_audio_standard_layout standard, double azimuth, double elevation,
                      float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    sulfur_audio_layout layout = standard_layout(standard);
    assert_int_equal(sulfur_audio_layout_pan(&layout, azimuth, elevation, gains), SULFUR_STATUS_SUCCESS);
    double power = 0.0;
    for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
        power += (double)gains[speaker] * gains[speaker];
    }
    assert_float_equal(power, 1.0, 1e-5);
}

static void test_immersive_layouts(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_9_1_6);
    assert_int_equal(layout.speaker_count, 16U);
    assert_speaker(&layout, 0U, SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE, 60.0, 0.0);
    assert_speaker(&layout, 6U, SULFUR_AUDIO_CHANNEL_FRONT_LEFT, 30.0, 0.0);
    assert_speaker(&layout, 15U, SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT, -90.0, 30.0);
    layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_5_4);
    assert_int_equal(layout.speaker_count, 17U);
    assert_speaker(&layout, 10U, SULFUR_AUDIO_CHANNEL_TOP_CENTER, 0.0, 90.0);
    assert_speaker(&layout, 16U, SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT, -135.0, -30.0);
    layout = standard_layout(SULFUR_AUDIO_LAYOUT_22_2);
    assert_int_equal(layout.speaker_count, 24U);
    assert_speaker(&layout, 9U, SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2, 0.0, 0.0);
    assert_speaker(&layout, 21U, SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER, 0.0, -30.0);
    assert_true(sulfur_audio_layout_is_low_frequency(&layout.speakers[3]));
    assert_true(sulfur_audio_layout_is_low_frequency(&layout.speakers[9]));

    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_INTERLEAVED,
                                  .sample_rate = SAMPLE_RATE};
    assert_int_equal(sulfur_audio_layout_fill_format(&layout, &format), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_format_validate(&format), SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout round_trip;
    assert_int_equal(sulfur_audio_layout_from_format(&format, &round_trip), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(&round_trip.speakers, &layout.speakers, layout.speaker_count * sizeof(layout.speakers[0]));

    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    pan_gains(SULFUR_AUDIO_LAYOUT_22_2, 0.0, -30.0, gains);
    assert_float_equal(gains[21], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_22_2, 0.0, 90.0, gains);
    assert_float_equal(gains[15], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_5_4, 135.0, -30.0, gains);
    assert_float_equal(gains[15], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_5_4, 135.0, -60.0, gains);
    assert_float_equal(gains[15], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_5_4, 135.0, -15.0, gains);
    assert_float_equal(gains[6], 0.70710678f, 1e-5);
    assert_float_equal(gains[15], 0.70710678f, 1e-5);
}

static void test_frontal_height_layers(void **state)
{
    (void)state;
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_2, 45.0, 30.0, gains);
    assert_float_equal(gains[8], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_2, -30.0, 30.0, gains);
    assert_float_equal(gains[8] * gains[8] + gains[9] * gains[9], 1.0f, 1e-5);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_2, 180.0, 30.0, gains);
    assert_float_equal(gains[6], 0.70710678f, 1e-5);
    assert_float_equal(gains[7], 0.70710678f, 1e-5);
    assert_float_equal(gains[8], 0.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_2, 135.0, 30.0, gains);
    double top = (double)gains[8] * gains[8] + (double)gains[9] * gains[9];
    double expected_elevation = 30.0 * (1.0 - 90.0 / 135.0);
    assert_float_equal(top, pow(sin(expected_elevation / 30.0 * pi / 2.0), 2.0), 1e-5);
    assert_float_equal(gains[6], cos(expected_elevation / 30.0 * pi / 2.0), 1e-5);
    pan_gains(SULFUR_AUDIO_LAYOUT_7_1_4, 135.0, 30.0, gains);
    assert_float_equal(gains[10], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_22_2, 180.0, -30.0, gains);
    assert_float_equal(gains[8], 1.0f, 1e-6);
    pan_gains(SULFUR_AUDIO_LAYOUT_22_2, 180.0, 90.0, gains);
    assert_float_equal(gains[15], 1.0f, 1e-6);
}

static void test_height_downmix(void **state)
{
    (void)state;
    sulfur_audio_layout source_layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    sulfur_audio_layout target_layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_2);
    static float samples[12 * 1024];
    for (uint32_t channel = 0U; channel < 12U; channel++) {
        for (size_t frame = 0U; frame < 1024U; frame++) {
            samples[channel * 1024U + frame] = (float)(channel + 1U) / 16.0f;
        }
    }
    sulfur_audio_format format = planar_format(12U);
    assert_int_equal(sulfur_audio_layout_fill_format(&source_layout, &format), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *bed = samples_sound(&format, samples, 1024U);
    sulfur_audio_element *element = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(bed, &element), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&target_layout, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, element), SULFUR_STATUS_SUCCESS);
    static float output[10 * BLOCK_FRAMES];
    render_planar(renderer, 0U, output, BLOCK_FRAMES);
    for (uint32_t speaker = 0U; speaker < 8U; speaker++) {
        assert_float_equal(output[speaker * BLOCK_FRAMES], (float)(speaker + 1U) / 16.0f, 1e-6);
    }
    assert_float_equal(output[8U * BLOCK_FRAMES], (9.0f + 0.707f * 11.0f) / 16.0f, 1e-6);
    assert_float_equal(output[9U * BLOCK_FRAMES], (10.0f + 0.707f * 12.0f) / 16.0f, 1e-6);
    sulfur_audio_renderer_destroy(renderer);

    sulfur_audio_layout tall = standard_layout(SULFUR_AUDIO_LAYOUT_22_2);
    static float tall_samples[24 * 1024];
    memset(tall_samples, 0, sizeof(tall_samples));
    uint32_t second_bass = speaker_index(&tall, SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2);
    uint32_t bottom = speaker_index(&tall, SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER);
    for (size_t frame = 0U; frame < 1024U; frame++) {
        tall_samples[second_bass * 1024U + frame] = 0.25f;
        tall_samples[bottom * 1024U + frame] = 0.5f;
    }
    sulfur_audio_format tall_format = planar_format(24U);
    assert_int_equal(sulfur_audio_layout_fill_format(&tall, &tall_format), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *tall_bed = samples_sound(&tall_format, tall_samples, 1024U);
    sulfur_audio_element *tall_element = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(tall_bed, &tall_element), SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout seven = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    assert_int_equal(sulfur_audio_renderer_create(&seven, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, tall_element), SULFUR_STATUS_SUCCESS);
    static float seven_output[12 * BLOCK_FRAMES];
    render_planar(renderer, 0U, seven_output, BLOCK_FRAMES);
    assert_float_equal(seven_output[2U * BLOCK_FRAMES], 0.5f, 1e-6);
    assert_float_equal(seven_output[3U * BLOCK_FRAMES], 0.25f, 1e-6);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(tall_element);
    sulfur_audio_sound_destroy(tall_bed);
    sulfur_audio_element_destroy(element);
    sulfur_audio_sound_destroy(bed);
}

static void decoded_energy(const sulfur_audio_layout *layout, const float *matrix, uint32_t order, double azimuth,
                           double elevation, double *energy, double direction[3])
{
    uint32_t channel_count = (order + 1U) * (order + 1U);
    float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
    assert_int_equal(sulfur_audio_ambisonics_encode(order, SULFUR_AUDIO_AMBISONICS_SN3D, azimuth, elevation,
                                                    harmonics),
                     SULFUR_STATUS_SUCCESS);
    *energy = 0.0;
    direction[0] = direction[1] = direction[2] = 0.0;
    for (uint32_t speaker = 0U; speaker < layout->speaker_count; speaker++) {
        double gain = 0.0;
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            gain += (double)matrix[speaker * channel_count + channel] * harmonics[channel];
        }
        double power = gain * gain;
        double a = layout->speakers[speaker].azimuth_degrees * pi / 180.0;
        double e = layout->speakers[speaker].elevation_degrees * pi / 180.0;
        *energy += power;
        direction[0] += power * cos(a) * cos(e);
        direction[1] += power * sin(a) * cos(e);
        direction[2] += power * sin(e);
    }
}

static void test_ambisonic_decoder(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    static float matrix[12 * 64];
    assert_int_equal(sulfur_audio_ambisonics_decoder_matrix(&layout, 3U, matrix, 12U * 16U), SULFUR_STATUS_SUCCESS);
    for (uint32_t channel = 0U; channel < 16U; channel++) {
        assert_float_equal(matrix[3U * 16U + channel], 0.0f, 0.0f);
    }
    double lowest = 1e9;
    double highest = 0.0;
    for (double azimuth = -180.0; azimuth < 180.0; azimuth += 15.0) {
        for (double elevation = 0.0; elevation <= 60.0; elevation += 15.0) {
            double energy = 0.0;
            double direction[3];
            decoded_energy(&layout, matrix, 3U, azimuth, elevation, &energy, direction);
            lowest = fmin(lowest, energy);
            highest = fmax(highest, energy);
            double a = azimuth * pi / 180.0;
            double e = elevation * pi / 180.0;
            double length = sqrt(direction[0] * direction[0] + direction[1] * direction[1] +
                                 direction[2] * direction[2]);
            double cosine = (direction[0] * cos(a) * cos(e) + direction[1] * sin(a) * cos(e) +
                             direction[2] * sin(e)) /
                            length;
            assert_true(cosine > cos(25.0 * pi / 180.0));
        }
    }
    assert_true(10.0 * log10(highest / lowest) < 3.0);

    double energy = 0.0;
    double direction[3];
    decoded_energy(&layout, matrix, 3U, 30.0, 0.0, &energy, direction);
    float largest = 0.0f;
    uint32_t loudest = 0U;
    float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
    sulfur_audio_ambisonics_encode(3U, SULFUR_AUDIO_AMBISONICS_SN3D, 30.0, 0.0, harmonics);
    for (uint32_t speaker = 0U; speaker < 12U; speaker++) {
        float gain = 0.0f;
        for (uint32_t channel = 0U; channel < 16U; channel++) {
            gain += matrix[speaker * 16U + channel] * harmonics[channel];
        }
        if (gain > largest) {
            largest = gain;
            loudest = speaker;
        }
    }
    assert_int_equal(loudest, 0U);

    assert_int_equal(sulfur_audio_ambisonics_decoder_matrix(&layout, 3U, matrix, 12U * 16U - 1U),
                     SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_ambisonics_decoder_matrix(&layout, 8U, matrix, 12U * 81U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_decoder_matrix(NULL, 1U, matrix, 64U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_ambisonics_decoder_matrix(&layout, 1U, NULL, 64U), SULFUR_STATUS_INVALID_ARGUMENT);
}

static sulfur_audio_sound *encoded_sound(uint32_t order, sulfur_audio_ambisonics_normalization normalization,
                                         double azimuth, double elevation, float level)
{
    uint32_t channel_count = (order + 1U) * (order + 1U);
    float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
    assert_int_equal(sulfur_audio_ambisonics_encode(order, normalization, azimuth, elevation, harmonics),
                     SULFUR_STATUS_SUCCESS);
    static float samples[SULFUR_AUDIO_MAX_CHANNELS * 1024];
    for (uint32_t channel = 0U; channel < channel_count; channel++) {
        for (size_t frame = 0U; frame < 1024U; frame++) {
            samples[channel * 1024U + frame] = level * harmonics[channel];
        }
    }
    sulfur_audio_format format = planar_format(channel_count);
    for (uint32_t channel = 0U; channel < channel_count; channel++) {
        format.channels[channel] = SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    }
    return samples_sound(&format, samples, 1024U);
}

static uint32_t loudest_speaker(const float *output, uint32_t speaker_count, size_t frame)
{
    uint32_t loudest = 0U;
    for (uint32_t speaker = 1U; speaker < speaker_count; speaker++) {
        if (fabsf(output[speaker * BLOCK_FRAMES + frame]) > fabsf(output[loudest * BLOCK_FRAMES + frame])) {
            loudest = speaker;
        }
    }
    return loudest;
}

static void test_scene_rendering(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    sulfur_audio_sound *front = encoded_sound(3U, SULFUR_AUDIO_AMBISONICS_SN3D, 0.0, 0.0, 0.5f);
    sulfur_audio_sound *front_n3d = encoded_sound(3U, SULFUR_AUDIO_AMBISONICS_N3D, 0.0, 0.0, 0.5f);
    sulfur_audio_element *field = NULL;
    sulfur_audio_element *field_n3d = NULL;
    assert_int_equal(sulfur_audio_element_create_scene_based(front, SULFUR_AUDIO_AMBISONICS_SN3D, &field),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_create_scene_based(front_n3d, SULFUR_AUDIO_AMBISONICS_N3D, &field_n3d),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    sulfur_audio_renderer *other = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 2U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 2U, &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, field), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(other, field_n3d), SULFUR_STATUS_SUCCESS);
    static float output[12 * BLOCK_FRAMES];
    static float compared[12 * BLOCK_FRAMES];
    render_planar(renderer, 0U, output, BLOCK_FRAMES);
    render_planar(other, 0U, compared, BLOCK_FRAMES);
    assert_int_equal(loudest_speaker(output, 12U, 0U), 2U);
    for (size_t index = 0U; index < 12U * BLOCK_FRAMES; index++) {
        assert_float_equal(output[index], compared[index], 1e-5);
    }

    sulfur_quatd left_turn = {.y = sin(pi / 4.0), .w = cos(pi / 4.0)};
    assert_int_equal(sulfur_audio_element_set_orientation(field, left_turn), SULFUR_STATUS_SUCCESS);
    render_planar(renderer, BLOCK_FRAMES, output, BLOCK_FRAMES);
    assert_int_equal(loudest_speaker(output, 12U, BLOCK_FRAMES - 1U), 4U);
    assert_int_equal(loudest_speaker(output, 12U, 0U), 2U);
    render_planar(renderer, 2U * BLOCK_FRAMES, output, BLOCK_FRAMES);
    assert_int_equal(loudest_speaker(output, 12U, 0U), 4U);
    assert_float_equal(output[3U * BLOCK_FRAMES], 0.0f, 0.0f);
    sulfur_audio_renderer_destroy(other);
    sulfur_audio_renderer_destroy(renderer);

    sulfur_audio_sound *omni = encoded_sound(0U, SULFUR_AUDIO_AMBISONICS_SN3D, 0.0, 0.0, 0.5f);
    sulfur_audio_element *omni_field = NULL;
    assert_int_equal(sulfur_audio_element_create_scene_based(omni, SULFUR_AUDIO_AMBISONICS_SN3D, &omni_field),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout surround = standard_layout(SULFUR_AUDIO_LAYOUT_5_1);
    assert_int_equal(sulfur_audio_renderer_create(&surround, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, omni_field), SULFUR_STATUS_SUCCESS);
    static float surround_output[6 * BLOCK_FRAMES];
    render_planar(renderer, 0U, surround_output, BLOCK_FRAMES);
    double total = 0.0;
    for (uint32_t speaker = 0U; speaker < 6U; speaker++) {
        float sample = surround_output[speaker * BLOCK_FRAMES];
        total += (double)sample * sample;
        assert_true(speaker == 3U ? sample == 0.0f : sample > 0.0f);
    }
    assert_float_equal(total, 0.25, 1e-4);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(omni_field);
    sulfur_audio_sound_destroy(omni);
    sulfur_audio_element_destroy(field_n3d);
    sulfur_audio_element_destroy(field);
    sulfur_audio_sound_destroy(front_n3d);
    sulfur_audio_sound_destroy(front);
}

static sulfur_audio_element *followed_object(sulfur_audio_sound **sound, const float *samples, size_t frames)
{
    sulfur_audio_format format = planar_format(1U);
    *sound = samples_sound(&format, samples, frames);
    sulfur_audio_sound_spatial spatial;
    assert_int_equal(sulfur_audio_sound_get_spatial(*sound, &spatial), SULFUR_STATUS_SUCCESS);
    spatial.position[0] = 1.0;
    spatial.position[1] = 0.0;
    spatial.position[2] = 0.0;
    assert_int_equal(sulfur_audio_sound_set_spatial(*sound, &spatial), SULFUR_STATUS_SUCCESS);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(*sound, &object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_follows_sound(object, true), SULFUR_STATUS_SUCCESS);
    return object;
}

static sulfur_audio_buffer_view stereo_view(float *samples, size_t frames)
{
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE},
                                     .planes = {samples, samples + frames},
                                     .frames = frames};
    sulfur_audio_layout_fill_format(&stereo, &view.format);
    return view;
}

static void test_multiple_listeners(void **state)
{
    (void)state;
    enum { FRAMES = 1000 };
    static float samples[FRAMES];
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        samples[frame] = (float)sin(0.05 * (double)frame);
    }
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_sound *shared_sound = NULL;
    sulfur_audio_sound *solo_sound = NULL;
    sulfur_audio_element *shared = followed_object(&shared_sound, samples, FRAMES);
    sulfur_audio_element *solo = followed_object(&solo_sound, samples, FRAMES);
    sulfur_audio_listener turned = sulfur_audio_listener_default();
    turned.orientation = (sulfur_quatd){.y = 1.0, .w = 0.0};
    sulfur_audio_renderer *facing = NULL;
    sulfur_audio_renderer *behind = NULL;
    sulfur_audio_renderer *reference = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 1U, &facing), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 1U, &behind), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 1U, &reference), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_listener(behind, &turned), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(facing, shared), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(behind, shared), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(reference, solo), SULFUR_STATUS_SUCCESS);

    sulfur_audio_renderer_group *group = NULL;
    assert_int_equal(sulfur_audio_renderer_group_create(2U, 1U, &group), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_group_add(group, facing), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_group_add(group, facing), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_group_add(group, behind), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_group_add(group, reference), SULFUR_STATUS_RESOURCE_BUSY);
    size_t count = 0U;
    assert_int_equal(sulfur_audio_renderer_group_count(group, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 2U);

    static float heard[2][2 * FRAMES];
    static float expected[2 * FRAMES];
    sulfur_audio_buffer_view destinations[2] = {stereo_view(heard[0], FRAMES), stereo_view(heard[1], FRAMES)};
    sulfur_audio_buffer_view short_views[2] = {stereo_view(heard[0], FRAMES), stereo_view(heard[1], FRAMES / 2U)};
    assert_int_equal(sulfur_audio_renderer_group_render(group, 0U, short_views), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_group_render(group, 0U, destinations), SULFUR_STATUS_SUCCESS);
    render_planar(reference, 0U, expected, FRAMES);
    double facing_left = 0.0;
    double facing_right = 0.0;
    double behind_left = 0.0;
    double behind_right = 0.0;
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        assert_float_equal(heard[0][frame], expected[frame], 1e-6);
        assert_float_equal(heard[0][FRAMES + frame], expected[FRAMES + frame], 1e-6);
        facing_left += (double)heard[0][frame] * heard[0][frame];
        facing_right += (double)heard[0][FRAMES + frame] * heard[0][FRAMES + frame];
        behind_left += (double)heard[1][frame] * heard[1][frame];
        behind_right += (double)heard[1][FRAMES + frame] * heard[1][FRAMES + frame];
    }
    assert_true(facing_right > 100.0 * facing_left);
    assert_true(behind_left > 100.0 * behind_right);
    assert_float_equal(facing_right, behind_left, 1e-3);

    sulfur_audio_sound *other_sound = NULL;
    sulfur_audio_element *other = followed_object(&other_sound, samples, FRAMES);
    assert_int_equal(sulfur_audio_renderer_remove(behind, shared), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(behind, other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_group_render(group, 0U, destinations), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_renderer_group_render(group, FRAMES, destinations), SULFUR_STATUS_RESOURCE_BUSY);

    assert_int_equal(sulfur_audio_renderer_group_remove(group, behind), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_group_remove(group, behind), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_renderer *other_rate = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE / 2U, 1U, &other_rate), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_group_add(group, other_rate), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_renderer_group_destroy(group);
    sulfur_audio_renderer_group *empty = NULL;
    assert_int_equal(sulfur_audio_renderer_group_create(0U, 1U, &empty), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(empty);

    sulfur_audio_renderer_destroy(other_rate);
    sulfur_audio_renderer_destroy(reference);
    sulfur_audio_renderer_destroy(behind);
    sulfur_audio_renderer_destroy(facing);
    sulfur_audio_element_destroy(other);
    sulfur_audio_element_destroy(solo);
    sulfur_audio_element_destroy(shared);
    sulfur_audio_sound_destroy(other_sound);
    sulfur_audio_sound_destroy(solo_sound);
    sulfur_audio_sound_destroy(shared_sound);
}

static double banded_amplitude(double frequency, const float gains[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    enum { FRAMES = 9600 };
    sine_generator sine = {.frequency = frequency};
    sulfur_audio_sound *sound = sine_sound(&sine);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(sound, &object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout mono = standard_layout(SULFUR_AUDIO_LAYOUT_MONO);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&mono, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);
    if (gains != NULL) {
        assert_int_equal(sulfur_audio_renderer_set_element_bands(renderer, object, gains), SULFUR_STATUS_SUCCESS);
    }
    static float output[FRAMES];
    render_planar(renderer, 0U, output, FRAMES);
    double energy = 0.0;
    for (size_t frame = FRAMES / 2U; frame < FRAMES; frame++) {
        energy += (double)output[frame] * output[frame];
    }
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(sound);
    return sqrt(energy / (FRAMES / 2U));
}

static void test_element_bands(void **state)
{
    (void)state;
    const float muffled[SULFUR_AUDIO_ACOUSTIC_BANDS] = {1.0f, 0.8f, 0.5f, 0.25f, 0.1f, 0.05f};
    const float halved[SULFUR_AUDIO_ACOUSTIC_BANDS] = {0.5f, 0.5f, 0.5f, 0.5f, 0.5f, 0.5f};
    double low = banded_amplitude(100.0, NULL);
    double high = banded_amplitude(6000.0, NULL);
    assert_true(low > 0.1);
    assert_float_equal(banded_amplitude(100.0, muffled) / low, 1.0, 0.1);
    assert_true(banded_amplitude(6000.0, muffled) / high < 0.1);
    assert_float_equal(banded_amplitude(1000.0, halved) / banded_amplitude(1000.0, NULL), 0.5, 1e-3);

    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 2U, &renderer), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = impulse_sound();
    sulfur_audio_element *object = NULL;
    sulfur_audio_element *channels = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(sound, &object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_create_channel_based(sound, &channels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_element_bands(renderer, object, muffled), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, channels), SULFUR_STATUS_SUCCESS);
    float read[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_audio_renderer_get_element_bands(renderer, object, read), SULFUR_STATUS_SUCCESS);
    assert_float_equal(read[3], 1.0f, 0.0f);
    assert_int_equal(sulfur_audio_renderer_set_element_bands(renderer, object, muffled), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_element_bands(renderer, object, read), SULFUR_STATUS_SUCCESS);
    assert_float_equal(read[3], 0.25f, 0.0f);
    assert_int_equal(sulfur_audio_renderer_set_element_bands(renderer, channels, muffled), SULFUR_STATUS_UNSUPPORTED);
    float negative[SULFUR_AUDIO_ACOUSTIC_BANDS] = {1.0f, 1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    assert_int_equal(sulfur_audio_renderer_set_element_bands(renderer, object, negative),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_element_bands(renderer, object, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(channels);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(sound);
}

static void test_renderer_gain_inspection(void **state)
{
    (void)state;
    const sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_MONO);
    sulfur_audio_renderer *renderer = NULL;
    sulfur_audio_renderer *other = NULL;
    sulfur_audio_gain_bus *bus = NULL;
    sulfur_audio_gain_bus *other_bus = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 1U, &other), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create_gain_bus(renderer, &bus), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create_gain_bus(renderer, &other_bus), SULFUR_STATUS_SUCCESS);

    float gain = -1.0f;
    assert_int_equal(sulfur_audio_renderer_get_output_gain(renderer, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 1.0f, 0.0f);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(renderer, bus, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 1.0f, 0.0f);
    assert_int_equal(sulfur_audio_renderer_set_output_gain(renderer, 0.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_gain_bus_gain(renderer, bus, 0.25f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_output_gain(renderer, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 0.0f, 0.0f);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(renderer, other_bus, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 1.0f, 0.0f);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(renderer, bus, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 0.25f, 0.0f);

    assert_int_equal(sulfur_audio_renderer_get_output_gain(NULL, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_output_gain(renderer, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(NULL, bus, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(renderer, NULL, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(renderer, bus, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_gain_bus_gain(other, bus, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_float_equal(gain, 0.25f, 0.0f);

    sulfur_audio_renderer_destroy(other);
    sulfur_audio_renderer_destroy(renderer);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_motion_delays_by_distance),
        cmocka_unit_test(test_doppler_shift),
        cmocka_unit_test(test_motion_contract),
        cmocka_unit_test(test_immersive_layouts),
        cmocka_unit_test(test_frontal_height_layers),
        cmocka_unit_test(test_height_downmix),
        cmocka_unit_test(test_ambisonic_decoder),
        cmocka_unit_test(test_scene_rendering),
        cmocka_unit_test(test_multiple_listeners),
        cmocka_unit_test(test_element_bands),
        cmocka_unit_test(test_renderer_gain_inspection),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
