#include <sulfur/format/audio.h>

#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cmocka.h>

static sulfur_audio_format make_format(sulfur_audio_sample_type sample_type, sulfur_audio_sample_layout layout,
                                       uint32_t channel_count, const sulfur_audio_channel *channels)
{
    sulfur_audio_format format = {
        .sample_type = sample_type,
        .layout = layout,
        .sample_rate = 48000U,
        .channel_count = channel_count,
    };
    memcpy(format.channels, channels, channel_count * sizeof(channels[0]));
    return format;
}

static const sulfur_audio_channel stereo[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT};

static uint32_t read_u32(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8U | (uint32_t)bytes[2] << 16U | (uint32_t)bytes[3] << 24U;
}

static uint32_t read_u16(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8U;
}

static void put_u16(unsigned char *bytes, uint32_t value)
{
    bytes[0] = (unsigned char)(value & 0xFFU);
    bytes[1] = (unsigned char)(value >> 8U);
}

static void put_u32(unsigned char *bytes, uint32_t value)
{
    put_u16(bytes, value & 0xFFFFU);
    put_u16(bytes + 2, value >> 16U);
}

/* Writes a RIFF header and a 16-byte fmt chunk; returns the next offset. */
static size_t put_header(unsigned char *bytes, uint32_t tag, uint32_t channels, uint32_t bits, uint32_t block_align)
{
    memcpy(bytes, "RIFF", 4);
    put_u32(bytes + 4, 0U);
    memcpy(bytes + 8, "WAVE", 4);
    memcpy(bytes + 12, "fmt ", 4);
    put_u32(bytes + 16, 16U);
    put_u16(bytes + 20, tag);
    put_u16(bytes + 22, channels);
    put_u32(bytes + 24, 44100U);
    put_u32(bytes + 28, 44100U * block_align);
    put_u16(bytes + 32, block_align);
    put_u16(bytes + 34, bits);
    return 36U;
}

static const sulfur_audio_codec *const *wav_only(void)
{
    static const sulfur_audio_codec *codecs[1];
    codecs[0] = sulfur_audio_wav_codec();
    return codecs;
}

static void test_codec_list(void **state)
{
    (void)state;
    size_t count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&count);
    assert_int_equal(count, 1U);
    assert_ptr_equal(codecs[0], sulfur_audio_wav_codec());
    assert_ptr_equal(sulfur_format_audio_codecs(NULL), codecs);
}

