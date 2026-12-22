#define _POSIX_C_SOURCE 200809L
#include <sulfur/format/video/av1.h>
#include <sulfur/format/webm.h>
#include <sulfur/video_playback.h>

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

#ifdef SULFUR_TEST_VULKAN_VIDEO
#include <sulfur/format/video/recording.h>
#include <sulfur/format/video/webm.h>
#include <sulfur/graphics_video.h>
#include <sulfur/video_vulkan.h>

bool sulfur_vulkan_av1_decode_available(void);

static bool hardware_encode_available(uint32_t width, uint32_t height)
{
    sulfur_device_context *devices = NULL;
    if (sulfur_device_init(&devices) != SULFUR_STATUS_SUCCESS) {
        return false;
    }
    const sulfur_vulkan_video_av1_profile profile = {.encode = true, .profile = STD_VIDEO_AV1_PROFILE_MAIN,
        .chroma = VK_VIDEO_CHROMA_SUBSAMPLING_420_BIT_KHR, .depth = VK_VIDEO_COMPONENT_BIT_DEPTH_8_BIT_KHR};
    bool available = false;
    size_t count;
    CHECK(sulfur_device_count(devices, &count));
    for (size_t i = 0; i < count; ++i) {
        sulfur_device_information device;
        CHECK(sulfur_device_get(devices, i, &device));
        if (device.type == SULFUR_DEVICE_TYPE_CPU) {
            continue;
        }
        sulfur_vulkan_video_queues queues;
        sulfur_vulkan_video_av1_capabilities caps;
        CHECK(sulfur_vulkan_video_discover(devices, i, &queues));
        if (queues.encode_queue_mask && queues.synchronization2 &&
            sulfur_vulkan_video_get_av1(devices, i, &profile, &caps) == SULFUR_STATUS_SUCCESS &&
            (caps.rate_control_modes & VK_VIDEO_ENCODE_RATE_CONTROL_MODE_DISABLED_BIT_KHR) &&
            width >= caps.video.minCodedExtent.width && width <= caps.video.maxCodedExtent.width &&
            height >= caps.video.minCodedExtent.height && height <= caps.video.maxCodedExtent.height &&
            width % caps.coded_alignment.width == 0 && height % caps.coded_alignment.height == 0) {
            available = true;
            break;
        }
    }
    sulfur_device_destroy(devices);
    return available;
}

static void verify_recording_backends(const char *path)
{
    sulfur_video_recording_configuration config;
    sulfur_video_recording_configuration_default(&config);
    config.video.frame.width = 640;
    config.video.frame.height = 384;
    config.video.keyframe_interval = 3;
    config.video.quality = 20;
    const bool encoding_available = hardware_encode_available(config.video.frame.width, config.video.frame.height);
    const bool decoding_available = sulfur_vulkan_av1_decode_available();
    sulfur_video_recording *recording = NULL;
    CHECK(sulfur_video_recording_create(&config, NULL, path, &recording));
    assert(strcmp(sulfur_video_recording_backend(recording), encoding_available ? "vulkan-av1-encode" : "libaom") == 0);
    if (!encoding_available) {
        fprintf(stderr, "Skipped physical AV1 encoding and hardware-to-software interoperability: no compatible encode profile\n");
        assert(!getenv("SULFUR_TEST_REQUIRE_AV1_ENCODE"));
    }
    for (unsigned i = 0; i < 5; ++i) {
        sulfur_video_frame_description desc = config.video.frame;
        desc.timestamp_ns = i * 40000000ULL;
        desc.duration_ns = 40000000;
        sulfur_video_frame *source = NULL;
        CHECK(sulfur_video_frame_create(&desc, config.video.max_frame_bytes, &source));
        sulfur_video_plane planes[3];
        assert(sulfur_video_frame_planes(source, planes) == 3);
        memset(planes[0].data, 72 + 12 * i, planes[0].stride * planes[0].rows);
        memset(planes[1].data, 96, planes[1].stride * planes[1].rows);
        memset(planes[2].data, 160, planes[2].stride * planes[2].rows);
        CHECK(sulfur_video_recording_submit_frame(recording, source));
        sulfur_video_frame_release(source);
    }
    CHECK(sulfur_video_recording_finalize(recording));
    fprintf(stderr, "AV1 recording backend: %s\n", sulfur_video_recording_backend(recording));
    sulfur_video_recording_destroy(recording);

    sulfur_webm_reader *reader = NULL;
    CHECK(sulfur_webm_reader_open_file(path, &config.limits, &reader));
    sulfur_video_context *context = NULL;
    CHECK(sulfur_video_av1_context_create(&context));
    sulfur_webm_video_stream *stream = NULL;
    CHECK(sulfur_webm_video_stream_create(reader, 1, context, &config.video, "libaom", false, &stream));
    sulfur_video_context_destroy(context);
    for (unsigned i = 0; i < 5; ++i) {
        sulfur_video_frame *frame = NULL;
        bool eof = false;
        CHECK(sulfur_webm_video_stream_read(stream, 8, &frame, &eof));
        assert(frame && !eof);
        const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(frame);
        assert(desc->timestamp_ns == i * 40000000ULL && desc->duration_ns == 40000000);
        sulfur_video_plane planes[3];
        assert(sulfur_video_frame_planes(frame, planes) == 3);
        const int expected = 72 + 12 * (int)i;
        const uint8_t *luma = planes[0].data;
        size_t sum = 0;
        const size_t pixels = planes[0].stride * planes[0].rows;
        for (size_t j = 0; j < pixels; ++j) {
            sum += luma[j];
        }
        assert(abs((int)(sum / pixels) - expected) < 8);
        sulfur_video_frame_release(frame);
    }
    sulfur_video_frame *end = NULL;
    bool eof = false;
    CHECK(sulfur_webm_video_stream_read(stream, 8, &end, &eof));
    assert(!end && eof);
    assert(strcmp(sulfur_webm_video_stream_backend(stream), "libaom") == 0);
    sulfur_webm_video_stream_destroy(stream);
    sulfur_webm_reader_destroy(reader);

    sulfur_video_playback *playback = NULL;
    CHECK(sulfur_video_load(path, &playback));
    assert(!sulfur_video_playback_has_audio(playback));
    CHECK(sulfur_video_playback_step(playback, &end));
    assert(end && sulfur_video_frame_get_description(end)->timestamp_ns == 0);
    sulfur_video_frame_release(end);
    fprintf(stderr, "AV1 playback backend: %s\n", sulfur_video_playback_backend(playback));
    assert(strcmp(sulfur_video_playback_backend(playback), decoding_available ? "vulkan-av1-decode" : "libaom") == 0);
    CHECK(sulfur_video_playback_seek(playback, 160000000));
    CHECK(sulfur_video_playback_step(playback, &end));
    assert(end && sulfur_video_frame_get_description(end)->timestamp_ns == 160000000);
    sulfur_video_frame_release(end);
    sulfur_video_playback_destroy(playback);
}

