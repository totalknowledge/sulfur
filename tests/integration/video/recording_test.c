#define _POSIX_C_SOURCE 200809L
#include <audio/audio_internal.h>
#include <sulfur/format/audio/webm.h>
#include <sulfur/video_playback.h>
#include <sulfur/format/video/av1.h>
#include <sulfur/format/video/recording.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(operation) do { \
    const sulfur_status status = (operation); \
    if (status != SULFUR_STATUS_SUCCESS) { \
        fprintf(stderr, "%s:%d: %s returned %s\n", __FILE__, __LINE__, #operation, sulfur_status_string(status)); \
        abort(); \
    } \
} while (false)

static sulfur_status capture_test_frame(void *context, void *target, sulfur_video_frame *frame)
{
    (void)context;
    (void)target;
    sulfur_video_plane planes[3];
    assert(sulfur_video_frame_planes(frame, planes) == 3);
    for (size_t i = 0; i < 3; ++i) {
        memset(planes[i].data, 90 + (int)i * 20, planes[i].stride * planes[i].rows);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status capture_test_audio(void *user, uint64_t frame, const sulfur_audio_buffer_view *destination,
    size_t *generated)
{
    (void)user;
    float *data = destination->planes[0];
    for (size_t i = 0; i < destination->frames; ++i) {
        data[i] = (float)((frame + i) % 48) / 96.0f - 0.25f;
    }
    *generated = destination->frames;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct test_audio_output {
    sulfur_audio_render_fn render;
    void *target;
    sulfur_audio_format format;
    bool running;
    unsigned opens, closes;
} test_audio_output;

static sulfur_status test_initialize(void *user, void **state)
{
    *state = user;
    return SULFUR_STATUS_SUCCESS;
}

static void test_shutdown(void *state)
{
    (void)state;
}

static sulfur_status test_enumerate(void *state, sulfur_audio_device_report_fn report, void *target)
{
    (void)state;
    (void)report;
    (void)target;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_open(void *state, const sulfur_audio_playback_description *desc,
    sulfur_audio_render_fn render, sulfur_audio_stream_lost_fn lost, void *target, void **stream)
{
    (void)lost;
    test_audio_output *output = state;
    assert(!output->render);
    output->render = render;
    output->target = target;
    output->format = desc->format;
    ++output->opens;
    *stream = output;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_start(void *stream)
{
    ((test_audio_output *)stream)->running = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status test_stop(void *stream)
{
    ((test_audio_output *)stream)->running = false;
    return SULFUR_STATUS_SUCCESS;
}

static void test_close(void *stream)
{
    test_audio_output *output = stream;
    output->running = false;
    output->render = NULL;
    ++output->closes;
}

static void verify_playback(const char *path)
{
    FILE *file = fopen(path, "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    long size = ftell(file);
    assert(size > 0 && !fseek(file, 0, SEEK_SET));
    void *bytes = malloc((size_t)size);
    assert(bytes && fread(bytes, 1, (size_t)size, file) == (size_t)size && !fclose(file));
    sulfur_video_playback *playback = NULL;
    CHECK(sulfur_video_load_memory_with_options(bytes, (size_t)size, &(sulfur_video_load_options){.muted = true}, &playback));
    memset(bytes, 0, (size_t)size);
    free(bytes);
    assert(sulfur_video_playback_duration(playback) == 160000000);
    assert(sulfur_video_playback_has_audio(playback));
    bool muted;
    CHECK(sulfur_video_playback_get_muted(playback, &muted));
    assert(muted);
    sulfur_video_frame *frame = NULL;
    CHECK(sulfur_video_playback_step(playback, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 0);
    sulfur_video_frame_release(frame);
    sulfur_video_playback_destroy(playback);

    test_audio_output output = {0};
    const sulfur_audio_backend backend = {
        .initialize = test_initialize, .shutdown = test_shutdown, .enumerate_devices = test_enumerate,
        .open_playback = test_open, .start_stream = test_start, .stop_stream = test_stop, .close_stream = test_close,
        .user = &output,
    };
    sulfur_audio_context *audio = NULL;
    CHECK(sulfur_audio_context_create(&audio));
    CHECK(sulfur_audio_backend_initialize(audio, &backend));
    CHECK(sulfur_video_load_with_options(path, &(sulfur_video_load_options){.audio = audio}, &playback));
    assert(output.opens == 0);
    CHECK(sulfur_video_playback_seek(playback, 40000000));
    CHECK(sulfur_video_playback_loop(playback, true, 40000000, 80000000));
    const uint64_t now = 1000000000;
    CHECK(sulfur_video_playback_play(playback, now));
    CHECK(sulfur_video_playback_update(playback, now, NULL, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 40000000);
    sulfur_video_frame_release(frame);
    assert(output.running && output.opens == 1 && output.format.sample_rate == 48000 && output.format.channel_count == 1);
    float samples[2400];
    sulfur_audio_buffer_view destination = {.format = output.format, .planes = {samples}, .frames = 2400};
    output.render(output.target, &destination, now);
    float peak = 0;
    for (size_t i = 0; i < 1920; ++i) {
        if (samples[i] > peak) peak = samples[i];
    }
    assert(peak > 0.05f);
    for (size_t i = 1920; i < 2400; ++i) {
        assert(samples[i] == 0.0f);
    }
    CHECK(sulfur_video_playback_update(playback, now + 40000000, NULL, &frame));
    assert(!frame && output.closes == 1 && sulfur_video_playback_position(playback) == 40000000);
    CHECK(sulfur_video_playback_update(playback, now + 40000000, NULL, &frame));
    assert(frame && output.opens == 2 && output.running);
    sulfur_video_frame_release(frame);
    CHECK(sulfur_video_playback_set_audio_gain(playback, 0.25f));
    output.render(output.target, &destination, now + 40000000);
    float attenuated_peak = 0;
    for (size_t i = 0; i < 1920; ++i) {
        if (samples[i] > attenuated_peak) {
            attenuated_peak = samples[i];
        }
    }
    assert(attenuated_peak > 0.24f * peak && attenuated_peak < 0.26f * peak);
    CHECK(sulfur_video_playback_pause(playback));
    assert(!output.running && output.closes == 2);
    CHECK(sulfur_video_playback_loop(playback, false, 0, 0));
    CHECK(sulfur_video_playback_speed(playback, 0.5));
    CHECK(sulfur_video_playback_play(playback, now + 50000000));
    CHECK(sulfur_video_playback_update(playback, now + 50000000, NULL, &frame));
    sulfur_video_frame_release(frame);
    assert(output.opens == 3 && output.format.sample_rate == 24000);
    destination.format = output.format;
    assert(sulfur_video_playback_set_audio_gain(playback, -1.0f) == SULFUR_STATUS_INVALID_ARGUMENT);
    CHECK(sulfur_video_playback_set_audio_gain(playback, 0.5f));
    float gain;
    CHECK(sulfur_video_playback_get_audio_gain(playback, &gain));
    assert(gain == 0.5f);
    CHECK(sulfur_video_playback_set_muted(playback, true));
    output.render(output.target, &destination, now + 50000000);
    for (size_t i = 0; i < 2400; ++i) {
        assert(samples[i] == 0.0f);
    }
    CHECK(sulfur_video_playback_update(playback, now + 130000000, NULL, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 80000000);
    sulfur_video_frame_release(frame);
    CHECK(sulfur_video_playback_stop(playback));
    assert(output.closes == 3 && sulfur_video_playback_position(playback) == 0);
    sulfur_video_playback_destroy(playback);
    sulfur_audio_context_destroy(audio);
}

static void verify_renderer_route(const char *path)
{
    sulfur_audio_layout layout;
    CHECK(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_MONO, &layout));
    sulfur_audio_renderer *renderer = NULL;
    CHECK(sulfur_audio_renderer_create(&layout, 48000, 1, &renderer));
    sulfur_audio_gain_bus *bus = NULL;
    CHECK(sulfur_audio_renderer_create_gain_bus(renderer, &bus));

    sulfur_video_playback *playback = NULL;
    CHECK(sulfur_video_load_with_options(path, &(sulfur_video_load_options){.muted = true}, &playback));
    assert(sulfur_video_playback_has_audio(playback));
    assert(sulfur_video_playback_set_audio_route(playback, NULL, bus) == SULFUR_STATUS_INVALID_ARGUMENT);
    CHECK(sulfur_video_playback_set_audio_route(playback, renderer, bus));
    CHECK(sulfur_video_playback_set_audio_gain(playback, 0.5f));
    CHECK(sulfur_video_playback_play(playback, 1000000000));
    sulfur_video_frame *frame = NULL;
    CHECK(sulfur_video_playback_update(playback, 1000000000, NULL, &frame));
    sulfur_video_frame_release(frame);
    CHECK(sulfur_video_playback_update(playback, 1020000000, NULL, &frame));
    sulfur_video_frame_release(frame);
    const uint64_t muted_position = sulfur_video_playback_position(playback);
    assert(muted_position == 20000000);
    CHECK(sulfur_video_playback_set_muted(playback, false));
    CHECK(sulfur_video_playback_update(playback, 1020000000, NULL, &frame));
    sulfur_video_frame_release(frame);

    float samples[480];
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED, .sample_rate = 48000}, .planes = {samples}, .frames = 480};
    CHECK(sulfur_audio_layout_fill_format(&layout, &view.format));
    CHECK(sulfur_audio_renderer_render(renderer, 4800, &view));
    bool audible = false;
    for (size_t i = 0; i < 480; ++i) {
        audible |= samples[i] > 0.01f || samples[i] < -0.01f;
    }
    assert(audible);
    const sulfur_audio_clock clock = {.frame = 5040, .monotonic_ns = 1025000000,
        .rendered_frames = 5040, .sample_rate = 48000, .timed = true};
    CHECK(sulfur_video_playback_update(playback, 1025000000, &clock, &frame));
    sulfur_video_frame_release(frame);
    assert(sulfur_video_playback_position(playback) == muted_position + 5000000);
    CHECK(sulfur_audio_renderer_set_gain_bus_gain(renderer, bus, 0));
    CHECK(sulfur_audio_renderer_render(renderer, 5280, &view));
    CHECK(sulfur_audio_renderer_render(renderer, 5760, &view));
    for (size_t i = 0; i < 480; ++i) {
        assert(samples[i] == 0.0f);
    }
    CHECK(sulfur_video_playback_set_audio_route(playback, NULL, NULL));
    size_t count;
    CHECK(sulfur_audio_renderer_element_count(renderer, &count));
    assert(count == 0);
    sulfur_video_playback_destroy(playback);
    sulfur_audio_renderer_destroy(renderer);
}

static void record_sources(const char *path)
{
    sulfur_video_recording_configuration config;
    sulfur_video_recording_configuration_default(&config);
    config.video.frame.width = 64;
    config.video.frame.height = 48;
    config.audio = (sulfur_audio_format){.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = 48000, .channel_count = 1, .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}};
    sulfur_video_recording_inputs sources = {0};
    CHECK(sulfur_audio_source_create_generator(&config.audio, capture_test_audio, NULL, &sources.audio_source));
    sulfur_video_recording *recording = NULL;
    CHECK(sulfur_video_recording_create(&config, &sources, path, &recording));
    const sulfur_video_capture_source input = {.capture = capture_test_frame};
    for (uint64_t i = 0; i < 4; ++i) {
        CHECK(sulfur_video_recording_capture(recording, input, 40000000 * i, 40000000));
    }
    CHECK(sulfur_video_recording_finalize(recording));
    sulfur_video_recording_destroy(recording);
    sulfur_audio_source_destroy(sources.audio_source);
    verify_playback(path);
    verify_renderer_route(path);
}

static void record(const char *path, unsigned channels)
{
    sulfur_video_context *context = NULL;
    CHECK(sulfur_video_context_create(1, &context));
    CHECK(sulfur_video_context_register(context, sulfur_video_av1_software_backend()));
    sulfur_video_recording_configuration config;
    sulfur_video_recording_configuration_default(&config);
    config.video.frame.width = 64;
    config.video.frame.height = 48;
    config.video.keyframe_interval = 2;
    config.audio = (sulfur_audio_format){.sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED, .sample_rate = 48000, .channel_count = channels,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
            SULFUR_AUDIO_CHANNEL_FRONT_CENTER, SULFUR_AUDIO_CHANNEL_BACK_LEFT,
            SULFUR_AUDIO_CHANNEL_BACK_RIGHT, SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY}};
    if (channels == 1) {
        config.audio.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_CENTER;
    }
    sulfur_video_recording *recording = NULL;
    CHECK(sulfur_video_recording_open(context, &config, path, &recording));
    sulfur_video_context_destroy(context);

    enum { block = 960, final_block = 911, frames = 4 };
    float samples[block * SULFUR_AUDIO_MAX_CHANNELS];
    for (size_t i = 0; i < block; ++i) {
        for (size_t channel = 0; channel < channels; ++channel) {
            samples[i * channels + channel] = (float)(i % 48) / 96.0f - 0.25f;
        }
    }
    for (size_t i = 0; i < frames; ++i) {
        sulfur_video_frame_description desc = config.video.frame;
        desc.timestamp_ns = i * 40000000;
        desc.duration_ns = 40000000;
        sulfur_video_frame *frame = NULL;
        CHECK(sulfur_video_frame_create(&desc, config.video.max_frame_bytes, &frame));
        sulfur_video_plane planes[3];
        assert(sulfur_video_frame_planes(frame, planes) == 3);
        memset(planes[0].data, 90 + i * 10, planes[0].stride * planes[0].rows);
        memset(planes[1].data, 120, planes[1].stride * planes[1].rows);
        memset(planes[2].data, 140, planes[2].stride * planes[2].rows);
        CHECK(sulfur_video_recording_submit_frame(recording, frame));
        sulfur_video_frame_release(frame);
        sulfur_audio_buffer_view audio = {.format = config.audio, .frames = block, .planes = {samples}};
        CHECK(sulfur_video_recording_submit_audio(recording, &audio));
        if (i + 1 == frames) {
            audio.frames = final_block;
        }
        CHECK(sulfur_video_recording_submit_audio(recording, &audio));
    }
    CHECK(sulfur_video_recording_finalize(recording));
    sulfur_video_recording_destroy(recording);

    sulfur_webm_reader *reader = NULL;
    CHECK(sulfur_webm_reader_open_file(path, &config.limits, &reader));
    const sulfur_webm_information *info = sulfur_webm_reader_information(reader);
    assert(info && info->track_count == 2 && info->duration_ns == 160000000);
    const sulfur_webm_track *audio = sulfur_webm_reader_track(reader, 1);
    assert(audio && audio->codec == SULFUR_WEBM_OPUS && audio->sample_rate == 48000 && audio->channels == channels);
    assert(audio->codec_delay_ns && audio->seek_preroll_ns == 80000000);
    sulfur_webm_audio_stream *stream = NULL;
    CHECK(sulfur_webm_audio_stream_create(reader, audio->number, &stream));
    size_t total = 0;
    bool eof;
    do {
        sulfur_audio_buffer_view view;
        uint64_t first;
        CHECK(sulfur_webm_audio_stream_read(stream, 8, &view, &first, &eof));
        if (!eof) {
            assert(first == total && view.format.channel_count == channels);
            total += view.frames;
        }
    } while (!eof);
    assert(total == (frames * 2 - 1) * block + final_block);
    CHECK(sulfur_webm_audio_stream_seek(stream, 140000000));
    sulfur_audio_buffer_view view;
    uint64_t first;
    CHECK(sulfur_webm_audio_stream_read(stream, 8, &view, &first, &eof));
    assert(!eof && first == 6720 && view.frames != 0);
    sulfur_webm_audio_stream_destroy(stream);
    sulfur_webm_reader_destroy(reader);
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        record(argv[1], 2);
        return EXIT_SUCCESS;
    }
    const char *temp = getenv("TEST_TMPDIR");
    assert(temp);
    char path[4096];
    const int length = snprintf(path, sizeof(path), "%s/sulfur-recording.webm", temp);
    assert(length > 0 && (size_t)length < sizeof(path));
    FILE *temporary = fopen(path, "wbx");
    assert(temporary && !fclose(temporary));
    record(path, 1);
    record(path, 2);
    record(path, 6);
    record_sources(path);
    assert(!remove(path));
    return EXIT_SUCCESS;
}
