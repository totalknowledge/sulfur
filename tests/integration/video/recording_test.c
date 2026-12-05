#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/audio/webm.h>
#include <sulfur/format/video/av1.h>
#include <sulfur/format/video/recording.h>

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(operation) do { \
    const sulfur_status status = (operation); \
    if (status != SULFUR_STATUS_SUCCESS) { \
        fprintf(stderr, "%s:%d: %s returned %s\n", __FILE__, __LINE__, #operation, sulfur_status_string(status)); \
        abort(); \
    } \
} while (false)

static void record(const char *path, unsigned channels)
{
    sulfur_video_context *context = NULL;
    CHECK(sulfur_video_context_create(1, &context));
    CHECK(sulfur_video_context_register(context, sulfur_video_av1_software_backend()));
    sulfur_video_recording_config config;
    sulfur_video_recording_config_default(&config);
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
        sulfur_video_frame_desc desc = config.video.frame;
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
    const sulfur_webm_info *info = sulfur_webm_reader_info(reader);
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
    const int length = snprintf(path, sizeof(path), "%s/sulfur-recording-XXXXXX", temp);
    assert(length > 0 && (size_t)length < sizeof(path));
    int file = mkstemp(path);
    assert(file >= 0 && !close(file));
    record(path, 1);
    record(path, 2);
    record(path, 6);
    assert(!unlink(path));
    return EXIT_SUCCESS;
}