static void verify_hardware_decode(void)
{
    const bool available = sulfur_vulkan_av1_decode_available();
    if (!available) {
        fprintf(stderr, "Skipped physical AV1 decoding: no compatible decode queue\n");
        assert(!getenv("SULFUR_TEST_REQUIRE_AV1_DECODE"));
    }
    sulfur_graphics_context *graphics = NULL;
    sulfur_graphics_video *display = NULL;
    sulfur_graphics_target *target = NULL;
    sulfur_graphics_geometry *quad = NULL;
    sulfur_video_frame *retained = NULL;
    sulfur_video_context *context = NULL;
    sulfur_video_encoder *encoder = NULL;
    sulfur_video_decoder *decoder = NULL;
    sulfur_video_codec_configuration codec;
    sulfur_video_codec_configuration_default(&codec);
    codec.frame.width = 160;
    codec.frame.height = 128;
    codec.rate_control = SULFUR_VIDEO_RATE_LOSSLESS;
    codec.keyframe_interval = 4;
    CHECK(sulfur_video_av1_context_create(&context));
    CHECK(sulfur_video_encoder_create(context, &codec, "libaom", false, &encoder));
    CHECK(sulfur_video_decoder_create(context, &codec, NULL, true, &decoder));
    sulfur_video_context_destroy(context);
    if (available) {
        const sulfur_status status = sulfur_graphics_context_create(&graphics);
        if (status == SULFUR_STATUS_SUCCESS) {
            CHECK(sulfur_graphics_offscreen_target_create(graphics, codec.frame.width, codec.frame.height, &target));
            CHECK(sulfur_graphics_video_create(graphics, codec.frame.width, codec.frame.height, &display));
            const float positions[] = {0, 0, 160, 0, 160, 128, 0, 128};
            const float texcoords[] = {0, 0, 1, 0, 1, 1, 0, 1};
            const uint32_t indices[] = {0, 1, 2, 0, 2, 3};
            const sulfur_graphics_geometry_description shape = {.positions = positions, .position_components = 2,
                .vertex_count = 4, .texcoords = texcoords, .indices = indices, .index_count = 6,
                .topology = SULFUR_GRAPHICS_TRIANGLES};
            CHECK(sulfur_graphics_geometry_create(graphics, &shape, &quad));
        } else {
            assert(status == SULFUR_STATUS_UNSUPPORTED || status == SULFUR_STATUS_NO_PHYSICAL_DEVICES);
        }
    }
    for (unsigned i = 0; i < 5; ++i) {
        sulfur_video_frame_description desc = codec.frame;
        desc.timestamp_ns = i * 40000000ULL;
        desc.duration_ns = 40000000;
        sulfur_video_frame *source = NULL;
        CHECK(sulfur_video_frame_create(&desc, codec.max_frame_bytes, &source));
        sulfur_video_plane planes[3];
        assert(sulfur_video_frame_planes(source, planes) == 3);
        for (unsigned plane = 0; plane < 3; ++plane) {
            memset(planes[plane].data, 48 + 32 * plane + i, planes[plane].stride * planes[plane].rows);
        }
        uint8_t *original = planes[0].data;
        for (size_t y = 0; y < desc.height; ++y) {
            for (size_t x = 0; x < desc.width; ++x) {
                original[y * planes[0].stride + x] = 32 + (uint8_t)(((x + 3 * i) / 8 + y / 8) % 8) * 20;
            }
        }
        CHECK(sulfur_video_encoder_submit(encoder, source));
        sulfur_video_packet packet;
        CHECK(sulfur_video_encoder_receive(encoder, &packet));
        CHECK(sulfur_video_decoder_submit(decoder, &packet));
        sulfur_video_frame *decoded = NULL;
        CHECK(sulfur_video_decoder_receive(decoder, &decoded));
        assert(strcmp(sulfur_video_decoder_backend(decoder), available ? "vulkan-av1-decode" : "libaom") == 0);
        const sulfur_video_frame_description *result = sulfur_video_frame_get_description(decoded);
        assert(result->timestamp_ns == desc.timestamp_ns && result->duration_ns == desc.duration_ns);
        if (display) {
            assert(sulfur_video_frame_native(decoded));
            CHECK(sulfur_graphics_video_update(display, decoded));
            assert(sulfur_graphics_video_texture(display));
            if (i == 0) {
                CHECK(sulfur_graphics_begin(target, desc.width, desc.height, 1));
                CHECK(sulfur_graphics_draw_textured(target, quad, sulfur_graphics_video_texture(display), NULL,
                    SULFUR_GRAPHICS_FILTER_NEAREST, (sulfur_graphics_color){1, 1, 1, 1}));
                CHECK(sulfur_graphics_end(target));
                uint8_t pixels[160 * 128 * 4];
                CHECK(sulfur_graphics_target_read_rgba8(target, pixels, sizeof(pixels)));
                const size_t first = (10 * 160 + 5) * 4, second = first + 32 * 4;
                assert(pixels[first + 3] == 255 && pixels[second + 3] == 255 && pixels[first + 1] != pixels[second + 1]);
            }
        }
        assert(sulfur_video_frame_planes(decoded, planes) == (available ? 2U : 3U));
        const uint8_t *luma = planes[0].data;
        for (size_t j = 0; j < planes[0].stride * planes[0].rows; ++j) {
            if (luma[j] != original[j]) {
                fprintf(stderr, "AV1 luma mismatch at frame %u, sample %zu (%u expected %u)\n", i, j, luma[j], original[j]);
                abort();
            }
        }
        sulfur_video_frame_release(source);
        if (i == 0) {
            assert(sulfur_video_frame_retain(decoded));
            retained = decoded;
        }
        sulfur_video_frame_release(decoded);
        if (i == 3) {
            CHECK(sulfur_video_decoder_reset(decoder));
        }
    }
    CHECK(sulfur_video_decoder_drain(decoder));
    CHECK(sulfur_video_encoder_drain(encoder));
    fprintf(stderr, "AV1 decode backend: %s\n", sulfur_video_decoder_backend(decoder));
    sulfur_video_decoder_destroy(decoder);
    sulfur_video_encoder_destroy(encoder);
    sulfur_video_plane old[3];
    assert(sulfur_video_frame_planes(retained, old) == (available ? 2U : 3U));
    assert(*(const uint8_t *)old[0].data == 32);
    sulfur_video_frame_release(retained);
    sulfur_graphics_video_destroy(display);
    if (graphics) {
        CHECK(sulfur_graphics_geometry_destroy(quad));
        sulfur_graphics_target_destroy(target);
        CHECK(sulfur_graphics_context_destroy(graphics));
    }
}
#endif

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
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 0);
    sulfur_video_frame_release(frame);
    CHECK(sulfur_video_playback_seek(playback, 67000000));
    CHECK(sulfur_video_playback_step(playback, &frame));
    assert(frame && sulfur_video_frame_get_description(frame)->timestamp_ns == 67000000);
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
    sulfur_video_codec_configuration codec;
    sulfur_video_codec_configuration_default(&codec);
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
        sulfur_video_frame_description desc = codec.frame;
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
    const sulfur_webm_information *info = sulfur_webm_reader_information(reader);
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
        const sulfur_video_frame_description *desc = sulfur_video_frame_get_description(frame);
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
    const int size = snprintf(path, sizeof(path), "%s/sulfur-video.webm", temp);
    assert(size > 0 && (size_t)size < sizeof(path));
    FILE *temporary = fopen(path, "wbx");
    assert(temporary && !fclose(temporary));
    round_trip(path, SULFUR_VIDEO_I420);
    round_trip(path, SULFUR_VIDEO_I010);
    round_trip(path, SULFUR_VIDEO_NV12);
    round_trip(path, SULFUR_VIDEO_P010);
    round_trip(path, SULFUR_VIDEO_I422);
    round_trip(path, SULFUR_VIDEO_I444);
    verify_codec_private(path);
#ifdef SULFUR_TEST_VULKAN_VIDEO
    verify_hardware_decode();
    verify_recording_backends(path);
#endif
    assert(!remove(path));
    return EXIT_SUCCESS;
}
