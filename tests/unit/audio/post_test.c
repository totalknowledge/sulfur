#include <sulfur/audio/binaural.h>
#include <sulfur/audio/post.h>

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
    CHUNK_FRAMES = 4800,
};

static const double pi = 3.14159265358979323846;

static sulfur_audio_layout standard_layout(sulfur_audio_standard_layout standard)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(standard, &layout), SULFUR_STATUS_SUCCESS);
    return layout;
}

static double amplitude_of(double dbfs)
{
    return pow(10.0, dbfs / 20.0);
}

static void feed_sine(sulfur_audio_loudness_meter *meter, const sulfur_audio_layout *layout, uint32_t active_mask,
                      double frequency, double dbfs, double seconds, uint64_t *phase_frame)
{
    static float samples[SULFUR_AUDIO_MAX_CHANNELS * CHUNK_FRAMES];
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE}};
    sulfur_audio_layout_fill_format(layout, &view.format);
    size_t total = (size_t)llround(seconds * SAMPLE_RATE);
    double amplitude = amplitude_of(dbfs);
    for (size_t done = 0U; done < total;) {
        size_t frames = total - done < CHUNK_FRAMES ? total - done : CHUNK_FRAMES;
        view.frames = frames;
        for (uint32_t channel = 0U; channel < layout->speaker_count; channel++) {
            float *plane = &samples[channel * CHUNK_FRAMES];
            view.planes[channel] = plane;
            for (size_t frame = 0U; frame < frames; frame++) {
                plane[frame] = (active_mask & (1U << channel)) != 0U
                                   ? (float)(amplitude * sin(2.0 * pi * frequency *
                                                             (double)(*phase_frame + frame) / SAMPLE_RATE))
                                   : 0.0f;
            }
        }
        assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_SUCCESS);
        *phase_frame += frames;
        done += frames;
    }
}

static sulfur_audio_loudness measure_sine(sulfur_audio_standard_layout standard, uint32_t active_mask, double dbfs,
                                          double seconds)
{
    sulfur_audio_layout layout = standard_layout(standard);
    sulfur_audio_loudness_meter *meter = NULL;
    assert_int_equal(sulfur_audio_loudness_meter_create(&layout, SAMPLE_RATE, &meter), SULFUR_STATUS_SUCCESS);
    uint64_t phase = 0U;
    feed_sine(meter, &layout, active_mask, 1000.0, dbfs, seconds, &phase);
    sulfur_audio_loudness loudness;
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
    sulfur_audio_loudness_meter_destroy(meter);
    return loudness;
}

