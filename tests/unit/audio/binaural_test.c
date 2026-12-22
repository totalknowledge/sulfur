#include <sulfur/audio/binaural.h>
#include <sulfur/math.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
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
    RENDER_FRAMES = 2048,
};

static const double pi = 3.14159265358979323846;

typedef struct ears {
    float left[RENDER_FRAMES];
    float right[RENDER_FRAMES];
} ears;

static sulfur_audio_hrtf *spherical_head(void)
{
    sulfur_audio_spherical_head head = sulfur_audio_spherical_head_default();
    sulfur_audio_hrtf *hrtf = NULL;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&head, SAMPLE_RATE, &hrtf), SULFUR_STATUS_SUCCESS);
    return hrtf;
}

static sulfur_audio_sound *impulse_sound(uint32_t channel_count, const float *levels)
{
    static float samples[SULFUR_AUDIO_MAX_CHANNELS * RENDER_FRAMES];
    memset(samples, 0, sizeof(samples));
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = channel_count},
                                     .frames = RENDER_FRAMES};
    for (uint32_t channel = 0U; channel < channel_count; channel++) {
        view.format.channels[channel] = channel_count == 1U ? SULFUR_AUDIO_CHANNEL_FRONT_CENTER
                                                            : SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
        samples[channel * RENDER_FRAMES] = levels[channel];
        view.planes[channel] = &samples[channel * RENDER_FRAMES];
    }
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static bool render_ears(sulfur_audio_renderer *renderer, const sulfur_math_executor *executor, ears *heard)
{
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 2U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
                                                             SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
                                     .planes = {heard->left, heard->right}};
    bool scheduled = false;
    for (size_t done = 0U; done < RENDER_FRAMES;) {
        size_t frames = RENDER_FRAMES - done < 100U ? RENDER_FRAMES - done : 100U;
        sulfur_audio_buffer_view part;
        view.frames = RENDER_FRAMES;
        assert_int_equal(sulfur_audio_buffer_view_slice(&view, done, frames, &part), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_renderer_render_accelerated(renderer, executor, done, &part), SULFUR_STATUS_SUCCESS);
        if (executor != NULL && !scheduled) {
            sulfur_math_diagnostics diagnostics;
            assert_int_equal(sulfur_math_last_diagnostics(executor->context, &diagnostics), SULFUR_STATUS_SUCCESS);
            scheduled = diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED;
            if (scheduled && getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
                printf("Binaural forward FFT batch: %.3f ms on Vulkan\n", diagnostics.compute_device_seconds * 1000.0);
            }
        }
        done += frames;
    }
    return scheduled;
}

static double energy(const float *samples)
{
    double total = 0.0;
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        total += (double)samples[frame] * samples[frame];
    }
    return total;
}

static size_t first_sound(const float *samples)
{
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        if (fabsf(samples[frame]) > 1e-6f) {
            return frame;
        }
    }
    return RENDER_FRAMES;
}

static int32_t interaural_lag(const ears *heard)
{
    int32_t best_lag = 0;
    double best = -INFINITY;
    for (int32_t lag = -48; lag <= 48; lag++) {
        double sum = 0.0;
        for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
            int64_t other = (int64_t)frame + lag;
            if (other >= 0 && other < RENDER_FRAMES) {
                sum += (double)heard->left[frame] * heard->right[other];
            }
        }
        if (sum > best) {
            best = sum;
            best_lag = lag;
        }
    }
    return best_lag;
}

static void box_filter(const float *input, float *output)
{
    enum { WINDOW = 24 };
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        double sum = 0.0;
        for (size_t tap = 0U; tap < WINDOW && tap <= frame; tap++) {
            sum += input[frame - tap];
        }
        output[frame] = (float)(sum / WINDOW);
    }
}

static void low_pass(const ears *heard, ears *smoothed)
{
    static ears scratch;
    box_filter(heard->left, smoothed->left);
    box_filter(heard->right, smoothed->right);
    for (unsigned pass = 0U; pass < 2U; pass++) {
        box_filter(smoothed->left, scratch.left);
        box_filter(smoothed->right, scratch.right);
        *smoothed = scratch;
    }
}

static bool render_object_at(const sulfur_audio_hrtf *hrtf, const sulfur_audio_polar *position, sulfur_quatd head,
                             const sulfur_math_executor *executor, ears *heard)
{
    float level = 1.0f;
    sulfur_audio_sound *click = impulse_sound(1U, &level);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(click, &object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_position(object, position), SULFUR_STATUS_SUCCESS);
    sulfur_audio_binaural_description desc = {.hrtf = hrtf, .order = SULFUR_AUDIO_BINAURAL_DEFAULT_ORDER};
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_head_orientation(renderer, head), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);
    bool scheduled = render_ears(renderer, executor, heard);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(click);
    return scheduled;
}

