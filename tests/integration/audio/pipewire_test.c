#define _POSIX_C_SOURCE 200809L

#include <sulfur/audio/pipewire.h>

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <threads.h>
#include <time.h>

static int failures;

static void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        failures++;
    }
}

static size_t check_snapshot(const sulfur_audio_context *context)
{
    size_t count = 0U;
    check(sulfur_audio_device_count(context, &count) == SULFUR_STATUS_SUCCESS, "device count");
    uint32_t defaults = 0U;
    for (size_t index = 0U; index < count; index++) {
        sulfur_audio_device_information info;
        check(sulfur_audio_device_at(context, index, &info) == SULFUR_STATUS_SUCCESS, "device at index");
        check(info.name != NULL && info.name[0] != '\0', "device name");
        check(info.description != NULL && info.description[0] != '\0', "device description");
        check(info.directions != 0U &&
              (info.directions & ~(uint32_t)(SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE)) == 0U,
              "device directions");
        check((info.default_directions & ~info.directions) == 0U, "default directions");
        check((defaults & info.default_directions) == 0U, "one default device per direction");
        defaults |= info.default_directions;
        sulfur_audio_device_information found;
        check(sulfur_audio_device_get(context, info.id, &found) == SULFUR_STATUS_SUCCESS &&
              found.name == info.name, "device lookup by id");
        printf("%" PRIu64 " %s%s%s%s \"%s\" (%s)\n", info.id,
               (info.directions & SULFUR_AUDIO_DEVICE_PLAYBACK) != 0U ? "playback" : "",
               info.directions == (SULFUR_AUDIO_DEVICE_PLAYBACK | SULFUR_AUDIO_DEVICE_CAPTURE) ? "+" : "",
               (info.directions & SULFUR_AUDIO_DEVICE_CAPTURE) != 0U ? "capture" : "",
               info.default_directions != 0U ? " default" : "", info.description, info.name);
    }
    sulfur_audio_device_information info;
    check(sulfur_audio_device_at(context, count, &info) == SULFUR_STATUS_INVALID_RANGE, "index past end");
    return count;
}

static uint64_t monotonic_ns(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000000U + (uint64_t)now.tv_nsec;
}

static double seconds_now(void)
{
    return (double)monotonic_ns() / 1e9;
}

static void pause_for(long nanoseconds)
{
    thrd_sleep(&(struct timespec){.tv_nsec = nanoseconds}, NULL);
}

static void pause_briefly(void)
{
    pause_for(2000000L);
}

static void check_clock(sulfur_audio_stream *stream, const sulfur_audio_buffer_view *tone)
{
    sulfur_audio_clock clock;
    uint64_t first = 0U;
    uint64_t second = 0U;
    uint64_t started = monotonic_ns();
    check(sulfur_audio_stream_get_clock(stream, &clock) == SULFUR_STATUS_SUCCESS && clock.timed, "timed clock");
    check(sulfur_audio_clock_frame_at(&clock, started, &first) == SULFUR_STATUS_SUCCESS, "frame at start");
    int64_t offset = (int64_t)clock.monotonic_ns - (int64_t)started;
    check(offset > -1000000000 && offset < 1000000000, "clock near monotonic time");
    pause_for(200000000L);
    uint64_t finished = monotonic_ns();
    check(sulfur_audio_stream_get_clock(stream, &clock) == SULFUR_STATUS_SUCCESS, "second clock");
    check(sulfur_audio_clock_frame_at(&clock, finished, &second) == SULFUR_STATUS_SUCCESS, "frame at end");
    double expected = (double)(finished - started) * clock.sample_rate / 1e9;
    double measured = (double)(second - first);
    check(measured > expected * 0.9 && measured < expected * 1.1, "clock advances at the sample rate");
    printf("clock: %.0f frames in %.0f expected, output %+.1f ms from the measurement\n", measured, expected,
           (double)((int64_t)clock.monotonic_ns - (int64_t)finished) / 1e6);

    uint64_t target = 0U;
    check(sulfur_audio_clock_frame_at(&clock, monotonic_ns() + 100000000U, &target) == SULFUR_STATUS_SUCCESS,
          "frame 100 ms ahead");
    size_t consumed = 0U;
    check(sulfur_audio_stream_write_at(stream, tone, target, &consumed) == SULFUR_STATUS_SUCCESS &&
          consumed == tone->frames, "schedule a tone");
    check(sulfur_audio_stream_get_clock(stream, &clock) == SULFUR_STATUS_SUCCESS &&
          clock.write_frame == target + tone->frames, "scheduled tone ends on its frame");
    uint64_t heard = 0U;
    check(sulfur_audio_clock_time_at(&clock, target, &heard) == SULFUR_STATUS_SUCCESS, "time of scheduled frame");
    while (monotonic_ns() < heard + 100000000U) {
        pause_briefly();
    }
    check(sulfur_audio_stream_get_clock(stream, &clock) == SULFUR_STATUS_SUCCESS &&
          clock.rendered_frames >= target + tone->frames, "device rendered the scheduled tone");
}