static void test_wav_round_trip_converts(void **state)
{
    (void)state;
    sulfur_audio_format stored = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &stored, &encoder), SULFUR_STATUS_SUCCESS);
    float left[3] = {0.5f, -0.25f, 1.0f};
    float right[3] = {-0.5f, 0.25f, -1.0f};
    sulfur_audio_buffer_view source = {
        .format = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR, 2U, stereo),
        .planes = {left, right},
        .frames = 3U,
    };
    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_SUCCESS);
    const void *data = NULL;
    size_t size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
    const unsigned char *bytes = data;
    assert_int_equal(size, 44U + 12U);
    assert_memory_equal(bytes, "RIFF", 4);
    assert_int_equal(read_u32(bytes + 4), size - 8U);
    assert_memory_equal(bytes + 8, "WAVEfmt ", 8);
    assert_int_equal(read_u32(bytes + 16), 16U);
    assert_int_equal(read_u16(bytes + 20), 1U);
    assert_int_equal(read_u16(bytes + 22), 2U);
    assert_int_equal(read_u32(bytes + 24), 48000U);
    assert_int_equal(read_u32(bytes + 28), 192000U);
    assert_int_equal(read_u16(bytes + 32), 4U);
    assert_int_equal(read_u16(bytes + 34), 16U);
    assert_memory_equal(bytes + 36, "data", 4);
    assert_int_equal(read_u32(bytes + 40), 12U);
    assert_int_equal(read_u16(bytes + 44), 16384U);
    assert_int_equal(read_u16(bytes + 46), (uint16_t)-16384);
    assert_int_equal(read_u16(bytes + 52), 32767U);

    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    const void *again = NULL;
    size_t again_size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &again, &again_size), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(again, data);
    assert_int_equal(again_size, size);

    size_t count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&count);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, count, data, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(info.codec, sulfur_audio_wav_codec());
    assert_true(sulfur_audio_format_equal(&info.format, &stored));
    assert_int_equal(info.frame_count, 3U);
    float decoded[8] = {0};
    sulfur_audio_buffer_view destination = {
        .format = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED, 2U, stereo),
        .planes = {decoded},
        .frames = 4U,
    };
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_decoder_read(decoder, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 3U);
    assert_float_equal(decoded[0], 0.5f, 0.0f);
    assert_float_equal(decoded[1], -0.5f, 0.0f);
    assert_float_equal(decoded[2], -0.25f, 0.0f);
    assert_float_equal(decoded[4], 32767.0f / 32768.0f, 0.0f);
    assert_float_equal(decoded[5], -1.0f, 0.0f);
    assert_int_equal(sulfur_audio_decoder_read(decoder, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);

    assert_int_equal(sulfur_audio_decoder_seek(decoder, 2U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_read(decoder, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 1U);
    assert_float_equal(decoded[1], -1.0f, 0.0f);
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 3U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 4U), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_decoder_seek(NULL, 0U), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_buffer_view mono = destination;
    mono.format.channel_count = 1U;
    mono.format.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_CENTER;
    assert_int_equal(sulfur_audio_decoder_read(decoder, &mono, &frames), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_decoder_read(NULL, &destination, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_read(decoder, NULL, &frames), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_read(decoder, &destination, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_get_info(NULL, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);
}

static void test_wav_sample_types(void **state)
{
    (void)state;
    const sulfur_audio_sample_type types[] = {
        SULFUR_AUDIO_SAMPLE_U8, SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_SAMPLE_S24,
        SULFUR_AUDIO_SAMPLE_S32, SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_SAMPLE_F64,
    };
    const uint32_t expected_tags[] = {1U, 1U, 0xFFFEU, 0xFFFEU, 0xFFFEU, 0xFFFEU};
    const sulfur_audio_channel mono[] = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER};
    double samples[3] = {0.5, -0.5, 0.25};
    sulfur_audio_buffer_view source = {
        .format = make_format(SULFUR_AUDIO_SAMPLE_F64, SULFUR_AUDIO_INTERLEAVED, 1U, mono),
        .planes = {samples},
        .frames = 3U,
    };
    for (size_t index = 0U; index < sizeof(types) / sizeof(types[0]); index++) {
        sulfur_audio_format stored = make_format(types[index], SULFUR_AUDIO_INTERLEAVED, 1U, mono);
        sulfur_audio_encoder *encoder = NULL;
        assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &stored, &encoder),
                         SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_SUCCESS);
        const void *data = NULL;
        size_t size = 0U;
        assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
        const unsigned char *bytes = data;
        assert_int_equal(size % 2U, 0U);
        assert_int_equal(read_u32(bytes + 4), size - 8U);
        assert_int_equal(read_u16(bytes + 20), expected_tags[index]);
        sulfur_audio_decoder *decoder = NULL;
        assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, data, size, &decoder), SULFUR_STATUS_SUCCESS);
        sulfur_audio_decoder_info info;
        assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
        assert_true(sulfur_audio_format_equal(&info.format, &stored));
        assert_int_equal(info.frame_count, 3U);
        double decoded[3] = {0};
        sulfur_audio_buffer_view destination = source;
        destination.planes[0] = decoded;
        size_t frames = 0U;
        assert_int_equal(sulfur_audio_decoder_read(decoder, &destination, &frames), SULFUR_STATUS_SUCCESS);
        assert_int_equal(frames, 3U);
        assert_memory_equal(decoded, samples, sizeof(samples));
        sulfur_audio_decoder_destroy(decoder);
        sulfur_audio_encoder_destroy(encoder);
    }
}

static void test_wav_channel_masks(void **state)
{
    (void)state;
    const sulfur_audio_channel positions[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
                                              SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,
                                              SULFUR_AUDIO_CHANNEL_UNPOSITIONED};
    sulfur_audio_format stored = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 4U, positions);
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &stored, &encoder), SULFUR_STATUS_SUCCESS);
    int16_t samples[4] = {1, 2, 3, 4};
    sulfur_audio_buffer_view source = {.format = stored, .planes = {samples}, .frames = 1U};
    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_SUCCESS);
    const void *data = NULL;
    size_t size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
    const unsigned char *bytes = data;
    assert_int_equal(read_u32(bytes + 16), 40U);
    assert_int_equal(read_u16(bytes + 20), 0xFFFEU);
    assert_int_equal(read_u16(bytes + 36), 22U);
    assert_int_equal(read_u16(bytes + 38), 16U);
    assert_int_equal(read_u32(bytes + 40), 0x0BU);
    assert_int_equal(read_u16(bytes + 44), 1U);
    assert_memory_equal(bytes + 60, "data", 4);
    assert_int_equal(read_u32(bytes + 64), 8U);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, data, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&info.format, &stored));
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);

    const sulfur_audio_channel mono[] = {SULFUR_AUDIO_CHANNEL_UNPOSITIONED};
    stored = make_format(SULFUR_AUDIO_SAMPLE_U8, SULFUR_AUDIO_INTERLEAVED, 1U, mono);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &stored, &encoder), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
    bytes = data;
    assert_int_equal(read_u16(bytes + 20), 0xFFFEU);
    assert_int_equal(read_u32(bytes + 40), 0U);
    assert_int_equal(read_u32(bytes + 64), 0U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, data, size, &decoder), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&info.format, &stored));
    assert_int_equal(info.frame_count, 0U);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);
}