static void test_binaural_objects(void **state)
{
    (void)state;
    sulfur_audio_hrtf *hrtf = spherical_head();
    static ears left_source;
    static ears right_source;
    static ears front_source;
    sulfur_audio_polar left = {.azimuth_degrees = 90.0, .distance = 1.0};
    sulfur_audio_polar right = {.azimuth_degrees = -90.0, .distance = 1.0};
    sulfur_audio_polar front = {.distance = 1.0};
    render_object_at(hrtf, &left, sulfur_quatd_identity(), NULL, &left_source);
    render_object_at(hrtf, &right, sulfur_quatd_identity(), NULL, &right_source);
    render_object_at(hrtf, &front, sulfur_quatd_identity(), NULL, &front_source);

    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    static ears accelerated;
    bool scheduled = render_object_at(hrtf, &left, sulfur_quatd_identity(), sulfur_math_context_executor(math),
                                      &accelerated);
    if (getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
        assert_true(scheduled);
    }
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        assert_float_equal(accelerated.left[frame], left_source.left[frame], 1e-5);
        assert_float_equal(accelerated.right[frame], left_source.right[frame], 1e-5);
    }
    sulfur_math_context_destroy(math);

    assert_true(first_sound(left_source.left) >= SULFUR_AUDIO_BINAURAL_LATENCY_FRAMES);
    assert_true(10.0 * log10(energy(left_source.left) / energy(left_source.right)) > 3.0);
    static ears smoothed;
    low_pass(&left_source, &smoothed);
    static ears measured;
    static ears measured_smoothed;
    memset(&measured, 0, sizeof(measured));
    assert_int_equal(sulfur_audio_hrtf_interpolate(hrtf, 90.0, 0.0, measured.left, measured.right, 256U),
                     SULFUR_STATUS_SUCCESS);
    low_pass(&measured, &measured_smoothed);
    int32_t expected_lag = interaural_lag(&measured_smoothed);
    assert_true(expected_lag > 25);
    assert_float_equal((double)interaural_lag(&smoothed), (double)expected_lag, 3.0);
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        assert_float_equal(right_source.left[frame], left_source.right[frame], 1e-4);
        assert_float_equal(right_source.right[frame], left_source.left[frame], 1e-4);
        assert_float_equal(front_source.left[frame], front_source.right[frame], 1e-4);
    }

    static ears turned;
    sulfur_quatd look_left = {.y = sin(pi / 4.0), .w = cos(pi / 4.0)};
    render_object_at(hrtf, &front, look_left, NULL, &turned);
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        assert_float_equal(turned.left[frame], right_source.left[frame], 1e-3);
        assert_float_equal(turned.right[frame], right_source.right[frame], 1e-3);
    }

    static ears inside;
    sulfur_audio_polar centre = {.azimuth_degrees = 90.0, .distance = 0.0};
    render_object_at(hrtf, &centre, sulfur_quatd_identity(), NULL, &inside);
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        assert_float_equal(inside.left[frame], inside.right[frame], 1e-4);
    }
    sulfur_audio_hrtf_destroy(hrtf);
}