static void check_playback(sulfur_audio_context *context, sulfur_audio_device_id device,
                           sulfur_audio_sample_layout layout, const char *label)
{
    enum { RATE = 48000, TOTAL = RATE / 4, CHUNK = 256 };
    sulfur_audio_playback_description desc = {
        .device = device,
        .format = {.sample_type = layout == SULFUR_AUDIO_PLANAR ? SULFUR_AUDIO_SAMPLE_S16 : SULFUR_AUDIO_SAMPLE_F32,
                   .layout = layout, .sample_rate = RATE, .channel_count = 2U,
                   .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .queue_frames = RATE / 10,
    };
    sulfur_audio_stream *stream = NULL;
    sulfur_status status = sulfur_audio_playback_create(context, &desc, &stream);
    check(status == SULFUR_STATUS_SUCCESS, label);
    if (status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    float samples[CHUNK * 2];
    sulfur_audio_buffer_view source = {
        .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED, .sample_rate = RATE,
                   .channel_count = 2U,
                   .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .planes = {samples},
    };
    size_t queued = 0U;
    size_t capacity = 0U;
    check(sulfur_audio_stream_writable(stream, &capacity) == SULFUR_STATUS_SUCCESS && capacity == desc.queue_frames,
          "empty queue");
    check(sulfur_audio_stream_start(stream) == SULFUR_STATUS_SUCCESS, "start playback");
    double deadline = seconds_now() + 5.0;
    size_t writable = 0U;
    bool moved = false;
    while ((queued < TOTAL || writable < capacity) && seconds_now() < deadline) {
        if (!moved && queued >= TOTAL / 2) {
            moved = true;
            sulfur_audio_stream_state state = 0;
            check(sulfur_audio_stream_reconnect(stream, SULFUR_AUDIO_DEFAULT_DEVICE) == SULFUR_STATUS_SUCCESS &&
                  sulfur_audio_stream_get_state(stream, &state) == SULFUR_STATUS_SUCCESS &&
                  state == SULFUR_AUDIO_STREAM_RUNNING, "reconnect playback to the default device");
        }
        check(sulfur_audio_stream_writable(stream, &writable) == SULFUR_STATUS_SUCCESS, "writable frames");
        size_t frames = TOTAL - queued < CHUNK ? TOTAL - queued : CHUNK;
        if (frames > writable) {
            frames = writable;
        }
        for (size_t frame = 0U; frame < frames; frame++) {
            float sample = 0.1f * sinf(6.2831853f * 440.0f * (float)(queued + frame) / (float)RATE);
            samples[frame * 2U] = sample;
            samples[frame * 2U + 1U] = sample;
        }
        source.frames = frames;
        size_t written = 0U;
        if (frames > 0U) {
            check(sulfur_audio_stream_write(stream, &source, &written) == SULFUR_STATUS_SUCCESS &&
                  written == frames, "write queued frames");
            queued += written;
        } else {
            pause_briefly();
        }
    }
    check(queued == TOTAL && writable == capacity, "device consumed every frame");
    if (layout == SULFUR_AUDIO_INTERLEAVED) {
        source.frames = CHUNK;
        check_clock(stream, &source);
    }
    check(sulfur_audio_stream_stop(stream) == SULFUR_STATUS_SUCCESS, "stop playback");
    sulfur_audio_stream_destroy(stream);
    printf("%s: played %zu frames\n", label, queued);
}

static void check_capture(sulfur_audio_context *context, sulfur_audio_device_id device,
                          sulfur_audio_sample_layout layout, const char *label)
{
    enum { RATE = 48000, TOTAL = RATE / 4, CHUNK = 256 };
    sulfur_audio_capture_description desc = {
        .device = device,
        .format = {.sample_type = layout == SULFUR_AUDIO_PLANAR ? SULFUR_AUDIO_SAMPLE_S16 : SULFUR_AUDIO_SAMPLE_F32,
                   .layout = layout, .sample_rate = RATE, .channel_count = 2U,
                   .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .queue_frames = RATE / 2,
    };
    sulfur_audio_stream *stream = NULL;
    sulfur_status status = sulfur_audio_capture_create(context, &desc, &stream);
    check(status == SULFUR_STATUS_SUCCESS, label);
    if (status != SULFUR_STATUS_SUCCESS) {
        return;
    }
    float samples[CHUNK * 2];
    sulfur_audio_buffer_view destination = {
        .format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32, .layout = SULFUR_AUDIO_INTERLEAVED, .sample_rate = RATE,
                   .channel_count = 2U,
                   .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .planes = {samples},
        .frames = CHUNK,
    };
    size_t readable = 99U;
    check(sulfur_audio_stream_readable(stream, &readable) == SULFUR_STATUS_SUCCESS && readable == 0U,
          "empty capture queue");
    check(sulfur_audio_stream_start(stream) == SULFUR_STATUS_SUCCESS, "start capture");
    double deadline = seconds_now() + 5.0;
    size_t captured = 0U;
    float peak = 0.0f;
    while (captured < TOTAL && seconds_now() < deadline) {
        size_t frames = 0U;
        check(sulfur_audio_stream_read(stream, &destination, &frames) == SULFUR_STATUS_SUCCESS, "read captured frames");
        for (size_t sample = 0U; sample < frames * 2U; sample++) {
            float magnitude = fabsf(samples[sample]);
            peak = magnitude > peak ? magnitude : peak;
        }
        captured += frames;
        if (frames == 0U) {
            pause_briefly();
        }
    }
    check(captured >= TOTAL, "device delivered captured frames");
    sulfur_audio_clock clock;
    uint64_t now = monotonic_ns();
    check(sulfur_audio_stream_get_clock(stream, &clock) == SULFUR_STATUS_SUCCESS, "capture clock");
    check(clock.timed && clock.monotonic_ns <= now && clock.monotonic_ns + 1000000000U > now,
          "capture clock follows monotonic time");
    check(clock.rendered_frames >= captured && clock.write_frame == captured, "capture positions");
    check(sulfur_audio_stream_stop(stream) == SULFUR_STATUS_SUCCESS, "stop capture");
    sulfur_audio_stream_destroy(stream);
    printf("%s: captured %zu frames, peak %.4f, dropped %" PRIu64 "\n", label, captured, (double)peak,
           clock.dropped_frames);
}

int main(void)
{
    const sulfur_audio_backend *backend = sulfur_audio_pipewire_backend();
    sulfur_audio_context *first = NULL;
    sulfur_audio_context *second = NULL;
    check(backend != NULL, "PipeWire backend descriptor");
    check(sulfur_audio_context_create(&first) == SULFUR_STATUS_SUCCESS, "first context");
    check(sulfur_audio_context_create(&second) == SULFUR_STATUS_SUCCESS, "second context");
    if (failures != 0) {
        return EXIT_FAILURE;
    }

    sulfur_audio_playback_description probe = {
        .format = {.sample_rate = 48000U, .sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED, .channel_count = 2U,
            .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT}},
        .queue_frames = 128U,
    };
    sulfur_audio_stream *stream = NULL;
    sulfur_status status = sulfur_audio_playback_create(first, &probe, &stream);
    if (status == SULFUR_STATUS_INITIALIZATION_FAILED && getenv("SULFUR_TEST_REQUIRE_PIPEWIRE") == NULL) {
        puts("SKIP: no PipeWire daemon is reachable; set XDG_RUNTIME_DIR or PIPEWIRE_REMOTE");
        sulfur_audio_context_destroy(second);
        sulfur_audio_context_destroy(first);
        return EXIT_SUCCESS;
    }
    check(status == SULFUR_STATUS_SUCCESS, "open playback with automatic PipeWire");
    check(sulfur_audio_context_backend(first) == backend, "automatically selected the PipeWire backend");
    sulfur_audio_stream_destroy(stream);
    check(sulfur_audio_backend_initialize(second, backend) == SULFUR_STATUS_SUCCESS,
          "initialize PipeWire backend in a second context");
    if (failures != 0) {
        sulfur_audio_context_destroy(second);
        sulfur_audio_context_destroy(first);
        return EXIT_FAILURE;
    }

    check(sulfur_audio_device_refresh(first) == SULFUR_STATUS_SUCCESS, "refresh first context");
    size_t first_count = check_snapshot(first);
    check(sulfur_audio_device_refresh(first) == SULFUR_STATUS_SUCCESS, "refresh first context again");
    size_t repeated = 0U;
    check(sulfur_audio_device_count(first, &repeated) == SULFUR_STATUS_SUCCESS && repeated == first_count,
          "stable repeated refresh");

    size_t second_count = 0U;
    check(sulfur_audio_device_count(second, &second_count) == SULFUR_STATUS_SUCCESS && second_count == 0U,
          "second context has its own empty snapshot");
    check(sulfur_audio_device_refresh(second) == SULFUR_STATUS_SUCCESS, "refresh second context");
    check(sulfur_audio_device_count(second, &second_count) == SULFUR_STATUS_SUCCESS && second_count == first_count,
          "independent contexts see the same devices");

    check(sulfur_audio_backend_shutdown(first) == SULFUR_STATUS_SUCCESS, "shut down first backend");
    check(sulfur_audio_device_count(first, &repeated) == SULFUR_STATUS_SUCCESS && repeated == 0U,
          "shutdown clears devices");
    check(sulfur_audio_device_count(second, &second_count) == SULFUR_STATUS_SUCCESS && second_count == first_count,
          "shutdown leaves the other context intact");
    check(sulfur_audio_device_refresh(second) == SULFUR_STATUS_SUCCESS, "refresh after other context shutdown");
    size_t added = 0U;
    uint32_t defaults = 0U;
    sulfur_audio_device_event event;
    bool available = true;
    while (available && sulfur_audio_device_poll_event(second, &event, &available) == SULFUR_STATUS_SUCCESS &&
           available) {
        added += event.type == SULFUR_AUDIO_DEVICE_ADDED;
        defaults |= event.type == SULFUR_AUDIO_DEVICE_DEFAULT_CHANGED ? event.directions : 0U;
        check(event.type != SULFUR_AUDIO_DEVICE_REMOVED, "no device removed while idle");
    }
    check(sulfur_audio_device_count(second, &second_count) == SULFUR_STATUS_SUCCESS && added == second_count,
          "device events announce every device");
    printf("%zu devices added, default directions 0x%x\n", added, defaults);

    check_playback(second, SULFUR_AUDIO_DEFAULT_DEVICE, SULFUR_AUDIO_INTERLEAVED,
                   "interleaved F32 playback on the default device");
    for (size_t index = 0U; index < second_count; index++) {
        sulfur_audio_device_information info;
        if (sulfur_audio_device_at(second, index, &info) == SULFUR_STATUS_SUCCESS &&
            (info.default_directions & SULFUR_AUDIO_DEVICE_PLAYBACK) != 0U) {
            check_playback(second, info.id, SULFUR_AUDIO_PLANAR, "planar S16 playback on the named default sink");
        }
    }

    check_capture(first, SULFUR_AUDIO_DEFAULT_DEVICE, SULFUR_AUDIO_INTERLEAVED,
                  "interleaved F32 capture using automatic PipeWire");
    check(sulfur_audio_context_backend(first) == backend, "capture automatically selected PipeWire");
    for (size_t index = 0U; index < second_count; index++) {
        sulfur_audio_device_information info;
        if (sulfur_audio_device_at(second, index, &info) == SULFUR_STATUS_SUCCESS &&
            (info.default_directions & SULFUR_AUDIO_DEVICE_CAPTURE) != 0U) {
            check_capture(second, info.id, SULFUR_AUDIO_PLANAR, "planar S16 capture from the named default source");
        }
    }

    sulfur_audio_context_destroy(second);
    sulfur_audio_context_destroy(first);
    printf("%zu PipeWire audio devices\n", first_count);
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