static void test_wav_encoder_rejects(void **state)
{
    (void)state;
    sulfur_audio_encoder *encoder = (sulfur_audio_encoder *)1;
    sulfur_audio_format format = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_PLANAR, 2U, stereo);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder), SULFUR_STATUS_UNSUPPORTED);
    assert_null(encoder);
    format = make_format(SULFUR_AUDIO_SAMPLE_S24_32, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder), SULFUR_STATUS_UNSUPPORTED);
    const sulfur_audio_channel reversed[] = {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT, SULFUR_AUDIO_CHANNEL_FRONT_LEFT};
    format = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, reversed);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder), SULFUR_STATUS_UNSUPPORTED);
    const sulfur_audio_channel trailing[] = {SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_FRONT_LEFT};
    format = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, trailing);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder), SULFUR_STATUS_UNSUPPORTED);
    const sulfur_audio_channel wide[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE};
    format = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 1U, wide);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder), SULFUR_STATUS_UNSUPPORTED);
    format.channel_count = 0U;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    format = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    assert_int_equal(sulfur_audio_encoder_create(NULL, &format, &encoder), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), NULL, &encoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), &format, &encoder), SULFUR_STATUS_SUCCESS);
    int16_t samples[2] = {0};
    sulfur_audio_buffer_view source = {.format = format, .planes = {samples}, .frames = 1U};
    source.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_UNSUPPORTED);
    source.format.sample_rate = 48000U;
    source.planes[0] = NULL;
    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_encoder_write(NULL, &source), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_encoder_write(encoder, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    const void *data = NULL;
    size_t size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(NULL, &data, &size), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_encoder_finish(encoder, NULL, &size), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_encoder_destroy(encoder);
    sulfur_audio_encoder_destroy(NULL);
}

static void test_wav_decoder_parsing(void **state)
{
    (void)state;
    unsigned char bytes[128] = {0};
    size_t offset = put_header(bytes, 1U, 2U, 16U, 4U);
    memcpy(bytes + offset, "LIST", 4);
    put_u32(bytes + offset + 4, 3U);
    offset += 12U;
    memcpy(bytes + offset, "data", 4);
    put_u32(bytes + offset + 4, 0xFFFFFFFFU);
    offset += 8U;
    put_u16(bytes + offset, 0x4000U);
    put_u16(bytes + offset + 2, 0xC000U);
    size_t size = offset + 4U + 3U;
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.format.sample_rate, 44100U);
    assert_int_equal(info.format.channels[0], SULFUR_AUDIO_CHANNEL_FRONT_LEFT);
    assert_int_equal(info.format.channels[1], SULFUR_AUDIO_CHANNEL_FRONT_RIGHT);
    assert_int_equal(info.frame_count, 1U);
    float decoded[2] = {0};
    sulfur_audio_buffer_view destination = {.format = info.format, .planes = {decoded}, .frames = 1U};
    destination.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_decoder_read(decoder, &destination, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 1U);
    assert_float_equal(decoded[0], 0.5f, 0.0f);
    assert_float_equal(decoded[1], -0.5f, 0.0f);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_decoder_destroy(NULL);

    offset = put_header(bytes, 1U, 3U, 16U, 6U);
    memcpy(bytes + offset, "data", 4);
    put_u32(bytes + offset + 4, 0U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    for (uint32_t channel = 0U; channel < 3U; channel++) {
        assert_int_equal(info.format.channels[channel], SULFUR_AUDIO_CHANNEL_UNPOSITIONED);
    }
    sulfur_audio_decoder_destroy(decoder);

    decoder = (sulfur_audio_decoder *)1;
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, "OggS", 4U, &decoder), SULFUR_STATUS_UNSUPPORTED);
    assert_null(decoder);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 0U, bytes, offset + 8U, &decoder),
                     SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_decoder_open(NULL, 1U, bytes, offset + 8U, &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, NULL, 0U, &decoder), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    put_header(bytes, 2U, 2U, 4U, 2U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder), SULFUR_STATUS_UNSUPPORTED);
    put_header(bytes, 1U, 2U, 16U, 3U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    put_header(bytes, 1U, 0U, 16U, 0U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    put_header(bytes, 0xFFFEU, 2U, 16U, 4U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder), SULFUR_STATUS_UNSUPPORTED);
    put_header(bytes, 1U, 2U, 16U, 4U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, 36U, &decoder), SULFUR_STATUS_INVALID_ARGUMENT);
    put_u32(bytes + 16, 200U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes + 12, "data", 4);
    put_u32(bytes + 16, 0U);
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, bytes, offset + 8U, &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void encode(const sulfur_audio_format *format, const sulfur_audio_buffer_view *source,
                   sulfur_audio_encoder **encoder, const void **data, size_t *size)
{
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_wav_codec(), format, encoder), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_encoder_write(*encoder, source), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_encoder_finish(*encoder, data, size), SULFUR_STATUS_SUCCESS);
}