static void test_binaural_channels_and_scenes(void **state)
{
    (void)state;
    sulfur_audio_hrtf *hrtf = spherical_head();
    sulfur_audio_binaural_description desc = {.hrtf = hrtf, .order = 2U};
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 2U, &renderer),
                     SULFUR_STATUS_SUCCESS);
    bool binaural = false;
    assert_int_equal(sulfur_audio_renderer_is_binaural(renderer, &binaural), SULFUR_STATUS_SUCCESS);
    assert_true(binaural);
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_renderer_get_layout(renderer, &layout), SULFUR_STATUS_SUCCESS);
    assert_int_equal(layout.speaker_count, 2U);

    float levels[2] = {1.0f, 0.0f};
    sulfur_audio_sound *bed = impulse_sound(2U, levels);
    sulfur_audio_sound_destroy(bed);
    static float samples[2 * RENDER_FRAMES];
    memset(samples, 0, sizeof(samples));
    samples[0] = 1.0f;
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 2U,
                                                .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
                                                             SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
                                     .planes = {samples, samples + RENDER_FRAMES},
                                     .frames = RENDER_FRAMES};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_create(resource, &bed), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(bed, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_element *channels = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(bed, &channels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, channels), SULFUR_STATUS_SUCCESS);
    static ears heard;
    render_ears(renderer, NULL, &heard);
    assert_true(energy(heard.left) > energy(heard.right) * 1.5);
    assert_int_equal(sulfur_audio_renderer_remove(renderer, channels), SULFUR_STATUS_SUCCESS);

    float omni_level = 0.5f;
    sulfur_audio_sound *omni = impulse_sound(1U, &omni_level);
    sulfur_audio_element *omni_field = NULL;
    assert_int_equal(sulfur_audio_element_create_scene_based(omni, SULFUR_AUDIO_AMBISONICS_SN3D, &omni_field),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *fresh = NULL;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &fresh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(fresh, omni_field), SULFUR_STATUS_SUCCESS);
    render_ears(fresh, NULL, &heard);
    for (size_t frame = 0U; frame < RENDER_FRAMES; frame++) {
        float expected = frame == SULFUR_AUDIO_BINAURAL_LATENCY_FRAMES ? 0.5f : 0.0f;
        assert_float_equal(heard.left[frame], expected, 1e-6);
        assert_float_equal(heard.right[frame], expected, 1e-6);
    }
    sulfur_audio_renderer_destroy(fresh);

    float field_levels[16];
    float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
    assert_int_equal(sulfur_audio_ambisonics_encode(3U, SULFUR_AUDIO_AMBISONICS_SN3D, 90.0, 0.0, harmonics),
                     SULFUR_STATUS_SUCCESS);
    memcpy(field_levels, harmonics, sizeof(field_levels));
    sulfur_audio_sound *scene = impulse_sound(16U, field_levels);
    sulfur_audio_element *field = NULL;
    assert_int_equal(sulfur_audio_element_create_scene_based(scene, SULFUR_AUDIO_AMBISONICS_SN3D, &field),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &fresh), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(fresh, field), SULFUR_STATUS_SUCCESS);
    render_ears(fresh, NULL, &heard);
    assert_true(energy(heard.left) > energy(heard.right) * 2.0);
    sulfur_audio_renderer_destroy(fresh);

    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(field);
    sulfur_audio_sound_destroy(scene);
    sulfur_audio_element_destroy(omni_field);
    sulfur_audio_sound_destroy(omni);
    sulfur_audio_element_destroy(channels);
    sulfur_audio_sound_destroy(bed);
    sulfur_audio_hrtf_destroy(hrtf);
}

static void test_binaural_contract(void **state)
{
    (void)state;
    sulfur_audio_hrtf *hrtf = spherical_head();
    sulfur_audio_binaural_description desc = {.hrtf = hrtf, .order = 3U};
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, 44100U, 1U, &renderer), SULFUR_STATUS_UNSUPPORTED);
    assert_null(renderer);
    desc.order = 0U;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    desc.order = 8U;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    desc = (sulfur_audio_binaural_description){.hrtf = NULL, .order = 3U};
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    desc.hrtf = hrtf;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 0U, &renderer),
                     SULFUR_STATUS_INVALID_ARGUMENT);
#ifdef __linux__
    for (unsigned failure = 1U; failure <= 14U; failure++) {
        calloc_failure_countdown = failure;
        sulfur_status status = sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer);
        calloc_failure_countdown = 0U;
        if (status == SULFUR_STATUS_SUCCESS) {
            sulfur_audio_renderer_destroy(renderer);
            continue;
        }
        assert_int_equal(status, SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(renderer);
    }
#endif
    sulfur_audio_layout stereo;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &stereo), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&stereo, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    bool binaural = true;
    assert_int_equal(sulfur_audio_renderer_is_binaural(renderer, &binaural), SULFUR_STATUS_SUCCESS);
    assert_false(binaural);
    assert_int_equal(sulfur_audio_renderer_set_head_orientation(renderer, sulfur_quatd_identity()),
                     SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_renderer_destroy(renderer);
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_head_orientation(renderer, (sulfur_quatd){0}),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_quatd orientation;
    assert_int_equal(sulfur_audio_renderer_set_head_orientation(renderer, (sulfur_quatd){.w = 2.0}),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_get_head_orientation(renderer, &orientation), SULFUR_STATUS_SUCCESS);
    assert_float_equal(orientation.w, 1.0, 1e-12);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_hrtf_destroy(hrtf);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_binaural_objects),
        cmocka_unit_test(test_binaural_channels_and_scenes),
        cmocka_unit_test(test_binaural_contract),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
