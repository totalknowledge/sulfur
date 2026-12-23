#include <sulfur/audio.h>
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

static sulfur_audio_format mono_format(sulfur_audio_sample_type sample_type)
{
    return (sulfur_audio_format){
        .sample_type = sample_type,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = 48000U,
        .channel_count = 1U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER},
    };
}

static sulfur_audio_format stereo_format(sulfur_audio_sample_type sample_type, sulfur_audio_sample_layout layout)
{
    return (sulfur_audio_format){
        .sample_type = sample_type,
        .layout = layout,
        .sample_rate = 48000U,
        .channel_count = 2U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
    };
}

static sulfur_audio_resource *ramp_resource(size_t frames)
{
    float samples[64];
    assert_true(frames <= 64U);
    for (size_t index = 0U; index < frames; index++) {
        samples[index] = (float)(index + 1U) / 16.0f;
    }
    sulfur_audio_buffer_view view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_F32), .planes = {samples},
                                     .frames = frames};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    return resource;
}

static float ramp(size_t source_frame)
{
    return (float)(source_frame + 1U) / 16.0f;
}

static sulfur_audio_buffer_view mono_view(float *samples, size_t frames)
{
    return (sulfur_audio_buffer_view){.format = mono_format(SULFUR_AUDIO_SAMPLE_F32), .planes = {samples},
                                      .frames = frames};
}

static sulfur_audio_sound_state sound_state(const sulfur_audio_sound *sound)
{
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    return status.state;
}

