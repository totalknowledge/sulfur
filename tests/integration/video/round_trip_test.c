#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/video/av1.h>
#include <sulfur/format/webm.h>
#include <sulfur/video_playback.h>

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

typedef struct fixture_resource {
    unsigned char *data;
    size_t size;
    bool released;
} fixture_resource;

static void release_fixture(const void *data, void *user)
{
    fixture_resource *fixture = user;
    assert(data == fixture->data && !fixture->released);
    fixture->released = true;
}

static sulfur_status resolve_fixture(const char *path, size_t max_bytes, void *user, sulfur_asset_resource *resource)
{
    fixture_resource *fixture = user;
    assert(strcmp(path, "fixture.webm") == 0);
    if (fixture->size > max_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *resource = (sulfur_asset_resource){fixture->data, fixture->size, release_fixture, fixture};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_custom(const char *source, const char *reference, size_t max_bytes,
    void *user, sulfur_asset_resource *resource, sulfur_asset_location *location)
{
    (void)source;
    (void)location;
    assert(strcmp(reference, "video-test://library/fixture.webm") == 0);
    return resolve_fixture("fixture.webm", max_bytes, user, resource);
}

static void verify_inputs(const char *path, sulfur_webm_limits limits)
{
    FILE *file = fopen(path, "rb");
    assert(file && !fseek(file, 0, SEEK_END));
    const long size = ftell(file);
    assert(size > 0 && !fseek(file, 0, SEEK_SET));
    fixture_resource fixture = {.size = (size_t)size};
    fixture.data = malloc(fixture.size);
    assert(fixture.data && fread(fixture.data, 1, fixture.size, file) == fixture.size && !fclose(file));
    sulfur_webm_reader *reader = NULL;
    CHECK(sulfur_webm_reader_open_memory(fixture.data, fixture.size, &limits, &reader));
    sulfur_webm_reader_destroy(reader);
    assert(sulfur_webm_reader_open_memory(fixture.data, fixture.size / 2, &limits, &reader) != SULFUR_STATUS_SUCCESS);
    const sulfur_asset_resolver resolver = {.path = resolve_fixture, .user = &fixture};
    sulfur_asset_transfer_budget *budget = NULL;
    const sulfur_asset_transfer_usage available = {.requests = 1, .bytes = fixture.size};
    CHECK(sulfur_asset_transfer_budget_create(available, (sulfur_asset_transfer_usage){0}, &budget));
    sulfur_asset_transfer_scope scope = {.limit = available};
    sulfur_asset_diagnostic diagnostic;
    CHECK(sulfur_webm_reader_resolve(&resolver, budget, &scope, NULL, "fixture.webm", &limits, &diagnostic, &reader));
    assert(!fixture.released && scope.used.bytes == fixture.size);
    sulfur_webm_reader_destroy(reader);
    assert(fixture.released);
    assert(sulfur_webm_reader_resolve(&resolver, budget, &scope, NULL, "fixture.webm", &limits, &diagnostic, &reader) ==
        SULFUR_STATUS_INVALID_RANGE);
    assert(diagnostic.status == SULFUR_STATUS_INVALID_RANGE);
    sulfur_asset_transfer_budget_destroy(budget);
    fixture.released = false;
    CHECK(sulfur_asset_provider_register("video-test", resolve_custom, &fixture));
    sulfur_video_playback *playback = NULL;
    CHECK(sulfur_video_load("video-test://library/fixture.webm", &playback));
    assert(sulfur_video_playback_duration(playback) == 125000000);
    sulfur_video_frame *frame = NULL;
    CHECK(sulfur_video_playback_step(playback, &frame));
    assert(frame && sulfur_video_frame_description(frame)->timestamp_ns == 0);
    sulfur_video_frame_release(frame);
    CHECK(sulfur_video_playback_seek(playback, 67000000));
    CHECK(sulfur_video_playback_step(playback, &frame));
    assert(frame && sulfur_video_frame_description(frame)->timestamp_ns == 67000000);
    sulfur_video_frame_release(frame);
    sulfur_video_playback_destroy(playback);
    CHECK(sulfur_asset_provider_unregister("video-test"));
    assert(fixture.released);
    free(fixture.data);
}

static void round_trip(const char *path, sulfur_video_pixel_format format)
{
    sulfur_video_context *context = NULL;
    sulfur_video_encoder *encoder = NULL;
    sulfur_video_decoder *decoder = NULL;
    sulfur_video_codec_config codec;
    sulfur_video_codec_config_default(&codec);
    codec.frame.width = 64;
    codec.frame.height = 48;
    codec.frame.format = format;
    codec.rate_control = SULFUR_VIDEO_RATE_LOSSLESS;
    codec.keyframe_interval = 2;
    CHECK(sulfur_video_context_create(1, &context));
    CHECK(sulfur_video_context_register(context, sulfur_video_av1_software_backend()));
    assert(sulfur_video_context_backend(context, 0) && !sulfur_video_context_backend(context, 1));
    assert(sulfur_video_encoder_create(context, &codec, "unavailable", false, &encoder) == SULFUR_STATUS_UNSUPPORTED);
    CHECK(sulfur_video_encoder_create(context, &codec, "unavailable", true, &encoder));
    CHECK(sulfur_video_decoder_create(context, &codec, "libaom", false, &decoder));
    sulfur_video_context_destroy(context);
    assert(strcmp(sulfur_video_encoder_backend(encoder), "libaom") == 0);

    sulfur_webm_limits limits;
    sulfur_webm_limits_default(&limits);
    unsigned char av1_config[4];
    size_t config_size;
    CHECK(sulfur_video_encoder_configuration(encoder, av1_config, sizeof(av1_config), &config_size));
    const sulfur_webm_track track = {.number = 1, .codec = SULFUR_WEBM_AV1, .width = 64, .height = 48,
        .codec_private = av1_config, .codec_private_size = config_size};
    sulfur_webm_writer *writer = NULL;
    CHECK(sulfur_webm_writer_open_file(path, &track, 1, &limits, &writer));
    const uint64_t times[] = {0, 40000000, 67000000, 93000000, 125000000};
    const size_t frames = sizeof(times) / sizeof(*times) - 1;
    const bool interleaved = format == SULFUR_VIDEO_NV12 || format == SULFUR_VIDEO_P010;
    const bool high = format == SULFUR_VIDEO_I010 || format == SULFUR_VIDEO_P010;
    const sulfur_video_pixel_format decoded_format = interleaved ?
        (high ? SULFUR_VIDEO_I010 : SULFUR_VIDEO_I420) : format;
    for (size_t i = 0; i < frames; ++i) {
        sulfur_video_frame_desc desc = codec.frame;
        desc.timestamp_ns = times[i];
        desc.duration_ns = times[i + 1] - times[i];
        sulfur_video_frame *frame = NULL;
        CHECK(sulfur_video_frame_create(&desc, codec.max_frame_bytes, &frame));
        sulfur_video_plane planes[3];
        const size_t plane_count = sulfur_video_frame_planes(frame, planes);
        assert(plane_count == (interleaved ? 2 : 3));
        for (size_t plane = 0; plane < plane_count; ++plane) {
            const size_t count = planes[plane].stride * planes[plane].rows / (high ? 2 : 1);
            for (size_t sample = 0; sample < count; ++sample) {
                const unsigned component = plane + ((interleaved && plane == 1) ? sample % 2 : 0);
                const unsigned value = 28 + i * 8 + component * 32;
                if (high) {
                    ((uint16_t *)planes[plane].data)[sample] = value * (interleaved ? 256 : 4);
                } else {
                    ((uint8_t *)planes[plane].data)[sample] = value;
                }
            }
        }
        CHECK(sulfur_video_encoder_submit(encoder, frame));
        assert(sulfur_video_encoder_submit(encoder, frame) == SULFUR_STATUS_RESOURCE_BUSY);
        sulfur_video_frame_release(frame);
        sulfur_video_packet coded;
        CHECK(sulfur_video_encoder_receive(encoder, &coded));
        assert(coded.timestamp_ns == desc.timestamp_ns && coded.duration_ns == desc.duration_ns);
        assert(coded.keyframe == (i % 2 == 0));
        sulfur_webm_packet packet = {.track = 1, .data = coded.data, .size = coded.size,
            .timestamp_ns = coded.timestamp_ns, .duration_ns = coded.duration_ns, .keyframe = coded.keyframe};
        CHECK(sulfur_webm_writer_submit(writer, &packet));
    }
    CHECK(sulfur_video_encoder_drain(encoder));
    sulfur_video_packet coded;
    assert(sulfur_video_encoder_receive(encoder, &coded) == SULFUR_STATUS_RESOURCE_BUSY);
    CHECK(sulfur_webm_writer_finalize(writer));
    CHECK(sulfur_webm_writer_finalize(writer));
    sulfur_webm_writer_destroy(writer);
    sulfur_video_encoder_destroy(encoder);

    sulfur_webm_reader *reader = NULL;
    CHECK(sulfur_webm_reader_open_file(path, &limits, &reader));
    const sulfur_webm_info *info = sulfur_webm_reader_info(reader);
    assert(info && info->duration_ns == times[frames] && info->track_count == 1);
    const sulfur_webm_track *discovered = sulfur_webm_reader_track(reader, 0);
    assert(discovered && discovered->codec == SULFUR_WEBM_AV1 && discovered->width == codec.frame.width);
    CHECK(sulfur_webm_reader_select(reader, discovered->number));
    for (size_t i = 0; i < frames; ++i) {
        sulfur_webm_packet packet;
        bool eof;
        CHECK(sulfur_webm_reader_next(reader, &packet, &eof));
        assert(!eof && packet.timestamp_ns == times[i] && packet.duration_ns == times[i + 1] - times[i]);
        coded = (sulfur_video_packet){packet.data, packet.size, packet.timestamp_ns, packet.duration_ns, packet.keyframe};
        CHECK(sulfur_video_decoder_submit(decoder, &coded));
        sulfur_video_frame *frame = NULL;
        CHECK(sulfur_video_decoder_receive(decoder, &frame));
        const sulfur_video_frame_desc *desc = sulfur_video_frame_description(frame);
        assert(desc->format == decoded_format && desc->timestamp_ns == times[i]);
        sulfur_video_plane planes[3];
        assert(sulfur_video_frame_planes(frame, planes) == 3);
        for (size_t plane = 0; plane < 3; ++plane) {
            const unsigned value = 28 + i * 8 + plane * 32;
            for (size_t j = 0; j < planes[plane].stride * planes[plane].rows / (high ? 2u : 1u); ++j) {
                assert(high ? ((const uint16_t *)planes[plane].data)[j] == value * 4 :
                    ((const uint8_t *)planes[plane].data)[j] == value);
            }
        }
        sulfur_video_frame_release(frame);
    }
    bool eof;
    sulfur_webm_packet packet;
    CHECK(sulfur_webm_reader_next(reader, &packet, &eof));
    assert(eof);
    CHECK(sulfur_video_decoder_drain(decoder));
    uint64_t actual;
    CHECK(sulfur_webm_reader_seek(reader, 1, times[3], &actual));
    assert(actual == times[2]);
    CHECK(sulfur_video_decoder_reset(decoder));
    CHECK(sulfur_webm_reader_next(reader, &packet, &eof));
    assert(!eof && packet.keyframe && packet.timestamp_ns == times[2]);
    coded = (sulfur_video_packet){packet.data, packet.size, packet.timestamp_ns, packet.duration_ns, packet.keyframe};
    CHECK(sulfur_video_decoder_submit(decoder, &coded));
    sulfur_video_frame *frame = NULL;
    CHECK(sulfur_video_decoder_receive(decoder, &frame));
    sulfur_video_frame_release(frame);
    sulfur_webm_reader_destroy(reader);
    sulfur_video_decoder_destroy(decoder);

    verify_inputs(path, limits);
    limits.max_source_bytes = 32;
    assert(sulfur_webm_reader_open_file(path, &limits, &reader) == SULFUR_STATUS_INVALID_RANGE);
    assert(sulfur_webm_reader_open_memory("garbage", 7, &limits, &reader) == SULFUR_STATUS_INVALID_PROGRAM);
}

static void verify_codec_private(const char *path)
{
    const uint8_t configuration[] = {
        0x81, 0x00, 0x0c, 0x00, 0x0a, 0x0a, 0x00, 0x00, 0x00, 0x02, 0xaf, 0xf7, 0x9b, 0x5f, 0x30, 0x08,
    };
    const uint8_t first_frame[] = {
        0x12, 0x00, 0x32, 0x17, 0x10, 0x00, 0x80, 0x00, 0x00, 0x4b, 0x17, 0xc5, 0x74, 0xf0,
        0xaf, 0xe0, 0xd3, 0x97, 0xc2, 0xd4, 0x5e, 0x98, 0xd2, 0xd2, 0x4c, 0x27, 0xc0,
    };
    const uint8_t last_frame[] = {
        0x12, 0x00, 0x32, 0x16, 0x10, 0x00, 0x80, 0x00, 0x00, 0x4b, 0x17, 0xc4, 0x68, 0xe0,
        0xaf, 0xe0, 0xd3, 0x9c, 0x4f, 0x31, 0x7a, 0x63, 0x4b, 0x4c, 0x22, 0x3c,
    };
    const sulfur_webm_track track = {.number = 1, .codec = SULFUR_WEBM_AV1, .width = 64, .height = 48,
        .codec_private = configuration, .codec_private_size = sizeof(configuration)};
    sulfur_webm_limits limits;
    sulfur_webm_limits_default(&limits);
    sulfur_webm_writer *writer = NULL;
    CHECK(sulfur_webm_writer_open_file(path, &track, 1, &limits, &writer));
    CHECK(sulfur_webm_writer_submit(writer, &(sulfur_webm_packet){.track = 1,
        .data = first_frame, .size = sizeof(first_frame), .duration_ns = 67000000, .keyframe = true}));
    CHECK(sulfur_webm_writer_submit(writer, &(sulfur_webm_packet){.track = 1,
        .data = last_frame, .size = sizeof(last_frame), .timestamp_ns = 67000000,
        .duration_ns = 58000000, .keyframe = true}));
    CHECK(sulfur_webm_writer_finalize(writer));
    sulfur_webm_writer_destroy(writer);
    verify_inputs(path, limits);
}

int main(int argc, char **argv)
{
    if (argc == 2) {
        round_trip(argv[1], SULFUR_VIDEO_I420);
        return EXIT_SUCCESS;
    }
    const char *temp = getenv("TEST_TMPDIR");
    assert(temp != NULL);
    char path[4096];
    const int size = snprintf(path, sizeof(path), "%s/sulfur-video-XXXXXX", temp);
    assert(size > 0 && (size_t)size < sizeof(path));
    const int fd = mkstemp(path);
    assert(fd >= 0 && !close(fd));
    round_trip(path, SULFUR_VIDEO_I420);
    round_trip(path, SULFUR_VIDEO_I010);
    round_trip(path, SULFUR_VIDEO_NV12);
    round_trip(path, SULFUR_VIDEO_P010);
    round_trip(path, SULFUR_VIDEO_I422);
    round_trip(path, SULFUR_VIDEO_I444);
    verify_codec_private(path);
    assert(!unlink(path));
    return EXIT_SUCCESS;
}