/* Decodes a file, measures its peak, normalizes it and re-encodes it without
 * an Audio context or backend. */
static void test_decode_analyze_reencode(void **state)
{
    (void)state;
    enum { FRAMES = 2500 };
    static int16_t original[FRAMES * 2];
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        original[frame * 2U] = (int16_t)((int)(frame % 200U) * 80 - 8000);
        original[frame * 2U + 1U] = (int16_t)(-original[frame * 2U] / 2);
    }
    sulfur_audio_format stored = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    sulfur_audio_buffer_view source = {.format = stored, .planes = {original}, .frames = FRAMES};
    sulfur_audio_encoder *encoder = NULL;
    const void *data = NULL;
    size_t size = 0U;
    encode(&stored, &source, &encoder, &data, &size);

    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, data, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_format analysis = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR, 2U, stereo);
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, &analysis, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource *empty = (sulfur_audio_resource *)1;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, NULL, &empty), SULFUR_STATUS_INVALID_RANGE);
    assert_null(empty);
    sulfur_audio_buffer_view samples;
    assert_int_equal(sulfur_audio_resource_get_view(resource, &samples), SULFUR_STATUS_SUCCESS);
    assert_int_equal(samples.frames, FRAMES);
    assert_true(sulfur_audio_format_equal(&samples.format, &analysis));

    float peak = 0.0f;
    for (uint32_t channel = 0U; channel < 2U; channel++) {
        const float *plane = samples.planes[channel];
        for (size_t frame = 0U; frame < FRAMES; frame++) {
            float magnitude = plane[frame] < 0.0f ? -plane[frame] : plane[frame];
            peak = magnitude > peak ? magnitude : peak;
        }
    }
    assert_float_equal(peak, 8000.0f / 32768.0f, 0.0f);
    static float left[FRAMES];
    static float right[FRAMES];
    const float *in_left = samples.planes[0];
    const float *in_right = samples.planes[1];
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        left[frame] = in_left[frame] / peak;
        right[frame] = in_right[frame] / peak;
    }
    sulfur_audio_buffer_view normalized = {.format = analysis, .planes = {left, right}, .frames = FRAMES};
    sulfur_audio_format output = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    sulfur_audio_encoder *reencoder = NULL;
    encode(&output, &normalized, &reencoder, &data, &size);

    sulfur_audio_decoder *check = NULL;
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, data, size, &check), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource *result = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(check, NULL, &result), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view final;
    assert_int_equal(sulfur_audio_resource_get_view(result, &final), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&final.format, &output));
    const float *interleaved = final.planes[0];
    assert_float_equal(interleaved[0], -1.0f, 0.0f);
    assert_float_equal(interleaved[1], 0.5f, 0.0f);
    assert_float_equal(interleaved[2 * 100], 0.0f, 0.0f);

    sulfur_audio_format other = output;
    other.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_decoder_seek(check, 0U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_create_resource(check, &other, &empty), SULFUR_STATUS_UNSUPPORTED);
    other.channel_count = 0U;
    assert_int_equal(sulfur_audio_decoder_create_resource(check, &other, &empty), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_create_resource(NULL, NULL, &empty), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_create_resource(check, NULL, NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_resource_destroy(result);
    sulfur_audio_decoder_destroy(check);
    sulfur_audio_encoder_destroy(reencoder);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_codec_list),
        cmocka_unit_test(test_wav_round_trip_converts),
        cmocka_unit_test(test_wav_sample_types),
        cmocka_unit_test(test_wav_channel_masks),
        cmocka_unit_test(test_wav_encoder_rejects),
        cmocka_unit_test(test_wav_decoder_parsing),
        cmocka_unit_test(test_decode_analyze_reencode),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