static void test_sounds_share_resource(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(4U);
    sulfur_audio_sound *first = NULL;
    sulfur_audio_sound *second = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_create(resource, &second), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);

    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_sound_get_format(first, &format), SULFUR_STATUS_SUCCESS);
    assert_int_equal(format.sample_type, SULFUR_AUDIO_SAMPLE_F32);
    assert_int_equal(format.channel_count, 1U);

    assert_int_equal(sulfur_audio_sound_set_gain(second, 2.0f), SULFUR_STATUS_SUCCESS);
    float gain = 0.0f;
    assert_int_equal(sulfur_audio_sound_get_gain(second, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 2.0f, 0.0f);
    assert_int_equal(sulfur_audio_sound_start(first, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(second, 2U), SULFUR_STATUS_SUCCESS);

    double mixed[8] = {1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0, 1.0};
    sulfur_audio_buffer_view mix_view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_F64), .planes = {mixed},
                                         .frames = 8U};
    assert_int_equal(sulfur_audio_sound_mix(first, 0U, &mix_view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_mix(second, 0U, &mix_view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 8U; frame++) {
        double expected = 1.0;
        if (frame < 4U) {
            expected += ramp(frame);
        }
        if (frame >= 2U && frame < 6U) {
            expected += 2.0 * ramp(frame - 2U);
        }
        assert_float_equal(mixed[frame], expected, 1e-6);
    }
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(first, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.state, SULFUR_AUDIO_SOUND_STOPPED);
    assert_int_equal(status.frame, 8U);
    assert_int_equal(status.played_frames, 4U);
    assert_true(status.ended);
    sulfur_audio_sound_destroy(first);

    assert_int_equal(sulfur_audio_sound_start(second, 8U), SULFUR_STATUS_SUCCESS);
    float rendered[2] = {9.0f, 9.0f};
    sulfur_audio_buffer_view view = mono_view(rendered, 2U);
    assert_int_equal(sulfur_audio_sound_render(second, 8U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(rendered[0], 2.0f * ramp(0U), 0.0f);
    assert_float_equal(rendered[1], 2.0f * ramp(1U), 0.0f);
    sulfur_audio_sound_destroy(second);
    sulfur_audio_sound_destroy(NULL);
}

static void test_schedule(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(16U);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sound_state(sound), SULFUR_AUDIO_SOUND_STOPPED);

    float output[12];
    sulfur_audio_buffer_view view = mono_view(output, 12U);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 12U; frame++) {
        assert_float_equal(output[frame], 0.0f, 0.0f);
    }

    assert_int_equal(sulfur_audio_sound_start(sound, 15U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_pause(sound, 18U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_resume(sound, 20U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_stop(sound, 23U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sound_state(sound), SULFUR_AUDIO_SOUND_SCHEDULED);

    float expected[12] = {0};
    for (size_t frame = 15U; frame < 18U; frame++) {
        expected[frame - 12U] = ramp(frame - 15U);
    }
    for (size_t frame = 20U; frame < 23U; frame++) {
        expected[frame - 12U] = ramp(frame - 17U);
    }
    sulfur_audio_buffer_view first = mono_view(output, 7U);
    assert_int_equal(sulfur_audio_sound_render(sound, 12U, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sound_state(sound), SULFUR_AUDIO_SOUND_PAUSED);
    sulfur_audio_buffer_view rest = mono_view(output + 7U, 5U);
    assert_int_equal(sulfur_audio_sound_render(sound, 19U, &rest), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(output, expected, sizeof(expected));
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.state, SULFUR_AUDIO_SOUND_STOPPED);
    assert_int_equal(status.played_frames, 6U);
    assert_false(status.ended);

    assert_int_equal(sulfur_audio_sound_pause(sound, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_resume(sound, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_resume(sound, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sound_state(sound), SULFUR_AUDIO_SOUND_PLAYING);
    view.frames = 2U;
    assert_int_equal(sulfur_audio_sound_render(sound, 24U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[0], ramp(0U), 0.0f);
    assert_float_equal(output[1], ramp(1U), 0.0f);

    assert_int_equal(sulfur_audio_sound_start(sound, 40U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_stop(sound, 40U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sound_state(sound), SULFUR_AUDIO_SOUND_STOPPED);
    assert_int_equal(sulfur_audio_sound_stop(sound, 50U), SULFUR_STATUS_SUCCESS);
    view.frames = 12U;
    assert_int_equal(sulfur_audio_sound_render(sound, 36U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 12U; frame++) {
        assert_float_equal(output[frame], 0.0f, 0.0f);
    }

    assert_int_equal(sulfur_audio_sound_render(sound, 47U, &view), SULFUR_STATUS_INVALID_RANGE);
    sulfur_audio_sound_destroy(sound);
}

static void assert_event(sulfur_audio_sound *sound, sulfur_audio_sound_event_type type, uint64_t frame)
{
    sulfur_audio_sound_event event;
    bool available = false;
    assert_int_equal(sulfur_audio_sound_poll_event(sound, &event, &available), SULFUR_STATUS_SUCCESS);
    assert_true(available);
    assert_int_equal(event.type, type);
    assert_int_equal(event.frame, frame);
}

static void assert_no_event(sulfur_audio_sound *sound)
{
    sulfur_audio_sound_event event;
    bool available = true;
    assert_int_equal(sulfur_audio_sound_poll_event(sound, &event, &available), SULFUR_STATUS_SUCCESS);
    assert_false(available);
}

static void test_lifecycle_events(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(4U);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.duration_frames, 4U);
    assert_no_event(sound);

    assert_int_equal(sulfur_audio_sound_start(sound, 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_pause(sound, 4U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_resume(sound, 6U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_stop(sound, 7U), SULFUR_STATUS_SUCCESS);
    float output[16];
    sulfur_audio_buffer_view view = mono_view(output, 16U);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STARTED, 2U);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_PAUSED, 4U);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_RESUMED, 6U);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STOPPED, 7U);
    assert_no_event(sound);

    assert_int_equal(sulfur_audio_sound_start(sound, 20U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_stop(sound, 30U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 16U, &view), SULFUR_STATUS_SUCCESS);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STARTED, 20U);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_ENDED, 24U);
    assert_no_event(sound);

    assert_int_equal(sulfur_audio_sound_set_looping(sound, true), SULFUR_STATUS_SUCCESS);
    for (uint64_t cycle = 0U; cycle < 10U; cycle++) {
        uint64_t frame = 32U + cycle * 2U;
        view.frames = 2U;
        assert_int_equal(sulfur_audio_sound_start(sound, frame), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_sound_stop(sound, frame + 1U), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_sound_render(sound, frame, &view), SULFUR_STATUS_SUCCESS);
    }
    for (uint64_t cycle = 2U; cycle < 10U; cycle++) {
        assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STARTED, 32U + cycle * 2U);
        assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STOPPED, 33U + cycle * 2U);
    }
    assert_no_event(sound);

    sulfur_audio_sound_event event;
    bool available = false;
    assert_int_equal(sulfur_audio_sound_poll_event(NULL, &event, &available), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_poll_event(sound, NULL, &available), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_poll_event(sound, &event, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_sound_destroy(sound);
}

static void test_looping_and_gaps(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(5U);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_set_looping(sound, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);

    int16_t output[2][12];
    sulfur_audio_buffer_view planar = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_PLANAR),
                                       .planes = {output[0], output[1]}, .frames = 12U};
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &planar), SULFUR_STATUS_UNSUPPORTED);

    int16_t mono[12];
    sulfur_audio_buffer_view view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_S16), .planes = {mono},
                                     .frames = 12U};
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 12U; frame++) {
        assert_int_equal(mono[frame], (int16_t)lrintf(ramp(frame % 5U) * 32768.0f));
    }

    view.frames = 3U;
    assert_int_equal(sulfur_audio_sound_render(sound, 1000015U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 3U; frame++) {
        assert_int_equal(mono[frame], (int16_t)lrintf(ramp(frame) * 32768.0f));
    }
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.state, SULFUR_AUDIO_SOUND_PLAYING);
    assert_int_equal(status.frame, 1000018U);
    assert_int_equal(status.played_frames, 1000018U);

    assert_int_equal(sulfur_audio_sound_set_looping(sound, false), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 1000100U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 3U; frame++) {
        assert_int_equal(mono[frame], 0);
    }
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.state, SULFUR_AUDIO_SOUND_STOPPED);
    assert_true(status.ended);
    assert_int_equal(status.played_frames, 1000020U);

    assert_int_equal(sulfur_audio_sound_start(sound, 1000105U), SULFUR_STATUS_SUCCESS);
    float rendered[8];
    sulfur_audio_buffer_view float_view = mono_view(rendered, 8U);
    float_view.format.layout = SULFUR_AUDIO_PLANAR;
    assert_int_equal(sulfur_audio_sound_render(sound, 1000103U, &float_view), SULFUR_STATUS_SUCCESS);
    const float expected[8] = {0.0f, 0.0f, ramp(0U), ramp(1U), ramp(2U), ramp(3U), ramp(4U), 0.0f};
    assert_memory_equal(rendered, expected, sizeof(expected));
    sulfur_audio_sound_destroy(sound);
}

typedef struct sine_generator {
    uint64_t length;
    uint64_t fail_at;
} sine_generator;

static float generated_sample(uint64_t frame)
{
    return (float)sin((double)frame * 0.01);
}

static sulfur_status generate_sine(void *user, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                   size_t *frames_generated)
{
    sine_generator *generator = user;
    if (generator->fail_at != 0U && frame + destination->frames > generator->fail_at) {
        return SULFUR_STATUS_TRANSFER_FAILED;
    }
    float *left = destination->planes[0];
    float *right = destination->planes[1];
    size_t frames = 0U;
    for (; frames < destination->frames && frame + frames < generator->length; frames++) {
        left[frames] = generated_sample(frame + frames);
        right[frames] = -generated_sample(frame + frames);
    }
    *frames_generated = frames;
    return SULFUR_STATUS_SUCCESS;
}

static void test_generator_sound(void **state)
{
    (void)state;
    sine_generator generator = {.length = 600U};
    sulfur_audio_format format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create_generator(&format, generate_sine, &generator, &sound),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_looping(sound, true), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_sound_set_gain(sound, 0.5f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 100U), SULFUR_STATUS_SUCCESS);

    float output[2][800];
    sulfur_audio_buffer_view mix_view = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                         .planes = {output}, .frames = 800U};
    memset(output, 0, sizeof(output));
    assert_int_equal(sulfur_audio_sound_mix(sound, 0U, &mix_view), SULFUR_STATUS_SUCCESS);
    const float *interleaved = &output[0][0];
    for (size_t frame = 0U; frame < 800U; frame++) {
        float expected = frame >= 100U && frame < 700U ? 0.5f * generated_sample(frame - 100U) : 0.0f;
        assert_float_equal(interleaved[frame * 2U], expected, 1e-7);
        assert_float_equal(interleaved[frame * 2U + 1U], -expected, 1e-7);
    }
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_true(status.ended);
    assert_int_equal(status.played_frames, 600U);

    generator.fail_at = 300U;
    assert_int_equal(sulfur_audio_sound_start(sound, 800U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view render_view = {.format = format, .planes = {output[0], output[1]}, .frames = 800U};
    assert_int_equal(sulfur_audio_sound_render(sound, 800U, &render_view), SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.frame, 1056U);
    assert_int_equal(status.played_frames, 256U);
    assert_float_equal(output[0][255], 0.5f * generated_sample(255U), 1e-7);

    int16_t integer[2] = {0};
    sulfur_audio_buffer_view integer_view = {
        .format = stereo_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED), .planes = {integer}, .frames = 1U};
    assert_int_equal(sulfur_audio_sound_mix(sound, 2000U, &integer_view), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_sound_destroy(sound);

    assert_int_equal(sulfur_audio_sound_create_generator(&format, NULL, &generator, &sound),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(sound);
    assert_int_equal(sulfur_audio_sound_create_generator(&format, generate_sine, &generator, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static sulfur_audio_resource *sine_resource(uint32_t sample_rate, double frequency, size_t frames)
{
    static float samples[22050];
    const double pi = 3.14159265358979323846;
    assert_true(frames <= 22050U);
    for (size_t frame = 0U; frame < frames; frame++) {
        samples[frame] = (float)sin(2.0 * pi * frequency * (double)frame / sample_rate);
    }
    sulfur_audio_buffer_view view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_F32), .planes = {samples},
                                     .frames = frames};
    view.format.sample_rate = sample_rate;
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    return resource;
}

static void assert_rendered_sine(const float *samples, size_t first, size_t last, double frequency,
                                 uint32_t sample_rate, double offset)
{
    const double pi = 3.14159265358979323846;
    for (size_t frame = first; frame < last; frame++) {
        double expected = sin(2.0 * pi * frequency * ((double)frame + offset) / sample_rate);
        assert_float_equal(samples[frame], expected, 2e-3);
    }
}

static void test_sample_rate_and_pitch(void **state)
{
    (void)state;
    static float output[48000];
    sulfur_audio_resource *resource = sine_resource(22050U, 882.0, 11025U);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_set_sample_rate(sound, 48000U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_sound_get_format(sound, &format), SULFUR_STATUS_SUCCESS);
    assert_int_equal(format.sample_rate, 48000U);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);

    sulfur_audio_buffer_view view = mono_view(output, 30000U);
    view.format.sample_rate = 48000U;
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    assert_rendered_sine(output, 40U, 23900U, 882.0, 48000U, 0.0);
    for (size_t frame = 24100U; frame < 30000U; frame++) {
        assert_float_equal(output[frame], 0.0f, 0.0f);
    }
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STARTED, 0U);
    sulfur_audio_sound_event event;
    bool available = false;
    assert_int_equal(sulfur_audio_sound_poll_event(sound, &event, &available), SULFUR_STATUS_SUCCESS);
    assert_true(available);
    assert_int_equal(event.type, SULFUR_AUDIO_SOUND_EVENT_ENDED);
    assert_in_range(event.frame, 24000U, 24030U);

    float pitch = 0.0f;
    assert_int_equal(sulfur_audio_sound_set_pitch(sound, 2.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_pitch(sound, &pitch), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pitch, 2.0f, 0.0f);
    assert_int_equal(sulfur_audio_sound_set_looping(sound, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 30000U), SULFUR_STATUS_SUCCESS);
    view.frames = 4000U;
    assert_int_equal(sulfur_audio_sound_render(sound, 30000U, &view), SULFUR_STATUS_SUCCESS);
    assert_rendered_sine(output, 40U, 4000U, 1764.0, 48000U, 0.0);

    assert_int_equal(sulfur_audio_sound_render(sound, 34000U + 48000U, &view), SULFUR_STATUS_SUCCESS);
    assert_rendered_sine(output, 40U, 4000U, 1764.0, 48000U, 52000.0);

    assert_int_equal(sulfur_audio_sound_set_pitch(sound, 0.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_pitch(sound, 5.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_pitch(NULL, 1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_pitch(NULL, &pitch), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_pitch(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_sample_rate(sound, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_sample_rate(NULL, 48000U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_sample_rate(sound, 100U), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_sound_destroy(sound);
}

sulfur_status sulfur_matrix_multiply_tiled_resident(sulfur_math_context *context, const sulfur_matrix *a,
                                                    const sulfur_matrix *b, sulfur_matrix *out, uint64_t tile_dim);

static sulfur_status exercise_mixer_matrix(sulfur_math_context *context, const sulfur_matrix *a,
                                            const sulfur_matrix *b, sulfur_matrix *out)
{
    if (context == NULL) {
        return sulfur_matrix_multiply(NULL, a, b, out);
    }
    if (getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
        return sulfur_matrix_multiply_tiled_resident(context, a, b, out, 64U);
    }
    return SULFUR_STATUS_DEVICE_LOST;
}

static void test_mixer(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(8U);
    sulfur_audio_sound *sounds[3] = {NULL, NULL, NULL};
    for (size_t index = 0U; index < 3U; index++) {
        assert_int_equal(sulfur_audio_sound_create(resource, &sounds[index]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_sound_start(sounds[index], index * 2U), SULFUR_STATUS_SUCCESS);
    }
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_set_gain(sounds[2], 4.0f), SULFUR_STATUS_SUCCESS);

    sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_S16);
    sulfur_audio_mixer *mixer = NULL;
    assert_int_equal(sulfur_audio_mixer_create(&format, 2U, &mixer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sounds[0]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sounds[0]), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sounds[1]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sounds[2]), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_audio_mixer_remove(mixer, sounds[0]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_remove(mixer, sounds[0]), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sounds[2]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sounds[0]), SULFUR_STATUS_RESOURCE_BUSY);
    size_t count = 0U;
    assert_int_equal(sulfur_audio_mixer_sound_count(mixer, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 2U);
    assert_int_equal(sulfur_audio_mixer_set_gain(mixer, 0.5f), SULFUR_STATUS_SUCCESS);

    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    const sulfur_math_executor executor = {.context = math, .matrix_multiply = exercise_mixer_matrix};
    assert_int_equal(sulfur_audio_mixer_set_acceleration(mixer, &executor), SULFUR_STATUS_SUCCESS);

    int16_t output[600];
    sulfur_audio_buffer_view view = {.format = format, .planes = {output}, .frames = 600U};
    assert_int_equal(sulfur_audio_mixer_render(mixer, 0U, &view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 600U; frame++) {
        double mixed = 0.0;
        if (frame >= 2U && frame < 10U) {
            mixed += ramp(frame - 2U);
        }
        if (frame >= 4U && frame < 12U) {
            mixed += 4.0 * ramp(frame - 4U);
        }
        mixed *= 0.5;
        long expected = mixed >= 32767.0 / 32768.0 ? 32767L : lrint(mixed * 32768.0);
        assert_int_equal(output[frame], expected);
    }
    assert_int_equal(output[11], 32767);
    if (getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
        sulfur_math_diagnostics diagnostics;
        assert_int_equal(sulfur_math_last_diagnostics(math, &diagnostics), SULFUR_STATUS_SUCCESS);
        assert_int_equal(diagnostics.path, SULFUR_MATH_EXECUTION_SCHEDULED);
        printf("Mixer sum: %.3f ms on Vulkan\n", diagnostics.compute_device_seconds * 1000.0);
    }

    sulfur_audio_format stereo = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    float stereo_output[2];
    sulfur_audio_buffer_view stereo_view = {.format = stereo, .planes = {stereo_output}, .frames = 1U};
    assert_int_equal(sulfur_audio_mixer_render(mixer, 600U, &stereo_view), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_mixer_render(mixer, UINT64_MAX, &view), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_mixer_render(mixer, 0U, &view), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_mixer_render(NULL, 0U, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_render(mixer, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_set_gain(mixer, -1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_set_gain(NULL, 1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_add(NULL, sounds[0]), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_remove(mixer, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_sound_count(NULL, &count), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_mixer_destroy(mixer);
    sulfur_math_context_destroy(math);
    sulfur_audio_mixer_destroy(NULL);

    sulfur_audio_mixer *stereo_mixer = NULL;
    assert_int_equal(sulfur_audio_mixer_create(&stereo, 1U, &stereo_mixer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(stereo_mixer, sounds[0]), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_mixer_destroy(stereo_mixer);
    assert_int_equal(sulfur_audio_mixer_create(&stereo, 0U, &stereo_mixer), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(stereo_mixer);
    assert_int_equal(sulfur_audio_mixer_create(NULL, 1U, &stereo_mixer), SULFUR_STATUS_INVALID_ARGUMENT);
    for (size_t index = 0U; index < 3U; index++) {
        sulfur_audio_sound_destroy(sounds[index]);
    }
}

typedef struct collected_blocks {
    float samples[64];
    uint64_t frames[8];
    size_t block_count;
    size_t sample_count;
    sulfur_status result;
} collected_blocks;

static sulfur_status collect_block(void *user, uint64_t frame, const sulfur_audio_buffer_view *samples)
{
    collected_blocks *collected = user;
    collected->frames[collected->block_count++] = frame;
    memcpy(collected->samples + collected->sample_count, samples->planes[0], samples->frames * sizeof(float));
    collected->sample_count += samples->frames;
    return collected->result;
}

static sulfur_audio_mixer *ramp_mixer(sulfur_audio_sound **sound)
{
    sulfur_audio_resource *resource = ramp_resource(20U);
    assert_int_equal(sulfur_audio_sound_create(resource, sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(*sound, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_F32);
    sulfur_audio_mixer *mixer = NULL;
    assert_int_equal(sulfur_audio_mixer_create(&format, 1U, &mixer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, *sound), SULFUR_STATUS_SUCCESS);
    return mixer;
}

static void test_destinations(void **state)
{
    (void)state;
    sulfur_audio_sound *sound = NULL;
    sulfur_audio_mixer *mixer = ramp_mixer(&sound);
    float buffer[12];
    sulfur_audio_buffer_view buffer_view = mono_view(buffer, 12U);
    sulfur_audio_destination *destination = NULL;
    assert_int_equal(sulfur_audio_destination_create_buffer(&buffer_view, &destination), SULFUR_STATUS_SUCCESS);
    uint64_t frame = 1U;
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_destination_writable(destination, &frame, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 0U);
    assert_int_equal(frames, 12U);
    size_t rendered = 0U;
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, 5U, &rendered), SULFUR_STATUS_SUCCESS);
    assert_int_equal(rendered, 5U);
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, SIZE_MAX, &rendered), SULFUR_STATUS_SUCCESS);
    assert_int_equal(rendered, 7U);
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, SIZE_MAX, &rendered), SULFUR_STATUS_SUCCESS);
    assert_int_equal(rendered, 0U);
    for (size_t index = 0U; index < 12U; index++) {
        assert_float_equal(buffer[index], ramp(index), 0.0f);
    }
    sulfur_audio_format format;
    assert_int_equal(sulfur_audio_destination_get_format(destination, &format), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&format, &buffer_view.format));
    sulfur_audio_destination_destroy(destination);

    collected_blocks collected = {.result = SULFUR_STATUS_SUCCESS};
    assert_int_equal(sulfur_audio_destination_create_callback(&format, 3U, collect_block, &collected, &destination),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_destination_writable(destination, &frame, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 0U);
    assert_int_equal(frames, SIZE_MAX);
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, 8U, &rendered), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(rendered, 0U);
    assert_int_equal(collected.block_count, 0U);
    sulfur_audio_destination_destroy(destination);

    sulfur_audio_mixer_destroy(mixer);
    sulfur_audio_sound_destroy(sound);
    mixer = ramp_mixer(&sound);
    assert_int_equal(sulfur_audio_destination_create_callback(&format, 3U, collect_block, &collected, &destination),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, 8U, &rendered), SULFUR_STATUS_SUCCESS);
    assert_int_equal(rendered, 8U);
    assert_int_equal(collected.block_count, 3U);
    assert_int_equal(collected.frames[2], 6U);
    collected.result = SULFUR_STATUS_TRANSFER_FAILED;
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, 4U, &rendered), SULFUR_STATUS_TRANSFER_FAILED);
    assert_int_equal(rendered, 3U);
    assert_int_equal(collected.frames[3], 8U);
    assert_int_equal(sulfur_audio_destination_writable(destination, &frame, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frame, 11U);
    for (size_t index = 0U; index < 11U; index++) {
        assert_float_equal(collected.samples[index], ramp(index), 0.0f);
    }
    sulfur_audio_destination_destroy(destination);

    sulfur_audio_format stereo = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    assert_int_equal(sulfur_audio_destination_create_callback(&stereo, 4U, collect_block, &collected, &destination),
                     SULFUR_STATUS_SUCCESS);
    size_t blocks = collected.block_count;
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, destination, 4U, &rendered), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(collected.block_count, blocks);
    sulfur_audio_destination_destroy(destination);
    sulfur_audio_destination_destroy(NULL);

    assert_int_equal(sulfur_audio_destination_create_callback(&format, 0U, collect_block, NULL, &destination),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(destination);
    assert_int_equal(sulfur_audio_destination_create_callback(&format, 4U, NULL, NULL, &destination),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_destination_create_callback(NULL, 4U, collect_block, NULL, &destination),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    buffer_view.planes[0] = NULL;
    assert_int_equal(sulfur_audio_destination_create_buffer(&buffer_view, &destination),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_destination_create_buffer(NULL, &destination), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_destination_create_stream(NULL, 4U, &destination), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_destination_writable(NULL, &frame, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_destination_get_format(NULL, &format), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_render_to(NULL, destination, 1U, &rendered), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_render_to(mixer, NULL, 1U, &rendered), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_mixer_destroy(mixer);
    sulfur_audio_sound_destroy(sound);
}

static void test_stream_destination(void **state)
{
    (void)state;
    sulfur_audio_sound *sound = NULL;
    sulfur_audio_mixer *mixer = ramp_mixer(&sound);
    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()), SULFUR_STATUS_SUCCESS);
    sulfur_audio_playback_description desc = {.format = mono_format(SULFUR_AUDIO_SAMPLE_S16), .queue_frames = 8U};
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);
    sulfur_audio_destination *destination = NULL;
    assert_int_equal(sulfur_audio_destination_create_stream(stream, 0U, &destination),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_destination_create_stream(stream, 3U, &destination), SULFUR_STATUS_SUCCESS);

    sulfur_audio_resource *resource = ramp_resource(20U);
    sulfur_audio_sound *second = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &second), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(second, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_gain(second, 0.25f), SULFUR_STATUS_SUCCESS);
    sulfur_audio_mixer_destroy(mixer);
    assert_int_equal(sulfur_audio_mixer_create(&desc.format, 2U, &mixer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, sound), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_add(mixer, second), SULFUR_STATUS_SUCCESS);
    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_mixer_set_acceleration(mixer, sulfur_math_context_executor(math)),
                     SULFUR_STATUS_SUCCESS);

    size_t frames = 0U;
    assert_int_equal(sulfur_audio_mixer_service_stream(mixer, destination, 9U, 3U, &frames),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_mixer_service_stream(mixer, destination, 8U, 9U, &frames),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(frames, 0U);
    float rendered[5];
    sulfur_audio_buffer_view rendered_view = mono_view(rendered, 5U);
    for (size_t pass = 0U; pass < 4U; pass++) {
        assert_int_equal(sulfur_audio_mixer_service_stream(mixer, destination, 8U, pass == 0U ? 8U : 3U, &frames),
                         SULFUR_STATUS_SUCCESS);
        assert_int_equal(frames, pass == 0U ? 8U : 5U);
        sulfur_math_diagnostics diagnostics;
        assert_int_equal(sulfur_math_last_diagnostics(math, &diagnostics), SULFUR_STATUS_SUCCESS);
        assert_int_equal(diagnostics.path, pass == 0U ? SULFUR_MATH_EXECUTION_NONE : SULFUR_MATH_EXECUTION_NATIVE);
        assert_int_equal(sulfur_audio_mixer_service_stream(mixer, destination, 8U, 3U, &frames),
                         SULFUR_STATUS_SUCCESS);
        assert_int_equal(frames, 0U);
        assert_int_equal(sulfur_audio_offline_render(stream, &rendered_view), SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < 5U; index++) {
            size_t timeline = pass * 5U + index;
            float quantized = fminf(lrintf(1.25f * ramp(timeline) * 32768.0f), 32767.0f) / 32768.0f;
            float expected = timeline < 20U ? quantized : 0.0f;
            assert_float_equal(rendered[index], expected, 1e-6);
        }
    }
    sulfur_audio_sound_destroy(second);
    assert_int_equal(sulfur_audio_mixer_set_acceleration(mixer, NULL), SULFUR_STATUS_SUCCESS);
    sulfur_math_context_destroy(math);
    sulfur_audio_destination_destroy(destination);
    sulfur_audio_context_destroy(context);
    sulfur_audio_mixer_destroy(mixer);
    sulfur_audio_sound_destroy(sound);
}

static double measured_frequency(const float *samples, size_t frames, size_t stride, uint32_t sample_rate)
{
    size_t first = 0U;
    size_t last = 0U;
    size_t crossings = 0U;
    for (size_t frame = 1U; frame < frames; frame++) {
        if (samples[(frame - 1U) * stride] < 0.0f && samples[frame * stride] >= 0.0f) {
            if (crossings == 0U) {
                first = frame;
            }
            last = frame;
            crossings++;
        }
    }
    return crossings < 2U ? 0.0 : (double)(crossings - 1U) * sample_rate / (double)(last - first);
}

static float peak(const float *samples, size_t first, size_t last, size_t stride, size_t offset)
{
    float largest = 0.0f;
    for (size_t frame = first; frame < last; frame++) {
        largest = fmaxf(largest, fabsf(samples[frame * stride + offset]));
    }
    return largest;
}

static void test_synth_notes(void **state)
{
    (void)state;
    static float output[2 * 24000];
    sulfur_audio_format format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_synth *synth = NULL;
    assert_int_equal(sulfur_audio_synth_create(&format, 4U, 16U, &synth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 0U, 0xC0U, 72U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 100U, 0x90U, 69U, 127U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 12000U, 0x80U, 69U, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = {.format = format, .planes = {output}, .frames = 24000U};
    assert_int_equal(sulfur_audio_synth_render(synth, 0U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(peak(output, 0U, 100U, 2U, 0U), 0.0f, 0.0f);
    assert_true(output[2U * 101U] != 0.0f || output[2U * 102U] != 0.0f);
    assert_float_equal(measured_frequency(output + 2U * 6000U, 6000U, 2U, 48000U), 440.0, 1.0);
    assert_float_equal(peak(output, 6000U, 12000U, 2U, 0U), peak(output, 6000U, 12000U, 2U, 1U), 1e-4);
    assert_true(peak(output, 6000U, 12000U, 2U, 0U) > 0.05f);
    assert_float_equal(peak(output, 20000U, 24000U, 2U, 0U), 0.0f, 0.0f);
    size_t active = 1U;
    assert_int_equal(sulfur_audio_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 0U);

    assert_int_equal(sulfur_audio_synth_send(synth, 24000U, 0xB0U, 10U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 24000U, 0xE0U, 0x7FU, 0x7FU), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 24000U, 0x90U, 69U, 100U), SULFUR_STATUS_SUCCESS);
    view.frames = 12000U;
    assert_int_equal(sulfur_audio_synth_render(synth, 24000U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(measured_frequency(output + 2U * 4000U, 8000U, 2U, 48000U), 493.88, 1.5);
    assert_true(peak(output, 4000U, 12000U, 2U, 0U) > 0.05f);
    assert_float_equal(peak(output, 4000U, 12000U, 2U, 1U), 0.0f, 1e-6);

    assert_int_equal(sulfur_audio_synth_send(synth, 36000U, 0xB0U, 64U, 127U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 36000U, 0x80U, 69U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_advance(synth, 96000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 1U);
    assert_int_equal(sulfur_audio_synth_send(synth, 96000U, 0xB0U, 64U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_advance(synth, 120000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 0U);
    assert_int_equal(sulfur_audio_synth_advance(synth, 100000U), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_synth_render(synth, 100000U, &view), SULFUR_STATUS_INVALID_RANGE);

    for (uint8_t note = 60U; note < 63U; note++) {
        assert_int_equal(sulfur_audio_synth_send(synth, 120000U, 0x91U, note, 90U), SULFUR_STATUS_SUCCESS);
    }
    for (uint8_t note = 35U; note < 37U; note++) {
        assert_int_equal(sulfur_audio_synth_send(synth, 120000U, 0x99U, note, 90U), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_audio_synth_advance(synth, 120001U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 4U);
    assert_int_equal(sulfur_audio_synth_send(synth, 120001U, 0xB1U, 123U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 120001U, 0xB9U, 120U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_advance(synth, 150000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 0U);
    sulfur_audio_synth_destroy(synth);
    sulfur_audio_synth_destroy(NULL);
}

static void test_synth_contract(void **state)
{
    (void)state;
    sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_F32);
    sulfur_audio_synth *synth = (sulfur_audio_synth *)1;
    assert_int_equal(sulfur_audio_synth_create(&format, 0U, 4U, &synth), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(synth);
    assert_int_equal(sulfur_audio_synth_create(&format, 4U, 0U, &synth), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_create(NULL, 4U, 4U, &synth), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_create(&format, 4U, 2U, &synth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 5U, 0x7FU, 0U, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_send(synth, 5U, 0x90U, 0x80U, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_send(synth, 5U, 0x90U, 0U, 0x80U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_send(synth, 5U, 0xF8U, 0U, 0U), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_synth_send(synth, 5U, 0x90U, 60U, 64U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 4U, 0x80U, 60U, 0U), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_synth_send(synth, 6U, 0x80U, 60U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(synth, 7U, 0xA0U, 60U, 0U), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_audio_synth_send(NULL, 7U, 0x90U, 60U, 0U), SULFUR_STATUS_INVALID_ARGUMENT);

    float output[8];
    sulfur_audio_buffer_view view = mono_view(output, 8U);
    view.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_synth_render(synth, 0U, &view), SULFUR_STATUS_UNSUPPORTED);
    view.format.sample_rate = 48000U;
    assert_int_equal(sulfur_audio_synth_render(synth, UINT64_MAX, &view), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_synth_render(NULL, 0U, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_render(synth, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_advance(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_reset(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    size_t active = 0U;
    assert_int_equal(sulfur_audio_synth_active_voices(NULL, &active), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_synth_generate(synth, 0U, &view, NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create_generator(&format, sulfur_audio_synth_generate, synth, &sound),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_gain(sound, 2.0f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    float direct[8];
    sulfur_audio_synth *twin = NULL;
    assert_int_equal(sulfur_audio_synth_create(&format, 4U, 2U, &twin), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(twin, 5U, 0x90U, 60U, 64U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_send(twin, 6U, 0x80U, 60U, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view direct_view = mono_view(direct, 8U);
    assert_int_equal(sulfur_audio_synth_render(twin, 0U, &direct_view), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 8U; frame++) {
        assert_float_equal(output[frame], 2.0f * direct[frame], 1e-7);
    }
    assert_true(direct[6] != 0.0f);
    sulfur_audio_sound_destroy(sound);
    sulfur_audio_synth_destroy(twin);
    assert_int_equal(sulfur_audio_synth_reset(synth), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_synth_render(synth, 0U, &view), SULFUR_STATUS_SUCCESS);
    sulfur_audio_synth_destroy(synth);

#ifdef __linux__
    for (unsigned failure = 1U; failure <= 5U; failure++) {
        synth = (sulfur_audio_synth *)1;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_synth_create(&format, 4U, 4U, &synth), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(synth);
    }
    calloc_failure_countdown = 0U;
#endif
}

static void test_spatial_state(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(2U);
    sulfur_audio_sound *first = NULL;
    sulfur_audio_sound *second = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_create(resource, &second), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);

    sulfur_audio_sound_spatial spatial = {0};
    assert_int_equal(sulfur_audio_sound_get_spatial(first, &spatial), SULFUR_STATUS_SUCCESS);
    assert_true(spatial.spatialize);
    assert_float_equal(spatial.direction[2], 1.0, 0.0);
    assert_float_equal(spatial.min_front, 1.0, 0.0);
    assert_float_equal(spatial.max_back, 10.0, 0.0);

    spatial = (sulfur_audio_sound_spatial){.position = {1.0, 2.0, -3.0}, .direction = {0.0, 0.0, -2.0},
                                           .min_front = 0.0, .min_back = 2.0, .max_front = 5.0, .max_back = 2.0};
    assert_int_equal(sulfur_audio_sound_set_spatial(first, &spatial), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound_spatial stored;
    assert_int_equal(sulfur_audio_sound_get_spatial(first, &stored), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(&stored, &spatial, sizeof(spatial));
    assert_int_equal(sulfur_audio_sound_get_spatial(second, &stored), SULFUR_STATUS_SUCCESS);
    assert_true(stored.spatialize);
    assert_float_equal(stored.position[0], 0.0, 0.0);

    sulfur_audio_sound_spatial invalid = spatial;
    invalid.direction[2] = 0.0;
    assert_int_equal(sulfur_audio_sound_set_spatial(first, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = spatial;
    invalid.position[1] = NAN;
    assert_int_equal(sulfur_audio_sound_set_spatial(first, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = spatial;
    invalid.max_front = -1.0;
    assert_int_equal(sulfur_audio_sound_set_spatial(first, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = spatial;
    invalid.max_back = 1.0;
    assert_int_equal(sulfur_audio_sound_set_spatial(first, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = spatial;
    invalid.min_front = INFINITY;
    assert_int_equal(sulfur_audio_sound_set_spatial(first, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_spatial(first, &stored), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(&stored, &spatial, sizeof(spatial));

    assert_int_equal(sulfur_audio_sound_set_gain(first, -0.5f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_gain(first, INFINITY), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_gain(first, NAN), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_sound_destroy(first);
    sulfur_audio_sound_destroy(second);
}

static sulfur_status generate_ones(void *user, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                   size_t *frames_generated)
{
    (void)user;
    (void)frame;
    float *samples = destination->planes[0];
    for (size_t index = 0U; index < destination->frames; index++) {
        samples[index] = 1.0f;
    }
    *frames_generated = destination->frames;
    return SULFUR_STATUS_SUCCESS;
}

static void test_parameter_ramps(void **state)
{
    (void)state;
    const sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_F32);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create_generator(&format, generate_ones, NULL, &sound), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    static float output[2048];

    assert_int_equal(sulfur_audio_sound_ramp(NULL, SULFUR_AUDIO_SOUND_GAIN, 0.0f, 0U, 1U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, -1.0f, 0U, 1U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, NAN, 0U, 1U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_PITCH, 0.0f, 0U, 1U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_PITCH, 5.0f, 0U, 1U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp(sound, (sulfur_audio_sound_parameter)99, 1.0f, 0U, 1U),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 0.5f, 10U, UINT64_MAX),
                     SULFUR_STATUS_INVALID_RANGE);

    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 0.0f, 100U, 100U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = mono_view(output, 300U);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[0], 1.0f, 0.0f);
    assert_float_equal(output[100], 1.0f, 1e-6f);
    assert_float_equal(output[150], 0.5f, 1e-6f);
    assert_float_equal(output[199], 0.01f, 1e-6f);
    assert_float_equal(output[200], 0.0f, 0.0f);
    assert_float_equal(output[299], 0.0f, 0.0f);
    float gain = 1.0f;
    assert_int_equal(sulfur_audio_sound_get_gain(sound, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 0.0f, 0.0f);

    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 1.0f, 250U, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 0.5f, 320U, 10U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 1.0f, 340U, 0U), SULFUR_STATUS_SUCCESS);
    view.frames = 100U;
    assert_int_equal(sulfur_audio_sound_render(sound, 300U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[0], 1.0f, 0.0f);
    assert_float_equal(output[25], 0.75f, 1e-6f);
    assert_float_equal(output[35], 0.5f, 1e-6f);
    assert_float_equal(output[39], 0.5f, 1e-6f);
    assert_float_equal(output[40], 1.0f, 0.0f);

    for (uint64_t ramp_index = 0U; ramp_index < SULFUR_AUDIO_SOUND_RAMP_CAPACITY; ramp_index++) {
        assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 0.25f, 500U + ramp_index * 10U, 5U),
                         SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 0.5f, 600U, 5U),
                     SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_GAIN, 0.5f, 505U, 5U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_gain(sound, 2.0f), SULFUR_STATUS_SUCCESS);
    view.frames = 300U;
    assert_int_equal(sulfur_audio_sound_render(sound, 400U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[110], 2.0f, 0.0f);
    assert_float_equal(output[299], 2.0f, 0.0f);

    float pitch = 0.0f;
    assert_int_equal(sulfur_audio_sound_ramp(sound, SULFUR_AUDIO_SOUND_PITCH, 2.0f, 1000U, 1024U),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_pitch(sound, &pitch), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pitch, 1.0f, 0.0f);
    view.frames = 812U;
    assert_int_equal(sulfur_audio_sound_render(sound, 700U, &view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_pitch(sound, &pitch), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pitch, 1.5f, 1e-6f);
    view.frames = 1024U;
    assert_int_equal(sulfur_audio_sound_render(sound, 1512U, &view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_pitch(sound, &pitch), SULFUR_STATUS_SUCCESS);
    assert_float_equal(pitch, 2.0f, 0.0f);
    assert_float_equal(output[1000], 2.0f, 1e-3f);

    const sulfur_audio_sound_spatial moved = {.position = {10.0, 0.0, -4.0}, .direction = {0.0, 0.0, -1.0},
                                              .min_front = 3.0, .min_back = 1.0, .max_front = 30.0,
                                              .max_back = 10.0};
    sulfur_audio_sound_spatial spatial;
    sulfur_audio_sound_spatial invalid = moved;
    invalid.max_front = 1.0;
    assert_int_equal(sulfur_audio_sound_ramp_spatial(sound, &invalid, 3000U, 1000U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp_spatial(NULL, &moved, 3000U, 1000U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp_spatial(sound, NULL, 3000U, 1000U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_ramp_spatial(sound, &moved, 3000U, 1000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_spatial(sound, &spatial), SULFUR_STATUS_SUCCESS);
    assert_true(spatial.spatialize);
    assert_float_equal(spatial.position[0], 0.0, 0.0);
    view.frames = 964U;
    assert_int_equal(sulfur_audio_sound_render(sound, 2536U, &view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_spatial(sound, &spatial), SULFUR_STATUS_SUCCESS);
    assert_false(spatial.spatialize);
    assert_float_equal(spatial.position[0], 5.0, 1e-9);
    assert_float_equal(spatial.position[2], -2.0, 1e-9);
    assert_float_equal(spatial.direction[2], -1.0, 0.0);
    assert_float_equal(spatial.min_front, 2.0, 1e-9);
    assert_float_equal(spatial.max_front, 20.0, 1e-9);
    view.frames = 1000U;
    assert_int_equal(sulfur_audio_sound_render(sound, 3500U, &view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_spatial(sound, &spatial), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(&spatial, &moved, sizeof(spatial));
    sulfur_audio_sound_destroy(sound);
}

static void test_streamed_sound(void **state)
{
    (void)state;
    const sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_F32);
    sulfur_audio_sound *sound = (sulfur_audio_sound *)&format;
    assert_int_equal(sulfur_audio_sound_create_stream(NULL, 8U, &sound), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(sound);
    assert_int_equal(sulfur_audio_sound_create_stream(&format, 0U, &sound), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_create_stream(&format, 8U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_resource *resource = ramp_resource(2U);
    sulfur_audio_sound *stored = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &stored), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_source *source = (sulfur_audio_source *)&format;
    assert_int_equal(sulfur_audio_sound_get_stream(stored, &source), SULFUR_STATUS_UNSUPPORTED);
    assert_null(source);
    size_t frames = 0U;
    uint64_t starved = 0U;
    assert_int_equal(sulfur_audio_source_stream_writable(NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_stream_end(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_stream_clear(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_stream_starved(NULL, &starved), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_sound_destroy(stored);

    assert_int_equal(sulfur_audio_sound_create_stream(&format, 8U, &sound), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_get_stream(NULL, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_stream(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_stream(sound, &source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_looping(sound, true), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_source_stream_writable(source, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_source_stream_writable(source, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 8U);

    int16_t pcm[6] = {16384, 8192, 4096, 2048, 1024, 512};
    sulfur_audio_buffer_view samples = {.format = mono_format(SULFUR_AUDIO_SAMPLE_S16), .planes = {pcm}, .frames = 6U};
    size_t written = 99U;
    assert_int_equal(sulfur_audio_source_stream_write(source, NULL, &written), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(written, 0U);
    assert_int_equal(sulfur_audio_source_stream_write(source, &samples, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_buffer_view other_rate = samples;
    other_rate.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_source_stream_write(source, &other_rate, &written), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_source_stream_write(source, &samples, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 6U);
    assert_int_equal(sulfur_audio_source_stream_write(source, &samples, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 2U);
    assert_int_equal(sulfur_audio_source_stream_writable(source, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);

    float output[16];
    sulfur_audio_buffer_view view = mono_view(output, 10U);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[0], 0.5f, 0.0f);
    assert_float_equal(output[5], 1.0f / 64.0f, 0.0f);
    assert_float_equal(output[6], 0.5f, 0.0f);
    assert_float_equal(output[7], 0.25f, 0.0f);
    assert_float_equal(output[8], 0.0f, 0.0f);
    assert_float_equal(output[9], 0.0f, 0.0f);
    sulfur_audio_sound_status status;
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.state, SULFUR_AUDIO_SOUND_PLAYING);
    assert_int_equal(status.starved_frames, 2U);
    assert_int_equal(status.duration_frames, 0U);
    assert_false(status.ended);

    samples.frames = 3U;
    assert_int_equal(sulfur_audio_source_stream_write(source, &samples, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_stream_end(source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_stream_write(source, &samples, &written), SULFUR_STATUS_INVALID_ARGUMENT);
    view.frames = 5U;
    assert_int_equal(sulfur_audio_sound_render(sound, 10U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[0], 0.5f, 0.0f);
    assert_float_equal(output[2], 0.125f, 0.0f);
    assert_float_equal(output[3], 0.0f, 0.0f);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_STARTED, 0U);
    assert_event(sound, SULFUR_AUDIO_SOUND_EVENT_ENDED, 13U);
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_true(status.ended);
    assert_int_equal(status.starved_frames, 2U);

    assert_int_equal(sulfur_audio_source_stream_clear(source), SULFUR_STATUS_SUCCESS);
    samples.frames = 4U;
    assert_int_equal(sulfur_audio_source_stream_write(source, &samples, &written), SULFUR_STATUS_SUCCESS);
    assert_int_equal(written, 4U);
    assert_int_equal(sulfur_audio_sound_start(sound, 20U), SULFUR_STATUS_SUCCESS);
    view.frames = 4U;
    assert_int_equal(sulfur_audio_sound_render(sound, 18U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[1], 0.0f, 0.0f);
    assert_float_equal(output[2], 0.5f, 0.0f);
    assert_float_equal(output[3], 0.25f, 0.0f);
    assert_int_equal(sulfur_audio_sound_render(sound, 30U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[0], 0.0f, 0.0f);
    assert_int_equal(sulfur_audio_source_stream_writable(source, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 8U);
    assert_int_equal(sulfur_audio_source_stream_starved(source, &starved), SULFUR_STATUS_SUCCESS);
    assert_int_equal(starved, 6U);
    sulfur_audio_sound_destroy(sound);

    assert_int_equal(sulfur_audio_source_create_stream(&format, 4U, &source), SULFUR_STATUS_SUCCESS);
    float direct[4];
    view.frames = 4U;
    view.planes[0] = direct;
    assert_int_equal(sulfur_audio_source_read(source, &view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 4U);
    assert_int_equal(sulfur_audio_source_stream_end(source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_source_read(source, &view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);
    sulfur_audio_source_destroy(source);
}

static sulfur_audio_sound *stereo_sound(void)
{
    float samples[8] = {0.0f};
    sulfur_audio_buffer_view view = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                     .planes = {samples},
                                     .frames = 4U};
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    return sound;
}

static void test_elements(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(4U);
    sulfur_audio_sound *mono = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &mono), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_sound *stereo = stereo_sound();

    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(mono, &object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_element_kind kind = 0;
    assert_int_equal(sulfur_audio_element_get_kind(object, &kind), SULFUR_STATUS_SUCCESS);
    assert_int_equal(kind, SULFUR_AUDIO_ELEMENT_OBJECT_BASED);
    sulfur_audio_sound *borrowed = NULL;
    assert_int_equal(sulfur_audio_element_get_sound(object, &borrowed), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(borrowed, mono);
    sulfur_audio_polar position = {0};
    assert_int_equal(sulfur_audio_element_get_position(object, &position), SULFUR_STATUS_SUCCESS);
    assert_float_equal(position.azimuth_degrees, 0.0, 0.0);
    assert_float_equal(position.elevation_degrees, 0.0, 0.0);
    assert_float_equal(position.distance, 1.0, 0.0);
    sulfur_audio_polar moved = {.azimuth_degrees = 45.0, .elevation_degrees = 30.0, .distance = 0.5};
    assert_int_equal(sulfur_audio_element_set_position(object, &moved), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_get_position(object, &position), SULFUR_STATUS_SUCCESS);
    assert_float_equal(position.azimuth_degrees, 45.0, 0.0);
    assert_float_equal(position.elevation_degrees, 30.0, 0.0);
    assert_float_equal(position.distance, 0.5, 0.0);
    sulfur_audio_polar overhead_beyond = {.elevation_degrees = 91.0, .distance = 1.0};
    assert_int_equal(sulfur_audio_element_set_position(object, &overhead_beyond), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_polar behind_listener = {.distance = -1.0};
    assert_int_equal(sulfur_audio_element_set_position(object, &behind_listener), SULFUR_STATUS_INVALID_ARGUMENT);
    float gain = 0.0f;
    assert_int_equal(sulfur_audio_element_get_gain(object, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 1.0f, 0.0f);
    assert_int_equal(sulfur_audio_element_set_gain(object, 0.25f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_get_gain(object, &gain), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gain, 0.25f, 0.0f);
    assert_int_equal(sulfur_audio_element_set_gain(object, -1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_element_set_gain(object, NAN), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_element *rejected = (sulfur_audio_element *)1;
    assert_int_equal(sulfur_audio_element_create_object_based(stereo, &rejected), SULFUR_STATUS_UNSUPPORTED);
    assert_null(rejected);

    sulfur_audio_element *channels = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(stereo, &channels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_get_kind(channels, &kind), SULFUR_STATUS_SUCCESS);
    assert_int_equal(kind, SULFUR_AUDIO_ELEMENT_CHANNEL_BASED);
    assert_int_equal(sulfur_audio_element_set_position(channels, &moved), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_element_get_position(channels, &position), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_element_create_channel_based(NULL, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(rejected);
    assert_int_equal(sulfur_audio_element_create_channel_based(stereo, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_element_get_kind(NULL, &kind), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_element_destroy(channels);
    sulfur_audio_element_destroy(object);
    sulfur_audio_element_destroy(NULL);
    sulfur_audio_sound_destroy(stereo);
    sulfur_audio_sound_destroy(mono);
}

static sulfur_audio_sound *steady_sound(const sulfur_audio_layout *layout, const float *levels, size_t frames)
{
    static float samples[SULFUR_AUDIO_MAX_CHANNELS * 1024];
    assert_true(frames <= 1024U);
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = 48000U},
                                     .frames = frames};
    assert_int_equal(sulfur_audio_layout_fill_format(layout, &view.format), SULFUR_STATUS_SUCCESS);
    for (uint32_t channel = 0U; channel < layout->speaker_count; channel++) {
        view.planes[channel] = &samples[channel * frames];
        for (size_t frame = 0U; frame < frames; frame++) {
            samples[channel * frames + frame] = levels[channel];
        }
    }
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static sulfur_audio_layout standard_layout(sulfur_audio_standard_layout standard)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(standard, &layout), SULFUR_STATUS_SUCCESS);
    return layout;
}

static void render_layout(sulfur_audio_renderer *renderer, uint64_t frame, float *samples, size_t frames)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_renderer_get_layout(renderer, &layout), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = 48000U},
                                     .frames = frames};
    sulfur_audio_layout_fill_format(&layout, &view.format);
    for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
        view.planes[speaker] = &samples[speaker * frames];
    }
    assert_int_equal(sulfur_audio_renderer_render(renderer, frame, &view), SULFUR_STATUS_SUCCESS);
}

static void assert_pan(sulfur_audio_standard_layout standard, double azimuth, double elevation,
                       const float *expected)
{
    sulfur_audio_layout layout = standard_layout(standard);
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    assert_int_equal(sulfur_audio_layout_pan(&layout, azimuth, elevation, gains), SULFUR_STATUS_SUCCESS);
    double power = 0.0;
    for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
        assert_float_equal(gains[speaker], expected[speaker], 1e-5);
        power += (double)gains[speaker] * gains[speaker];
    }
    assert_float_equal(power, 1.0, 1e-5);
}

static void test_layout_panning(void **state)
{
    (void)state;
    const float half_power = 0.70710678f;
    assert_pan(SULFUR_AUDIO_LAYOUT_STEREO, 0.0, 0.0, (float[]){half_power, half_power});
    assert_pan(SULFUR_AUDIO_LAYOUT_STEREO, 30.0, 0.0, (float[]){1.0f, 0.0f});
    assert_pan(SULFUR_AUDIO_LAYOUT_STEREO, 80.0, 0.0, (float[]){1.0f, 0.0f});
    assert_pan(SULFUR_AUDIO_LAYOUT_STEREO, -150.0, 0.0, (float[]){0.0f, 1.0f});
    assert_pan(SULFUR_AUDIO_LAYOUT_MONO, 120.0, 45.0, (float[]){1.0f});
    assert_pan(SULFUR_AUDIO_LAYOUT_5_1, -110.0, 0.0, (float[]){0, 0, 0, 0, 0, 1.0f});
    assert_pan(SULFUR_AUDIO_LAYOUT_5_1, 180.0, 0.0, (float[]){0, 0, 0, 0, half_power, half_power});
    assert_pan(SULFUR_AUDIO_LAYOUT_7_1_4, 135.0, 30.0, (float[]){0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1.0f, 0});
    assert_pan(SULFUR_AUDIO_LAYOUT_7_1_4, 0.0, 90.0,
               (float[]){0, 0, 0, 0, 0, 0, 0, 0, half_power, half_power, 0, 0});
    assert_pan(SULFUR_AUDIO_LAYOUT_5_1_2, 0.0, 15.0,
               (float[]){0, 0, half_power, 0, 0, 0, 0.5f, 0.5f});
    assert_pan(SULFUR_AUDIO_LAYOUT_5_1_2, 180.0, 30.0,
               (float[]){0, 0, 0, 0, half_power, half_power, 0, 0});

    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    assert_int_equal(sulfur_audio_layout_pan(&stereo, 10.0, 0.0, gains), SULFUR_STATUS_SUCCESS);
    assert_true(gains[0] > gains[1] && gains[1] > 0.0f);
    assert_int_equal(sulfur_audio_layout_pan(&stereo, NAN, 0.0, gains), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_pan(NULL, 0.0, 0.0, gains), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_pan(&stereo, 0.0, 0.0, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_layout only_bass = {.speaker_count = 1U, .speakers = {{SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY, 0, 0}}};
    assert_int_equal(sulfur_audio_layout_pan(&only_bass, 0.0, 0.0, gains), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], 0.0f, 0.0f);
}

static void test_channel_rendering(void **state)
{
    (void)state;
    sulfur_audio_layout surround = standard_layout(SULFUR_AUDIO_LAYOUT_5_1);
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_sound *pair = steady_sound(&stereo, (float[]){0.25f, 0.5f}, 1024U);
    sulfur_audio_sound *film = steady_sound(&surround, (float[]){0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f}, 1024U);
    sulfur_audio_element *pair_element = NULL;
    sulfur_audio_element *film_element = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(pair, &pair_element), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_create_channel_based(film, &film_element), SULFUR_STATUS_SUCCESS);

    sulfur_audio_renderer *upmix = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&surround, 48000U, 2U, &upmix), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(upmix, pair_element), SULFUR_STATUS_SUCCESS);
    static float output[6 * 300];
    render_layout(upmix, 0U, output, 300U);
    const float expected_upmix[] = {0.25f, 0.5f, 0.0f, 0.0f, 0.0f, 0.0f};
    for (uint32_t speaker = 0U; speaker < 6U; speaker++) {
        assert_float_equal(output[speaker * 300U], expected_upmix[speaker], 1e-6);
        assert_float_equal(output[speaker * 300U + 299U], expected_upmix[speaker], 1e-6);
    }

    sulfur_audio_renderer *downmix = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, 48000U, 1U, &downmix), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(downmix, film_element), SULFUR_STATUS_SUCCESS);
    render_layout(downmix, 0U, output, 300U);
    const float center = 0.3f * 0.70710678f;
    assert_float_equal(output[0], 0.1f + center + 0.5f, 1e-6);
    assert_float_equal(output[300], 0.2f + center + 0.6f, 1e-6);

    assert_int_equal(sulfur_audio_element_set_gain(film_element, 0.0f), SULFUR_STATUS_SUCCESS);
    render_layout(downmix, 300U, output, 300U);
    assert_true(output[0] < 0.9f + center && output[0] > 0.0f);
    assert_true(output[127] < output[0]);
    assert_float_equal(output[255], 0.0f, 1e-6);
    assert_float_equal(output[299], 0.0f, 0.0f);

    size_t count = 0U;
    assert_int_equal(sulfur_audio_renderer_element_count(downmix, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 1U);
    assert_int_equal(sulfur_audio_renderer_add(downmix, film_element), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_add(downmix, pair_element), SULFUR_STATUS_RESOURCE_BUSY);
    assert_int_equal(sulfur_audio_renderer_remove(downmix, pair_element), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_remove(downmix, film_element), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_element_count(downmix, &count), SULFUR_STATUS_SUCCESS);
    assert_int_equal(count, 0U);

    float two_frames[4];
    sulfur_audio_buffer_view mono_destination = mono_view(two_frames, 2U);
    assert_int_equal(sulfur_audio_renderer_render(downmix, 600U, &mono_destination), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_buffer_view other_rate = {.format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED),
                                           .planes = {two_frames},
                                           .frames = 2U};
    other_rate.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_renderer_render(downmix, 600U, &other_rate), SULFUR_STATUS_UNSUPPORTED);
    other_rate.format.sample_rate = 48000U;
    assert_int_equal(sulfur_audio_renderer_render(downmix, 600U, &other_rate), SULFUR_STATUS_SUCCESS);
    assert_float_equal(two_frames[0], 0.0f, 0.0f);

    sulfur_audio_sound *slow = steady_sound(&stereo, (float[]){1.0f, 1.0f}, 4U);
    assert_int_equal(sulfur_audio_sound_set_sample_rate(slow, 44100U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_element *slow_element = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(slow, &slow_element), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(upmix, slow_element), SULFUR_STATUS_UNSUPPORTED);

    sulfur_audio_renderer *rejected = (sulfur_audio_renderer *)1;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, 0U, 1U, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(rejected);
    assert_int_equal(sulfur_audio_renderer_create(&stereo, 48000U, 0U, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_create(NULL, 48000U, 1U, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_render(NULL, 0U, &other_rate), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_renderer_destroy(downmix);
    sulfur_audio_renderer_destroy(upmix);
    sulfur_audio_renderer_destroy(NULL);
    sulfur_audio_element_destroy(slow_element);
    sulfur_audio_element_destroy(film_element);
    sulfur_audio_element_destroy(pair_element);
    sulfur_audio_sound_destroy(slow);
    sulfur_audio_sound_destroy(film);
    sulfur_audio_sound_destroy(pair);
}

static void assert_located(const sulfur_audio_listener *listener, sulfur_vec3d point, double azimuth,
                           double elevation, double distance)
{
    sulfur_audio_polar polar;
    assert_int_equal(sulfur_audio_listener_locate(listener, point, &polar), SULFUR_STATUS_SUCCESS);
    assert_float_equal(polar.azimuth_degrees, azimuth, 1e-9);
    assert_float_equal(polar.elevation_degrees, elevation, 1e-9);
    assert_float_equal(polar.distance, distance, 1e-9);
}

static void test_listener(void **state)
{
    (void)state;
    sulfur_audio_listener listener = sulfur_audio_listener_default();
    assert_int_equal(sulfur_audio_listener_validate(&listener), SULFUR_STATUS_SUCCESS);
    assert_located(&listener, sulfur_vec3d_make(0.0, 0.0, -2.0), 0.0, 0.0, 2.0);
    assert_located(&listener, sulfur_vec3d_make(-1.0, 0.0, 0.0), 90.0, 0.0, 1.0);
    assert_located(&listener, sulfur_vec3d_make(1.0, 0.0, 0.0), -90.0, 0.0, 1.0);
    assert_located(&listener, sulfur_vec3d_make(0.0, 3.0, 0.0), 0.0, 90.0, 3.0);
    assert_located(&listener, sulfur_vec3d_make(-1.0, 1.0, -1.0), 45.0, 35.26438968275465, sqrt(3.0));
    assert_located(&listener, sulfur_vec3d_make(0.0, 0.0, 0.0), 0.0, 0.0, 0.0);
    sulfur_audio_polar behind;
    assert_int_equal(sulfur_audio_listener_locate(&listener, sulfur_vec3d_make(0.0, 0.0, 1.0), &behind),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(fabs(behind.azimuth_degrees), 180.0, 1e-9);

    listener.position = sulfur_vec3d_make(1.0, 2.0, 3.0);
    assert_int_equal(sulfur_quatd_from_axis_angle(sulfur_vec3d_make(0.0, 1.0, 0.0), 3.14159265358979323846 / 2.0,
                                                  &listener.orientation),
                     SULFUR_STATUS_SUCCESS);
    listener.loudspeaker_distance = 2.0;
    assert_located(&listener, sulfur_vec3d_make(1.0, 2.0, 2.0), -90.0, 0.0, 0.5);
    assert_located(&listener, sulfur_vec3d_make(-3.0, 2.0, 3.0), 0.0, 0.0, 2.0);
    listener.orientation = sulfur_quatd_scale(listener.orientation, 3.0);
    assert_located(&listener, sulfur_vec3d_make(-3.0, 2.0, 3.0), 0.0, 0.0, 2.0);

    sulfur_audio_polar polar;
    sulfur_audio_listener invalid = listener;
    invalid.orientation = sulfur_quatd_make(0.0, 0.0, 0.0, 0.0);
    assert_int_equal(sulfur_audio_listener_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = listener;
    invalid.loudspeaker_distance = 0.0;
    assert_int_equal(sulfur_audio_listener_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = listener;
    invalid.position.y = INFINITY;
    assert_int_equal(sulfur_audio_listener_locate(&invalid, sulfur_vec3d_make(0.0, 0.0, 0.0), &polar),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_listener_locate(&listener, sulfur_vec3d_make(NAN, 0.0, 0.0), &polar),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_listener_locate(&listener, sulfur_vec3d_make(0.0, 0.0, 0.0), NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_listener_validate(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_distance_panning(void **state)
{
    (void)state;
    sulfur_audio_layout surround = standard_layout(SULFUR_AUDIO_LAYOUT_5_1);
    float direct[SULFUR_AUDIO_MAX_CHANNELS];
    float positioned[SULFUR_AUDIO_MAX_CHANNELS];
    sulfur_audio_polar far_left = {.azimuth_degrees = 20.0, .distance = 3.0};
    assert_int_equal(sulfur_audio_layout_pan(&surround, 20.0, 0.0, direct), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_layout_pan_position(&surround, &far_left, positioned), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(direct, positioned, 6U * sizeof(float));

    sulfur_audio_polar centered = {.azimuth_degrees = 20.0, .distance = 0.0};
    assert_int_equal(sulfur_audio_layout_pan_position(&surround, &centered, positioned), SULFUR_STATUS_SUCCESS);
    for (uint32_t speaker = 0U; speaker < 6U; speaker++) {
        assert_float_equal(positioned[speaker], speaker == 3U ? 0.0f : 1.0f / sqrtf(5.0f), 1e-6);
    }

    float previous_front = positioned[2];
    float previous_back = positioned[5];
    const double distances[] = {0.25, 0.5, 0.7, 0.9, 0.95, 0.999};
    for (size_t index = 0U; index < sizeof(distances) / sizeof(distances[0]); index++) {
        sulfur_audio_polar ahead = {.distance = distances[index]};
        assert_int_equal(sulfur_audio_layout_pan_position(&surround, &ahead, positioned), SULFUR_STATUS_SUCCESS);
        double power = 0.0;
        for (uint32_t speaker = 0U; speaker < 6U; speaker++) {
            power += (double)positioned[speaker] * positioned[speaker];
        }
        assert_float_equal(power, 1.0, 1e-5);
        assert_float_equal(positioned[3], 0.0f, 0.0f);
        assert_true(positioned[2] >= previous_front);
        assert_true(positioned[5] <= previous_back);
        previous_front = positioned[2];
        previous_back = positioned[5];
    }
    assert_float_equal(previous_front, 1.0f, 0.02f);

    sulfur_audio_polar inside_out = {.distance = -0.5};
    assert_int_equal(sulfur_audio_layout_pan_position(&surround, &inside_out, positioned),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_pan_position(&surround, NULL, positioned), SULFUR_STATUS_INVALID_ARGUMENT);
}

static float attenuation_at(const sulfur_audio_sound_spatial *spatial, sulfur_vec3d position)
{
    sulfur_audio_listener listener = sulfur_audio_listener_default();
    listener.position = position;
    float gain = -1.0f;
    assert_int_equal(sulfur_audio_listener_attenuation(&listener, spatial, &gain), SULFUR_STATUS_SUCCESS);
    return gain;
}

static void test_spatial_attenuation(void **state)
{
    (void)state;
    sulfur_audio_sound_spatial spatial = {.direction = {0.0, 0.0, 1.0},
                                          .min_front = 1.0,
                                          .min_back = 1.0,
                                          .max_front = 10.0,
                                          .max_back = 10.0,
                                          .spatialize = true};
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(0.0, 0.0, 0.0)), 1.0f, 0.0f);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(0.0, 0.0, 0.5)), 1.0f, 0.0f);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(0.0, 0.0, 5.5)), powf(10.0f, -0.5f), 1e-6);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(5.5, 0.0, 0.0)), powf(10.0f, -0.5f), 1e-6);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(0.0, 0.0, 10.0)), 0.0f, 0.0f);

    spatial.position[0] = 4.0;
    spatial.min_front = 2.0;
    spatial.max_front = 20.0;
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 0.0, 1.9)), 1.0f, 0.0f);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 0.0, -1.9)), powf(10.0f, -0.1f), 1e-6);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 4.0 / 3.0, 0.0)), 1.0f, 0.0f);
    assert_true(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 1.4, 0.0)) < 1.0f);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 0.0, 19.0)), powf(10.0f, -17.0f / 18.0f),
                       1e-6);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 0.0, -10.0)), 0.0f, 0.0f);

    spatial.min_back = 0.0;
    spatial.max_back = 0.0;
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 0.0, -0.1)), 0.0f, 0.0f);
    assert_float_equal(attenuation_at(&spatial, sulfur_vec3d_make(4.0, 0.0, 1.0)), 1.0f, 0.0f);

    sulfur_audio_listener listener = sulfur_audio_listener_default();
    float gain = 0.0f;
    assert_int_equal(sulfur_audio_listener_attenuation(&listener, NULL, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_listener_attenuation(&listener, &spatial, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    spatial.direction[2] = 0.0;
    assert_int_equal(sulfur_audio_listener_attenuation(&listener, &spatial, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_object_rendering(void **state)
{
    (void)state;
    sulfur_audio_layout mono_layout = standard_layout(SULFUR_AUDIO_LAYOUT_MONO);
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_sound *voice = steady_sound(&mono_layout, (float[]){0.5f}, 1024U);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(voice, &object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&stereo, 48000U, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);

    static float output[2 * 256];
    sulfur_audio_polar left = {.azimuth_degrees = 30.0, .distance = 1.0};
    assert_int_equal(sulfur_audio_element_set_position(object, &left), SULFUR_STATUS_SUCCESS);
    render_layout(renderer, 0U, output, 256U);
    assert_float_equal(output[0], 0.5f, 1e-6);
    assert_float_equal(output[256], 0.0f, 1e-6);

    sulfur_audio_polar right = {.azimuth_degrees = -30.0, .distance = 1.0};
    assert_int_equal(sulfur_audio_element_set_position(object, &right), SULFUR_STATUS_SUCCESS);
    render_layout(renderer, 256U, output, 256U);
    assert_true(output[0] < 0.5f && output[0] > 0.48f);
    assert_float_equal(output[127], 0.5f * 128.0f / 256.0f, 1e-6);
    assert_float_equal(output[255], 0.0f, 1e-6);
    assert_float_equal(output[256 + 255], 0.5f, 1e-6);

    bool follows_sound = true;
    assert_int_equal(sulfur_audio_element_get_follows_sound(object, &follows_sound), SULFUR_STATUS_SUCCESS);
    assert_false(follows_sound);
    assert_int_equal(sulfur_audio_element_set_follows_sound(object, true), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound_spatial spatial;
    assert_int_equal(sulfur_audio_sound_get_spatial(voice, &spatial), SULFUR_STATUS_SUCCESS);
    spatial.position[0] = 8.0;
    spatial.position[2] = -3.0;
    assert_int_equal(sulfur_audio_sound_set_spatial(voice, &spatial), SULFUR_STATUS_SUCCESS);
    sulfur_audio_listener listener = sulfur_audio_listener_default();
    listener.position = sulfur_vec3d_make(10.0, 0.0, -3.0);
    assert_int_equal(sulfur_audio_renderer_set_listener(renderer, &listener), SULFUR_STATUS_SUCCESS);
    render_layout(renderer, 512U, output, 256U);
    render_layout(renderer, 768U, output, 256U);
    float attenuation = powf(10.0f, -1.0f / 9.0f);
    assert_float_equal(output[0], 0.5f * attenuation, 1e-6);
    assert_float_equal(output[256], 0.0f, 1e-6);

    spatial.spatialize = false;
    assert_int_equal(sulfur_audio_sound_set_spatial(voice, &spatial), SULFUR_STATUS_SUCCESS);
    sulfur_audio_listener received;
    assert_int_equal(sulfur_audio_renderer_get_listener(renderer, &received), SULFUR_STATUS_SUCCESS);
    assert_float_equal(received.position.x, 10.0, 0.0);
    render_layout(renderer, 1024U, output, 256U);
    assert_float_equal(output[255], 0.0f, 0.0f);

    sulfur_audio_sound *steady = steady_sound(&mono_layout, (float[]){0.5f}, 512U);
    sulfur_audio_element *unspatialized = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(steady, &unspatialized), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_follows_sound(unspatialized, true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_spatial(steady, &spatial), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_remove(renderer, object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, unspatialized), SULFUR_STATUS_SUCCESS);
    render_layout(renderer, 0U, output, 256U);
    assert_float_equal(output[0], 0.5f * attenuation * 0.70710678f, 1e-6);
    assert_float_equal(output[256], 0.5f * attenuation * 0.70710678f, 1e-6);

    sulfur_audio_sound *pair = steady_sound(&stereo, (float[]){0.0f, 0.0f}, 4U);
    sulfur_audio_element *channels = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(pair, &channels), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_follows_sound(channels, true), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_element_set_follows_sound(NULL, true), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_listener invalid = listener;
    invalid.loudspeaker_distance = -1.0;
    assert_int_equal(sulfur_audio_renderer_set_listener(renderer, &invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_renderer_get_listener(renderer, NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(channels);
    sulfur_audio_element_destroy(unspatialized);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(pair);
    sulfur_audio_sound_destroy(steady);
    sulfur_audio_sound_destroy(voice);
}

static void test_offline_playback(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(10U);
    sulfur_audio_sound *sounds[2] = {NULL, NULL};
    assert_int_equal(sulfur_audio_sound_create(resource, &sounds[0]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_create(resource, &sounds[1]), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_set_looping(sounds[1], true), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_set_gain(sounds[1], 0.25f), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sounds[0], 32U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sounds[1], 0U), SULFUR_STATUS_SUCCESS);

    sulfur_audio_context *context = NULL;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()), SULFUR_STATUS_SUCCESS);
    sulfur_audio_playback_description desc = {.format = mono_format(SULFUR_AUDIO_SAMPLE_S32), .queue_frames = 64U};
    sulfur_audio_stream *stream = NULL;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);

    float block[16];
    double rendered[16];
    sulfur_audio_buffer_view block_view = mono_view(block, 16U);
    sulfur_audio_buffer_view rendered_view = {.format = mono_format(SULFUR_AUDIO_SAMPLE_F64), .planes = {rendered},
                                              .frames = 16U};
    for (uint64_t frame = 0U; frame < 64U; frame += 16U) {
        memset(block, 0, sizeof(block));
        for (size_t index = 0U; index < 2U; index++) {
            assert_int_equal(sulfur_audio_sound_mix(sounds[index], frame, &block_view), SULFUR_STATUS_SUCCESS);
        }
        size_t written = 0U;
        assert_int_equal(sulfur_audio_stream_write(stream, &block_view, &written), SULFUR_STATUS_SUCCESS);
        assert_int_equal(written, 16U);
        assert_int_equal(sulfur_audio_offline_render(stream, &rendered_view), SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < 16U; index++) {
            uint64_t timeline = frame + index;
            double expected = 0.25 * ramp((size_t)(timeline % 10U));
            if (timeline >= 32U && timeline < 42U) {
                expected += ramp((size_t)(timeline - 32U));
            }
            assert_float_equal(rendered[index], expected, 1e-6);
        }
    }
    sulfur_audio_context_destroy(context);
    sulfur_audio_sound_destroy(sounds[0]);
    sulfur_audio_sound_destroy(sounds[1]);
}

static void test_invalid_arguments(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(2U);
    sulfur_audio_sound *sound = (sulfur_audio_sound *)1;
    assert_int_equal(sulfur_audio_sound_create(NULL, &sound), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(sound);
    assert_int_equal(sulfur_audio_sound_create(resource, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);

    sulfur_audio_format format;
    float gain;
    sulfur_audio_sound_spatial spatial = {0};
    sulfur_audio_sound_status status;
    float output[2];
    sulfur_audio_buffer_view view = mono_view(output, 2U);
    assert_int_equal(sulfur_audio_sound_get_format(NULL, &format), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_format(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_looping(NULL, true), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_gain(NULL, 1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_gain(NULL, &gain), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_gain(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_spatial(NULL, &spatial), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_set_spatial(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_spatial(NULL, &spatial), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_spatial(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_start(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_stop(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_pause(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_resume(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_status(NULL, &status), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_status(sound, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_render(NULL, 0U, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_mix(NULL, 0U, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_render(sound, UINT64_MAX, &view), SULFUR_STATUS_INVALID_RANGE);
    view.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_UNSUPPORTED);
    view.format.sample_rate = 48000U;
    view.planes[0] = NULL;
    assert_int_equal(sulfur_audio_sound_mix(sound, 0U, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sound_get_status(sound, &status), SULFUR_STATUS_SUCCESS);
    assert_int_equal(status.frame, 0U);
    sulfur_audio_sound_destroy(sound);
}

#ifdef __linux__
static void test_allocation_failure(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(2U);
    for (unsigned failure = 1U; failure <= 11U; failure++) {
        sulfur_audio_sound *sound = (sulfur_audio_sound *)1;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(sound);
    }
    calloc_failure_countdown = 0U;
    sulfur_audio_format format = mono_format(SULFUR_AUDIO_SAMPLE_F32);
    for (unsigned failure = 1U; failure <= 4U; failure++) {
        sulfur_audio_mixer *mixer = (sulfur_audio_mixer *)1;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_mixer_create(&format, 4U, &mixer), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(mixer);
    }
    calloc_failure_countdown = 0U;
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    for (unsigned failure = 1U; failure <= 5U; failure++) {
        sulfur_audio_renderer *renderer = (sulfur_audio_renderer *)1;
        calloc_failure_countdown = failure;
        assert_int_equal(sulfur_audio_renderer_create(&stereo, 48000U, 2U, &renderer), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(renderer);
    }
    calloc_failure_countdown = 0U;
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    float output[2];
    sulfur_audio_buffer_view view = mono_view(output, 2U);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 0U, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(output[1], ramp(1U), 0.0f);
    sulfur_audio_sound_destroy(sound);
}
#endif

static void test_sound_seek_preserves_pause(void **state)
{
    (void)state;
    sulfur_audio_resource *resource = ramp_resource(32);
    sulfur_audio_sound *sound;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_seek(sound, 5), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0), SULFUR_STATUS_SUCCESS);
    float samples[4];
    sulfur_audio_buffer_view view = mono_view(samples, 4);
    assert_int_equal(sulfur_audio_sound_render(sound, 0, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0], ramp(5), .0001);
    assert_int_equal(sulfur_audio_sound_pause(sound, 4), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_seek(sound, 15), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 4, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0], 0, .0001);
    assert_int_equal(sulfur_audio_sound_resume(sound, 8), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_render(sound, 8, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0], ramp(15), .0001);
    assert_int_equal(sulfur_audio_sound_seek(sound, 33), SULFUR_STATUS_INVALID_RANGE);
    sulfur_audio_sound_destroy(sound);
    sulfur_audio_resource_destroy(resource);
}

static void test_renderer_services_shared_gain_bus(void **state)
{
    (void)state;
    const sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    sulfur_audio_sound *sounds[] = {steady_sound(&layout, (float[]){.25f, .125f}, 16),
        steady_sound(&layout, (float[]){.25f, .125f}, 16)};
    sulfur_audio_renderer *renderer;
    sulfur_audio_gain_bus *bus;
    assert_int_equal(sulfur_audio_renderer_create(&layout, 48000, 2, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create_gain_bus(renderer, &bus), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_gain_bus_gain(renderer, bus, .5f), SULFUR_STATUS_SUCCESS);
    sulfur_audio_element *elements[2];
    for (size_t i = 0; i < 2; ++i) {
        assert_int_equal(sulfur_audio_element_create_channel_based(sounds[i], &elements[i]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_renderer_add(renderer, elements[i]), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_renderer_set_element_gain_bus(renderer, elements[i], bus), SULFUR_STATUS_SUCCESS);
    }
    sulfur_audio_context *context;
    assert_int_equal(sulfur_audio_context_create(&context), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_backend_initialize(context, sulfur_audio_offline_backend()), SULFUR_STATUS_SUCCESS);
    const sulfur_audio_format format = stereo_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    const sulfur_audio_playback_description desc = {.format = format, .queue_frames = 8};
    sulfur_audio_stream *stream;
    sulfur_audio_destination *destination;
    assert_int_equal(sulfur_audio_playback_create(context, &desc, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_stream_start(stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_destination_create_stream(stream, 3, &destination), SULFUR_STATUS_SUCCESS);
    size_t frames;
    assert_int_equal(sulfur_audio_renderer_service_stream(renderer, destination, 6, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 6);
    assert_int_equal(sulfur_audio_renderer_service_stream(renderer, destination, 6, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0);
    float samples[8];
    const sulfur_audio_buffer_view view = {.format = format, .planes = {samples}, .frames = 4};
    assert_int_equal(sulfur_audio_offline_render(stream, &view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(samples[0], .25f, 1e-6);
    assert_float_equal(samples[1], .125f, 1e-6);
    assert_int_equal(sulfur_audio_renderer_remove_gain_bus(renderer, bus), SULFUR_STATUS_SUCCESS);
    sulfur_audio_destination_destroy(destination);
    sulfur_audio_context_destroy(context);
    sulfur_audio_renderer_destroy(renderer);
    for (size_t i = 0; i < 2; ++i) {
        sulfur_audio_element_destroy(elements[i]);
        sulfur_audio_sound_destroy(sounds[i]);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_sounds_share_resource),
        cmocka_unit_test(test_schedule),
        cmocka_unit_test(test_lifecycle_events),
        cmocka_unit_test(test_looping_and_gaps),
        cmocka_unit_test(test_generator_sound),
        cmocka_unit_test(test_sample_rate_and_pitch),
        cmocka_unit_test(test_sound_seek_preserves_pause),
        cmocka_unit_test(test_renderer_services_shared_gain_bus),
        cmocka_unit_test(test_mixer),
        cmocka_unit_test(test_destinations),
        cmocka_unit_test(test_stream_destination),
        cmocka_unit_test(test_synth_notes),
        cmocka_unit_test(test_synth_contract),
        cmocka_unit_test(test_spatial_state),
        cmocka_unit_test(test_parameter_ramps),
        cmocka_unit_test(test_streamed_sound),
        cmocka_unit_test(test_elements),
        cmocka_unit_test(test_layout_panning),
        cmocka_unit_test(test_channel_rendering),
        cmocka_unit_test(test_listener),
        cmocka_unit_test(test_distance_panning),
        cmocka_unit_test(test_spatial_attenuation),
        cmocka_unit_test(test_object_rendering),
        cmocka_unit_test(test_offline_playback),
        cmocka_unit_test(test_invalid_arguments),
#ifdef __linux__
        cmocka_unit_test(test_allocation_failure),
#endif
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