static void test_loudness_meter(void **state)
{
    (void)state;
    sulfur_audio_loudness loudness = measure_sine(SULFUR_AUDIO_LAYOUT_STEREO, 3U, -23.0, 20.0);
    assert_float_equal(loudness.integrated_lufs, -23.0, 0.1);
    assert_float_equal(loudness.momentary_lufs, -23.0, 0.1);
    assert_float_equal(loudness.short_term_lufs, -23.0, 0.1);
    assert_float_equal(loudness.sample_peak_dbfs, -23.0, 0.01);
    assert_int_equal(loudness.frames, 20U * SAMPLE_RATE);
    loudness = measure_sine(SULFUR_AUDIO_LAYOUT_STEREO, 3U, -33.0, 20.0);
    assert_float_equal(loudness.integrated_lufs, -33.0, 0.1);
    loudness = measure_sine(SULFUR_AUDIO_LAYOUT_5_1, 1U << 4U, -23.0, 10.0);
    assert_float_equal(loudness.integrated_lufs, -26.0 + 10.0 * log10(1.41), 0.1);
    loudness = measure_sine(SULFUR_AUDIO_LAYOUT_5_1, 1U << 3U, -23.0, 5.0);
    assert_true(isinf(loudness.integrated_lufs) && loudness.integrated_lufs < 0.0);

    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_loudness_meter *meter = NULL;
    assert_int_equal(sulfur_audio_loudness_meter_create(&stereo, SAMPLE_RATE, &meter), SULFUR_STATUS_SUCCESS);
    uint64_t phase = 0U;
    feed_sine(meter, &stereo, 3U, 1000.0, -36.0, 10.0, &phase);
    feed_sine(meter, &stereo, 3U, 1000.0, -23.0, 60.0, &phase);
    feed_sine(meter, &stereo, 3U, 1000.0, -36.0, 10.0, &phase);
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
    assert_float_equal(loudness.integrated_lufs, -23.0, 0.1);
    assert_float_equal(loudness.short_term_lufs, -36.0, 0.1);

    assert_int_equal(sulfur_audio_loudness_meter_reset(meter), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
    assert_int_equal(loudness.frames, 0U);
    assert_true(isinf(loudness.momentary_lufs));
    static float quarter[2 * 4800];
    for (size_t frame = 0U; frame < 4800U; frame++) {
        float sample = (float)sin(2.0 * pi * (double)frame / 4.0 + pi / 4.0);
        quarter[frame] = sample;
        quarter[4800U + frame] = sample;
    }
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 2U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
                                                             SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
                                     .planes = {quarter, quarter + 4800U},
                                     .frames = 4800U};
    assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
    assert_float_equal(loudness.sample_peak_dbfs, -3.0103, 0.01);
    assert_float_equal(loudness.true_peak_dbtp, 0.0, 0.3);

    view.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_UNSUPPORTED);
    view.format.sample_rate = SAMPLE_RATE;
    view.format.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_CENTER;
    assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_loudness_meter_process(NULL, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_loudness_meter_destroy(meter);
    assert_int_equal(sulfur_audio_loudness_meter_create(&stereo, 100U, &meter), SULFUR_STATUS_INVALID_ARGUMENT);
#ifdef __linux__
    calloc_failure_countdown = 2U;
    assert_int_equal(sulfur_audio_loudness_meter_create(&stereo, SAMPLE_RATE, &meter),
                     SULFUR_STATUS_ALLOCATION_FAILED);
    calloc_failure_countdown = 0U;
    assert_null(meter);
#endif

    float gain = 0.0f;
    assert_int_equal(sulfur_audio_loudness_normalization_gain(-18.0, -23.0, INFINITY, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, amplitude_of(-5.0), 1e-6);
    assert_int_equal(sulfur_audio_loudness_normalization_gain(-30.0, -23.0, 2.0, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, amplitude_of(2.0), 1e-6);
    assert_int_equal(sulfur_audio_loudness_normalization_gain(NAN, -23.0, 2.0, &gain),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void sine_block(float *left, float *right, size_t frames, uint64_t first, double amplitude)
{
    for (size_t frame = 0U; frame < frames; frame++) {
        float sample = (float)(amplitude * sin(2.0 * pi * 997.0 * (double)(first + frame) / SAMPLE_RATE));
        left[frame] = sample;
        right[frame] = 0.5f * sample;
    }
}

static void test_limiter(void **state)
{
    (void)state;
    sulfur_audio_limiter_description desc = sulfur_audio_limiter_description_default();
    assert_float_equal(desc.threshold_dbtp, -1.0, 0.0);
    sulfur_audio_limiter *limiter = NULL;
    assert_int_equal(sulfur_audio_limiter_create(&desc, 2U, SAMPLE_RATE, &limiter), SULFUR_STATUS_SUCCESS);
    size_t latency = 0U;
    assert_int_equal(sulfur_audio_limiter_latency(limiter, &latency), SULFUR_STATUS_SUCCESS);
    assert_int_equal(latency, 96U + 6U);

    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_loudness_meter *meter = NULL;
    assert_int_equal(sulfur_audio_loudness_meter_create(&stereo, SAMPLE_RATE, &meter), SULFUR_STATUS_SUCCESS);
    static float left[512];
    static float right[512];
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 2U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
                                                             SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
                                     .planes = {left, right},
                                     .frames = 512U};
    float loudest = 0.0f;
    for (uint64_t block = 0U; block < 200U; block++) {
        sine_block(left, right, 512U, block * 512U, 2.0);
        assert_int_equal(sulfur_audio_limiter_process(limiter, &view), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_SUCCESS);
        for (size_t frame = 0U; block >= 100U && frame < 512U; frame++) {
            loudest = fmaxf(loudest, fabsf(left[frame]));
        }
    }
    sulfur_audio_loudness loudness;
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
    assert_true(loudness.true_peak_dbtp <= -1.0 + 0.2);
    assert_true(20.0 * log10(loudest) > -1.6);
    double reduction = 0.0;
    assert_int_equal(sulfur_audio_limiter_gain_reduction(limiter, &reduction), SULFUR_STATUS_SUCCESS);
    assert_float_equal(reduction, 20.0 * log10(2.0) + 1.0, 0.5);
    sulfur_audio_limiter_destroy(limiter);
    sulfur_audio_loudness_meter_destroy(meter);

    assert_int_equal(sulfur_audio_limiter_create(&desc, 2U, SAMPLE_RATE, &limiter), SULFUR_STATUS_SUCCESS);
    static float quiet_left[1024];
    static float quiet_right[1024];
    sine_block(quiet_left, quiet_right, 1024U, 0U, 0.1);
    memcpy(left, quiet_left, 512U * sizeof(float));
    memcpy(right, quiet_right, 512U * sizeof(float));
    assert_int_equal(sulfur_audio_limiter_process(limiter, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 512U; frame++) {
        float expected = frame < latency ? 0.0f : quiet_left[frame - latency];
        assert_float_equal(left[frame], expected, 1e-7);
    }
    view.format.sample_type = SULFUR_AUDIO_SAMPLE_S16;
    assert_int_equal(sulfur_audio_limiter_process(limiter, &view), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_limiter_destroy(limiter);

    sulfur_audio_limiter_description invalid = desc;
    invalid.threshold_dbtp = 1.0;
    assert_int_equal(sulfur_audio_limiter_create(&invalid, 2U, SAMPLE_RATE, &limiter), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = desc;
    invalid.lookahead_seconds = 0.0;
    assert_int_equal(sulfur_audio_limiter_create(&invalid, 2U, SAMPLE_RATE, &limiter), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = desc;
    invalid.release_seconds = -1.0;
    assert_int_equal(sulfur_audio_limiter_create(&invalid, 2U, SAMPLE_RATE, &limiter), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_limiter_create(&desc, 0U, SAMPLE_RATE, &limiter), SULFUR_STATUS_INVALID_ARGUMENT);
#ifdef __linux__
    for (unsigned failure = 1U; failure <= 5U; failure++) {
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_limiter_create(&desc, 2U, SAMPLE_RATE, &limiter),
                         SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(limiter);
    }
    calloc_failure_countdown = 0U;
#endif
}

static sulfur_audio_sound *steady_sound(float level)
{
    static float samples[4096];
    for (size_t frame = 0U; frame < 4096U; frame++) {
        samples[frame] = level;
    }
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 1U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
                                     .planes = {samples},
                                     .frames = 4096U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static float render_center(sulfur_audio_renderer *renderer, uint64_t frame)
{
    static float samples[256];
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 1U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}},
                                     .planes = {samples},
                                     .frames = 256U};
    assert_int_equal(sulfur_audio_renderer_render(renderer, frame, &view), SULFUR_STATUS_SUCCESS);
    return samples[255];
}

static void test_final_mix(void **state)
{
    (void)state;
    sulfur_audio_layout mono = standard_layout(SULFUR_AUDIO_LAYOUT_MONO);
    sulfur_audio_sound *sound = steady_sound(0.5f);
    sulfur_audio_element *element = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(sound, &element), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&mono, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, element), SULFUR_STATUS_SUCCESS);
    sulfur_audio_post_processing post;
    assert_int_equal(sulfur_audio_renderer_get_post_processing(renderer, &post), SULFUR_STATUS_SUCCESS);
    assert_false(post.normalize_loudness);
    assert_false(post.limit);
    assert_float_equal(render_center(renderer, 0U), 0.5f, 1e-6);
    size_t latency = 1U;
    assert_int_equal(sulfur_audio_renderer_get_latency(renderer, &latency), SULFUR_STATUS_SUCCESS);
    assert_int_equal(latency, 0U);

    post.output_gain_db = -20.0 * log10(2.0);
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_SUCCESS);
    assert_float_equal(render_center(renderer, 256U), 0.25f, 1e-6);
    post.output_gain_db = 0.0;
    post.normalize_loudness = true;
    post.program_loudness_lufs = -18.0;
    post.target_loudness_lufs = -23.0;
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_SUCCESS);
    assert_float_equal(render_center(renderer, 512U), 0.5f * amplitude_of(-5.0), 1e-6);
    post.program_loudness_lufs = -40.0;
    post.max_normalization_gain_db = 3.0;
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_SUCCESS);
    assert_float_equal(render_center(renderer, 768U), 0.5f * amplitude_of(3.0), 1e-6);

    post.max_normalization_gain_db = 20.0;
    post.limit = true;
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_latency(renderer, &latency), SULFUR_STATUS_SUCCESS);
    assert_int_equal(latency, 102U);
    float limited = 0.0f;
    for (uint64_t block = 4U; block < 16U; block++) {
        limited = render_center(renderer, block * 256U);
    }
    assert_float_equal(limited, amplitude_of(-1.0), 0.01);

    post.limiter.release_seconds = 0.0;
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_INVALID_ARGUMENT);
    post = sulfur_audio_post_processing_default();
    post.output_gain_db = NAN;
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_latency(renderer, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_renderer_destroy(renderer);

    sulfur_audio_spherical_head head = sulfur_audio_spherical_head_default();
    sulfur_audio_hrtf *hrtf = NULL;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&head, SAMPLE_RATE, &hrtf), SULFUR_STATUS_SUCCESS);
    sulfur_audio_binaural_description binaural = {.hrtf = hrtf, .order = 1U};
    assert_int_equal(sulfur_audio_renderer_create_binaural(&binaural, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_SUCCESS);
    post = sulfur_audio_post_processing_default();
    post.limit = true;
    assert_int_equal(sulfur_audio_renderer_set_post_processing(renderer, &post), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_latency(renderer, &latency), SULFUR_STATUS_SUCCESS);
    assert_int_equal(latency, SULFUR_AUDIO_BINAURAL_LATENCY_FRAMES + 102U);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_hrtf_destroy(hrtf);
    sulfur_audio_element_destroy(element);
    sulfur_audio_sound_destroy(sound);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_loudness_meter),
        cmocka_unit_test(test_limiter),
        cmocka_unit_test(test_final_mix),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
