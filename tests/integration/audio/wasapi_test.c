#include <sulfur/audio.h>

#include <math.h>
#include <stdio.h>
#include <windows.h>

static int failures;

static void check(bool condition, const char *message)
{
    if (!condition) {
        fprintf(stderr, "FAIL: %s\n", message);
        ++failures;
    }
}

int main(void)
{
    sulfur_audio_context *context = NULL;
    check(sulfur_audio_context_create(&context) == SULFUR_STATUS_SUCCESS, "context create");
    if (context == NULL) {
        return 1;
    }

    sulfur_audio_playback_description probe = {
        .device = SULFUR_AUDIO_DEFAULT_DEVICE,
        .format = {
            .sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED,
            .sample_rate = 48000U,
            .channel_count = 2U,
            .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
        },
        .queue_frames = 128U,
    };
    sulfur_audio_stream *probe_stream = NULL;
    sulfur_status probe_status = sulfur_audio_playback_create(context, &probe, &probe_stream);
    check(probe_status == SULFUR_STATUS_SUCCESS, "default playback create");
    if (probe_stream != NULL) {
        sulfur_audio_stream_destroy(probe_stream);
    }

    size_t count = 0U;
    check(sulfur_audio_device_refresh(context) == SULFUR_STATUS_SUCCESS, "device refresh");
    check(sulfur_audio_device_count(context, &count) == SULFUR_STATUS_SUCCESS, "device count");
    check(count > 0U, "at least one audio device");
    bool playback_default = false;
    sulfur_audio_device_id playback_id = SULFUR_AUDIO_DEFAULT_DEVICE;
    for (size_t index = 0U; index < count; ++index) {
        sulfur_audio_device_information info;
        check(sulfur_audio_device_at(context, index, &info) == SULFUR_STATUS_SUCCESS, "device at index");
        check(info.id != SULFUR_AUDIO_DEFAULT_DEVICE, "device id is not the default sentinel");
        check(info.name != NULL && info.name[0] != '\0', "device name");
        check(info.description != NULL && info.description[0] != '\0', "device description");
        check(info.directions != 0U, "device directions");
        if ((info.default_directions & SULFUR_AUDIO_DEVICE_PLAYBACK) != 0U) {
            playback_default = true;
            playback_id = info.id;
        }
        printf("%s (%s)\n", info.description, info.name);
    }
    check(playback_default, "default playback device");

    sulfur_audio_playback_description desc = {
        .device = SULFUR_AUDIO_DEFAULT_DEVICE,
        .format = {
            .sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_INTERLEAVED,
            .sample_rate = 48000U,
            .channel_count = 2U,
            .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
        },
        .queue_frames = 4800U,
    };
    sulfur_audio_stream *stream = NULL;
    sulfur_status status = sulfur_audio_playback_create(context, &desc, &stream);
    check(status == SULFUR_STATUS_SUCCESS, "default playback create");
    if (status == SULFUR_STATUS_SUCCESS) {
        float samples[256 * 2];
        sulfur_audio_buffer_view view = {
            .format = desc.format,
            .planes = {samples},
        };
        check(sulfur_audio_stream_start(stream) == SULFUR_STATUS_SUCCESS, "start playback");
        size_t queued = 0U;
        for (uint32_t attempt = 0U; attempt < 200U && queued < 4800U; ++attempt) {
            size_t writable = 0U;
            check(sulfur_audio_stream_writable(stream, &writable) == SULFUR_STATUS_SUCCESS, "writable");
            size_t frames = writable < 256U ? writable : 256U;
            if (frames == 0U) {
                Sleep(10);
                continue;
            }
            for (size_t frame = 0U; frame < frames; ++frame) {
                float sample = 0.05f * sinf(6.2831853f * 440.0f * (float)(queued + frame) / 48000.0f);
                samples[frame * 2U] = sample;
                samples[frame * 2U + 1U] = sample;
            }
            view.frames = frames;
            size_t written = 0U;
            check(sulfur_audio_stream_write(stream, &view, &written) == SULFUR_STATUS_SUCCESS &&
                  written == frames, "write frames");
            queued += written;
        }
        check(queued == 4800U, "queued playback frames");
        Sleep(150);
        check(sulfur_audio_stream_stop(stream) == SULFUR_STATUS_SUCCESS, "stop playback");
        sulfur_audio_stream_destroy(stream);
    }

    if (playback_id != SULFUR_AUDIO_DEFAULT_DEVICE) {
        desc.device = playback_id;
        stream = NULL;
        check(sulfur_audio_playback_create(context, &desc, &stream) == SULFUR_STATUS_SUCCESS,
              "named playback create");
        if (stream != NULL) {
            sulfur_audio_stream_destroy(stream);
        }
    }

    sulfur_audio_context_destroy(context);
    return failures == 0 ? 0 : 1;
}
