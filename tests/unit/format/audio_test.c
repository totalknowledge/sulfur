#include <sulfur/format/audio.h>

#include <math.h>
#include <setjmp.h>
#include <stdlib.h>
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
    assert_int_equal(count, 7U);
    assert_ptr_equal(codecs[0], sulfur_audio_wav_codec());
    assert_ptr_equal(codecs[1], sulfur_audio_midi_codec());
    assert_ptr_equal(codecs[2], sulfur_audio_vorbis_codec());
    assert_ptr_equal(codecs[3], sulfur_audio_opus_codec());
    assert_ptr_equal(codecs[4], sulfur_audio_flac_codec());
    assert_ptr_equal(codecs[5], sulfur_audio_aac_codec());
    assert_ptr_equal(codecs[6], sulfur_audio_mp3_codec());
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

static void test_decoder_feeds_stream(void **state)
{
    (void)state;
    static const sulfur_audio_channel center[] = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER};
    int16_t original[10];
    for (size_t frame = 0U; frame < 10U; frame++) {
        original[frame] = (int16_t)((frame + 1U) * 1024U);
    }
    sulfur_audio_format stored = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 1U, center);
    sulfur_audio_buffer_view source = {.format = stored, .planes = {original}, .frames = 10U};
    sulfur_audio_encoder *encoder = NULL;
    const void *data = NULL;
    size_t size = 0U;
    encode(&stored, &source, &encoder, &data, &size);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(wav_only(), 1U, data, size, &decoder), SULFUR_STATUS_SUCCESS);

    sulfur_audio_format played = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED, 1U, center);
    sulfur_audio_source *stream = NULL;
    assert_int_equal(sulfur_audio_source_create_stream(&played, 4U, &stream), SULFUR_STATUS_SUCCESS);
    size_t fed = 99U;
    assert_int_equal(sulfur_audio_decoder_feed(NULL, stream, false, &fed), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(fed, 0U);
    assert_int_equal(sulfur_audio_decoder_feed(decoder, NULL, false, &fed), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_decoder_feed(decoder, stream, false, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_format other_rate = played;
    other_rate.sample_rate = 44100U;
    sulfur_audio_source *mismatched = NULL;
    assert_int_equal(sulfur_audio_source_create_stream(&other_rate, 4U, &mismatched), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_feed(decoder, mismatched, false, &fed), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_source_destroy(mismatched);

    float samples[16];
    sulfur_audio_buffer_view destination = {.format = played, .planes = {samples}, .frames = 4U};
    size_t read = 0U;
    size_t total = 0U;
    for (unsigned pass = 0U; pass < 3U; pass++) {
        assert_int_equal(sulfur_audio_decoder_feed(decoder, stream, false, &fed), SULFUR_STATUS_SUCCESS);
        assert_int_equal(fed, pass < 2U ? 4U : 2U);
        assert_int_equal(sulfur_audio_source_read(stream, &destination, &read), SULFUR_STATUS_SUCCESS);
        assert_int_equal(read, fed);
        assert_float_equal(samples[0], (float)(total + 1U) / 32.0f, 0.0f);
        total += read;
    }
    assert_int_equal(sulfur_audio_source_read(stream, &destination, &read), SULFUR_STATUS_SUCCESS);
    assert_int_equal(read, 0U);
    sulfur_audio_source_destroy(stream);

    assert_int_equal(sulfur_audio_source_create_stream(&played, 16U, &stream), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 7U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_feed(decoder, stream, true, &fed), SULFUR_STATUS_SUCCESS);
    assert_int_equal(fed, 16U);
    destination.frames = 16U;
    assert_int_equal(sulfur_audio_source_read(stream, &destination, &read), SULFUR_STATUS_SUCCESS);
    assert_int_equal(read, 16U);
    assert_float_equal(samples[0], 8.0f / 32.0f, 0.0f);
    assert_float_equal(samples[3], 1.0f / 32.0f, 0.0f);
    assert_float_equal(samples[13], 1.0f / 32.0f, 0.0f);
    sulfur_audio_source_destroy(stream);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);
}

static const unsigned char two_track_midi[] = {
    'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0x01, 0xE0,
    'M', 'T', 'r', 'k', 0, 0, 0, 11,
    0x00, 0xFF, 0x51, 0x03, 0x03, 0xD0, 0x90,
    0x00, 0xFF, 0x2F, 0x00,
    'M', 'T', 'r', 'k', 0, 0, 0, 25,
    0x00, 0xC0, 0x00,
    0x00, 0x90, 0x45, 0x64,
    0x00, 0x48, 0x50,
    0x83, 0x60, 0x45, 0x00,
    0x00, 0x48, 0x00,
    0x00, 0xF0, 0x01, 0xF7,
    0x00, 0xFF, 0x2F, 0x00,
};

static sulfur_audio_midi_event midi_event_at(const sulfur_audio_midi_sequence *sequence, size_t index)
{
    sulfur_audio_midi_event event;
    assert_int_equal(sulfur_audio_midi_sequence_get_event(sequence, index, &event), SULFUR_STATUS_SUCCESS);
    return event;
}

static void test_midi_sequence(void **state)
{
    (void)state;
    sulfur_audio_midi_sequence *sequence = NULL;
    assert_int_equal(sulfur_audio_midi_sequence_create(two_track_midi, sizeof(two_track_midi), &sequence),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_midi_info info;
    assert_int_equal(sulfur_audio_midi_sequence_get_info(sequence, &info), SULFUR_STATUS_SUCCESS);
    assert_int_equal(info.format, 1U);
    assert_int_equal(info.track_count, 2U);
    assert_int_equal(info.division, 480U);
    assert_int_equal(info.event_count, 9U);
    assert_int_equal(info.duration_ns, 250000000U);

    sulfur_audio_midi_event event = midi_event_at(sequence, 0U);
    assert_int_equal(event.kind, SULFUR_AUDIO_MIDI_EVENT_META);
    assert_int_equal(event.status, 0x51U);
    assert_int_equal(event.payload_size, 3U);
    assert_int_equal(event.track, 0U);
    event = midi_event_at(sequence, 2U);
    assert_int_equal(event.kind, SULFUR_AUDIO_MIDI_EVENT_CHANNEL);
    assert_int_equal(event.status, 0xC0U);
    assert_int_equal(event.track, 1U);
    event = midi_event_at(sequence, 4U);
    assert_int_equal(event.status, 0x90U);
    assert_int_equal(event.data1, 0x48U);
    assert_int_equal(event.data2, 0x50U);
    event = midi_event_at(sequence, 5U);
    assert_int_equal(event.tick, 480U);
    assert_int_equal(event.time_ns, 250000000U);
    assert_int_equal(event.status, 0x90U);
    assert_int_equal(event.data2, 0U);
    event = midi_event_at(sequence, 7U);
    assert_int_equal(event.kind, SULFUR_AUDIO_MIDI_EVENT_SYSTEM_EXCLUSIVE);
    assert_int_equal(event.payload_size, 1U);
    assert_int_equal(event.payload[0], 0xF7U);
    assert_int_equal(sulfur_audio_midi_sequence_get_event(sequence, 9U, &event), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_midi_sequence_get_event(NULL, 0U, &event), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_midi_sequence_get_event(sequence, 0U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_midi_sequence_get_info(NULL, &info), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_midi_sequence_destroy(sequence);
    sulfur_audio_midi_sequence_destroy(NULL);

    unsigned char smpte[sizeof(two_track_midi)];
    memcpy(smpte, two_track_midi, sizeof(smpte));
    smpte[12] = 0xE7U;
    smpte[13] = 40U;
    assert_int_equal(sulfur_audio_midi_sequence_create(smpte, sizeof(smpte), &sequence), SULFUR_STATUS_SUCCESS);
    assert_int_equal(midi_event_at(sequence, 5U).time_ns, 480000000U);
    sulfur_audio_midi_sequence_destroy(sequence);
}

static void expect_midi_rejected(const unsigned char *bytes, size_t size, sulfur_status expected)
{
    sulfur_audio_midi_sequence *sequence = (sulfur_audio_midi_sequence *)1;
    assert_int_equal(sulfur_audio_midi_sequence_create(bytes, size, &sequence), expected);
    assert_null(sequence);
}

static void test_midi_rejects(void **state)
{
    (void)state;
    unsigned char bytes[sizeof(two_track_midi)];
    expect_midi_rejected(two_track_midi, 10U, SULFUR_STATUS_INVALID_ARGUMENT);
    expect_midi_rejected(two_track_midi, sizeof(two_track_midi) - 1U, SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[0] = 'X';
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[9] = 3U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[9] = 0U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[12] = 0U;
    bytes[13] = 0U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[12] = 0xE6U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[42] = 0x45U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[42] = 0xF1U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_UNSUPPORTED);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[41] = 0xFFU;
    bytes[42] = 0xFFU;
    bytes[43] = 0xFFU;
    bytes[44] = 0xFFU;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    memcpy(bytes, two_track_midi, sizeof(bytes));
    bytes[sizeof(bytes) - 3U] = 0x01U;
    expect_midi_rejected(bytes, sizeof(bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_midi_sequence *sequence = NULL;
    assert_int_equal(sulfur_audio_midi_sequence_create(NULL, 4U, &sequence), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_midi_sequence_create(two_track_midi, sizeof(two_track_midi), NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_midi_decoding(void **state)
{
    (void)state;
    size_t codec_count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&codec_count);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, two_track_midi, sizeof(two_track_midi), &decoder),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(info.codec, sulfur_audio_midi_codec());
    assert_int_equal(info.format.sample_rate, 48000U);
    assert_int_equal(info.format.channel_count, 2U);
    assert_int_equal(info.frame_count, 60000U);

    static float samples[2 * 60000];
    sulfur_audio_buffer_view view = {
        .format = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED, 2U, stereo),
        .planes = {samples}, .frames = 60000U};
    size_t frames = 0U;
    assert_int_equal(sulfur_audio_decoder_read(decoder, &view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 60000U);
    float loudest = 0.0f;
    for (size_t index = 2U * 1000U; index < 2U * 12000U; index++) {
        loudest = samples[index] > loudest ? samples[index] : loudest;
    }
    assert_true(loudest > 0.05f);
    for (size_t index = 2U * 40000U; index < 2U * 60000U; index++) {
        assert_float_equal(samples[index], 0.0f, 0.0f);
    }
    assert_int_equal(sulfur_audio_decoder_read(decoder, &view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 0U);

    float again[2 * 2000];
    sulfur_audio_buffer_view again_view = view;
    again_view.planes[0] = again;
    again_view.frames = 2000U;
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 6000U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_read(decoder, &again_view, &frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(frames, 2000U);
    for (size_t index = 0U; index < 2U * 2000U; index++) {
        assert_float_equal(again[index], samples[2U * 6000U + index], 1e-3);
    }
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 60001U), SULFUR_STATUS_INVALID_RANGE);

    assert_int_equal(sulfur_audio_decoder_seek(decoder, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, NULL, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view stored;
    assert_int_equal(sulfur_audio_resource_get_view(resource, &stored), SULFUR_STATUS_SUCCESS);
    assert_int_equal(stored.frames, 60000U);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_decoder_destroy(decoder);

    unsigned char broken[sizeof(two_track_midi)];
    memcpy(broken, two_track_midi, sizeof(broken));
    broken[9] = 3U;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, broken, sizeof(broken), &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

typedef struct round_trip {
    const sulfur_audio_codec *codec;
    uint32_t sample_rate;
    uint32_t channel_count;
    const sulfur_audio_channel *channels;
    sulfur_audio_encoder_options options;
    size_t frames;
    uint32_t decoded_rate;
    size_t length_tolerance;
    double tone_ratio;
    double level_tolerance;
    double seek_correlation;
} round_trip;

static double tone_ratio(const float *samples, size_t count, double frequency, double rate, double *rms)
{
    double real = 0.0;
    double imaginary = 0.0;
    double energy = 0.0;
    for (size_t index = 0U; index < count; index++) {
        double phase = 2.0 * 3.14159265358979323846 * frequency * (double)index / rate;
        real += samples[index] * cos(phase);
        imaginary += samples[index] * sin(phase);
        energy += (double)samples[index] * samples[index];
    }
    *rms = sqrt(energy / (double)count);
    return energy == 0.0 ? 0.0 : 2.0 * (real * real + imaginary * imaginary) / ((double)count * energy);
}

static double channel_frequency(const round_trip *trip, uint32_t channel)
{
    return trip->channels[channel] == SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY ? 70.0 : 440.0 + 220.0 * channel;
}

static double channel_level(uint32_t channel)
{
    return 0.5 / (1.0 + 0.25 * channel);
}

static void check_round_trip(const round_trip *trip, const void **encoded, size_t *encoded_size)
{
    sulfur_audio_format input = {
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = trip->sample_rate,
        .channel_count = trip->channel_count,
    };
    memcpy(input.channels, trip->channels, trip->channel_count * sizeof(trip->channels[0]));
    float *samples = malloc(trip->frames * trip->channel_count * sizeof(float));
    assert_non_null(samples);
    for (size_t frame = 0U; frame < trip->frames; frame++) {
        for (uint32_t channel = 0U; channel < trip->channel_count; channel++) {
            double phase = 2.0 * 3.14159265358979323846 * channel_frequency(trip, channel) * (double)frame / trip->sample_rate;
            samples[frame * trip->channel_count + channel] = (float)(channel_level(channel) * sqrt(2.0) * sin(phase));
        }
    }
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create_with_options(trip->codec, &input, &trip->options, &encoder),
                     SULFUR_STATUS_SUCCESS);
    for (size_t done = 0U; done < trip->frames;) {
        size_t count = trip->frames - done < 1000U ? trip->frames - done : 1000U;
        sulfur_audio_buffer_view part = {
            .format = input,
            .planes = {samples + done * trip->channel_count},
            .frames = count,
        };
        assert_int_equal(sulfur_audio_encoder_write(encoder, &part), SULFUR_STATUS_SUCCESS);
        done += count;
    }
    free(samples);
    const void *data = NULL;
    size_t size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
    unsigned char *copy = malloc(size);
    assert_non_null(copy);
    memcpy(copy, data, size);
    sulfur_audio_encoder_destroy(encoder);

    size_t codec_count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&codec_count);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, copy, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    assert_int_equal(sulfur_audio_decoder_get_info(decoder, &info), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(info.codec, trip->codec);
    assert_int_equal(info.format.sample_rate, trip->decoded_rate);
    assert_int_equal(info.format.channel_count, trip->channel_count);
    assert_memory_equal(info.format.channels, trip->channels, trip->channel_count * sizeof(trip->channels[0]));
    size_t expected = (size_t)((uint64_t)trip->frames * trip->decoded_rate / trip->sample_rate);
    if (info.frame_count != SULFUR_AUDIO_UNKNOWN_FRAME_COUNT) {
        assert_true(info.frame_count + trip->length_tolerance >= expected);
        assert_true(info.frame_count <= expected + trip->length_tolerance);
    }

    sulfur_audio_format analysis = info.format;
    analysis.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    analysis.layout = SULFUR_AUDIO_PLANAR;
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, &analysis, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view decoded;
    assert_int_equal(sulfur_audio_resource_get_view(resource, &decoded), SULFUR_STATUS_SUCCESS);
    assert_true(decoded.frames + trip->length_tolerance >= expected);
    assert_true(decoded.frames <= expected + trip->length_tolerance);
    size_t start = decoded.frames / 4U;
    size_t span = decoded.frames / 2U;
    for (uint32_t channel = 0U; channel < trip->channel_count; channel++) {
        double rms = 0.0;
        double ratio = tone_ratio((const float *)decoded.planes[channel] + start, span, channel_frequency(trip, channel),
                                  trip->decoded_rate, &rms);
        assert_true(ratio >= trip->tone_ratio);
        if (trip->channels[channel] != SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY) {
            assert_true(fabs(rms - channel_level(channel)) <= trip->level_tolerance * channel_level(channel));
        }
    }

    size_t middle = decoded.frames / 2U;
    assert_int_equal(sulfur_audio_decoder_seek(decoder, middle), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer *chunk = NULL;
    assert_int_equal(sulfur_audio_buffer_create(&analysis, 2048U, &chunk), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view chunk_view;
    assert_int_equal(sulfur_audio_buffer_get_view(chunk, &chunk_view), SULFUR_STATUS_SUCCESS);
    size_t read = 0U;
    assert_int_equal(sulfur_audio_decoder_read(decoder, &chunk_view, &read), SULFUR_STATUS_SUCCESS);
    assert_int_equal(read, 2048U);

    for (uint32_t channel = 0U; channel < trip->channel_count; channel++) {
        const float *sought = chunk_view.planes[channel];
        const float *whole = (const float *)decoded.planes[channel] + middle;
        if (trip->seek_correlation > 0.0) {
            double product = 0.0;
            double sought_energy = 0.0;
            double whole_energy = 0.0;
            for (size_t frame = 0U; frame < read; frame++) {
                product += (double)sought[frame] * whole[frame];
                sought_energy += (double)sought[frame] * sought[frame];
                whole_energy += (double)whole[frame] * whole[frame];
            }
            assert_true(product >= trip->seek_correlation * sqrt(sought_energy * whole_energy));
            continue;
        }
        for (size_t frame = 0U; frame < read; frame++) {
            assert_float_equal(sought[frame], whole[frame], 2e-3f);
        }
    }
    sulfur_audio_buffer_destroy(chunk);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_decoder_destroy(decoder);
    if (encoded != NULL) {
        *encoded = copy;
        *encoded_size = size;
    } else {
        free(copy);
    }
}

static void test_vorbis_round_trip(void **state)
{
    (void)state;
    static const sulfur_audio_channel surround[] = {
        SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_CENTER, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        SULFUR_AUDIO_CHANNEL_BACK_LEFT,  SULFUR_AUDIO_CHANNEL_BACK_RIGHT,   SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY,
    };
    round_trip trip = {
        .codec = sulfur_audio_vorbis_codec(),
        .sample_rate = 44100U,
        .channel_count = 2U,
        .channels = stereo,
        .frames = 44100U,
        .decoded_rate = 44100U,
        .tone_ratio = 0.97,
        .level_tolerance = 0.05,
    };
    check_round_trip(&trip, NULL, NULL);
    trip.channel_count = 6U;
    trip.channels = surround;
    trip.sample_rate = 48000U;
    trip.decoded_rate = 48000U;
    trip.frames = 30000U;
    trip.options.bitrate = 256000U;
    check_round_trip(&trip, NULL, NULL);

    static const sulfur_audio_channel unordered[] = {SULFUR_AUDIO_CHANNEL_FRONT_RIGHT, SULFUR_AUDIO_CHANNEL_FRONT_LEFT};
    sulfur_audio_format reversed = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, unordered);
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_vorbis_codec(), &reversed, &encoder),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_encoder_destroy(encoder);
    static const sulfur_audio_channel doubled[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_BACK_CENTER};
    sulfur_audio_format invalid = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, doubled);
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_vorbis_codec(), &invalid, &encoder),
                     SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_encoder_options options = {.quality = 2.0f};
    assert_int_equal(sulfur_audio_encoder_create_with_options(sulfur_audio_vorbis_codec(), &reversed, &options,
                                                              &encoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    const unsigned char truncated[] = "OggS\0\2\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\0\1\x1e\x01vorbis";
    sulfur_audio_decoder *decoder = NULL;
    const sulfur_audio_codec *vorbis[] = {sulfur_audio_vorbis_codec()};
    assert_int_equal(sulfur_audio_decoder_open(vorbis, 1U, truncated, sizeof(truncated) - 1U, &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_opus_round_trip(void **state)
{
    (void)state;
    static const sulfur_audio_channel quad[] = {
        SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
        SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        SULFUR_AUDIO_CHANNEL_BACK_LEFT,
        SULFUR_AUDIO_CHANNEL_BACK_RIGHT,
    };
    static const sulfur_audio_channel loose[] = {
        SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_UNPOSITIONED,
        SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_UNPOSITIONED,
        SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_UNPOSITIONED, SULFUR_AUDIO_CHANNEL_UNPOSITIONED,
    };
    round_trip trip = {
        .codec = sulfur_audio_opus_codec(),
        .sample_rate = 48000U,
        .channel_count = 2U,
        .channels = stereo,
        .frames = 48000U,
        .decoded_rate = 48000U,
        .tone_ratio = 0.95,
        .level_tolerance = 0.08,
        .seek_correlation = 0.995,
    };
    check_round_trip(&trip, NULL, NULL);
    trip.sample_rate = 44100U;
    trip.frames = 44100U;
    trip.length_tolerance = 2U;
    trip.channel_count = 4U;
    trip.channels = quad;
    trip.options.quality = 0.9f;
    check_round_trip(&trip, NULL, NULL);
    sulfur_audio_format unpositioned = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED, 9U, loose);
    sulfur_audio_encoder *rejected = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_opus_codec(), &unpositioned, &rejected),
                     SULFUR_STATUS_UNSUPPORTED);
    static const sulfur_audio_channel odd[] = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_TOP_CENTER};
    sulfur_audio_format invalid = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, odd);
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_opus_codec(), &invalid, &encoder),
                     SULFUR_STATUS_UNSUPPORTED);
}

static void flac_exact(sulfur_audio_sample_type sample_type, uint32_t channel_count,
                       const sulfur_audio_channel *channels, size_t frames)
{
    sulfur_audio_format format = make_format(sample_type, SULFUR_AUDIO_INTERLEAVED, channel_count, channels);
    size_t frame_size = 0U;
    sulfur_audio_format_frame_size(&format, &frame_size);
    unsigned char *original = malloc(frames * frame_size);
    assert_non_null(original);
    size_t sample_size = frame_size / channel_count;
    uint32_t seed = 12345U;
    for (size_t frame = 0U; frame < frames; frame++) {
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            seed = seed * 1103515245U + 12345U;
            double value = 0.6 * sin((double)frame * (0.01 + 0.003 * channel)) + 0.01 * (double)(seed >> 16U) / 65536.0;
            int32_t scaled = (int32_t)(value * 2147483647.0);
            unsigned char *sample = original + frame * frame_size + channel * sample_size;
            if (sample_type == SULFUR_AUDIO_SAMPLE_U8) {
                sample[0] = (unsigned char)((scaled >> 24) + 128);
            } else {
                for (size_t byte = 0U; byte < sample_size; byte++) {
                    sample[byte] = (unsigned char)((uint32_t)scaled >> (8U * (4U - sample_size + byte)));
                }
            }
        }
    }
    sulfur_audio_buffer_view source = {.format = format, .planes = {original}, .frames = frames};
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_flac_codec(), &format, &encoder), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_SUCCESS);
    const void *data = NULL;
    size_t size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
    assert_true(size < frames * frame_size);
    size_t codec_count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&codec_count);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, data, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    sulfur_audio_decoder_get_info(decoder, &info);
    assert_ptr_equal(info.codec, sulfur_audio_flac_codec());
    assert_int_equal(info.frame_count, frames);
    assert_memory_equal(info.format.channels, channels, channel_count * sizeof(channels[0]));
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, &format, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view decoded;
    sulfur_audio_resource_get_view(resource, &decoded);
    assert_int_equal(decoded.frames, frames);
    assert_memory_equal(decoded.planes[0], original, frames * frame_size);

    assert_int_equal(sulfur_audio_decoder_seek(decoder, frames / 3U), SULFUR_STATUS_SUCCESS);
    unsigned char *chunk = malloc(500U * frame_size);
    assert_non_null(chunk);
    sulfur_audio_buffer_view chunk_view = {.format = format, .planes = {chunk}, .frames = 500U};
    size_t read = 0U;
    assert_int_equal(sulfur_audio_decoder_read(decoder, &chunk_view, &read), SULFUR_STATUS_SUCCESS);
    assert_int_equal(read, 500U);
    assert_memory_equal(chunk, original + frames / 3U * frame_size, 500U * frame_size);
    assert_int_equal(sulfur_audio_decoder_seek(decoder, frames), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_read(decoder, &chunk_view, &read), SULFUR_STATUS_SUCCESS);
    assert_int_equal(read, 0U);
    assert_int_equal(sulfur_audio_decoder_seek(decoder, frames + 1U), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 7U), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_decoder_read(decoder, &chunk_view, &read), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(chunk, original + 7U * frame_size, 500U * frame_size);
    free(chunk);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);
    free(original);
}

static void test_flac_lossless(void **state)
{
    (void)state;
    static const sulfur_audio_channel mono[] = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER};
    static const sulfur_audio_channel surround[] = {
        SULFUR_AUDIO_CHANNEL_FRONT_LEFT,    SULFUR_AUDIO_CHANNEL_FRONT_RIGHT, SULFUR_AUDIO_CHANNEL_FRONT_CENTER,
        SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY, SULFUR_AUDIO_CHANNEL_BACK_LEFT,   SULFUR_AUDIO_CHANNEL_BACK_RIGHT,
    };
    static const sulfur_audio_channel heights[] = {
        SULFUR_AUDIO_CHANNEL_FRONT_LEFT,
        SULFUR_AUDIO_CHANNEL_FRONT_RIGHT,
        SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT,
        SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT,
    };
    flac_exact(SULFUR_AUDIO_SAMPLE_S16, 2U, stereo, 20000U);
    flac_exact(SULFUR_AUDIO_SAMPLE_S24, 6U, surround, 9000U);
    flac_exact(SULFUR_AUDIO_SAMPLE_U8, 1U, mono, 5000U);
    flac_exact(SULFUR_AUDIO_SAMPLE_S32, 4U, heights, 7000U);

    static const sulfur_audio_channel reversed[] = {SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_LEFT};
    sulfur_audio_format unordered = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, reversed);
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_flac_codec(), &unordered, &encoder),
                     SULFUR_STATUS_UNSUPPORTED);

    round_trip trip = {
        .codec = sulfur_audio_flac_codec(),
        .sample_rate = 96000U,
        .channel_count = 2U,
        .channels = stereo,
        .frames = 40000U,
        .decoded_rate = 96000U,
        .tone_ratio = 0.999,
        .level_tolerance = 0.001,
        .options = {.quality = 1.0f},
    };
    check_round_trip(&trip, NULL, NULL);

    const unsigned char broken[] = {'f', 'L', 'a', 'C', 0x80, 0x00, 0x00, 0x05, 1, 2, 3, 4, 5};
    sulfur_audio_decoder *decoder = NULL;
    const sulfur_audio_codec *flac[] = {sulfur_audio_flac_codec()};
    assert_int_equal(sulfur_audio_decoder_open(flac, 1U, broken, sizeof(broken), &decoder),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

typedef struct byte_builder {
    unsigned char *bytes;
    size_t size;
} byte_builder;

static void append_bytes(byte_builder *builder, const void *bytes, size_t size)
{
    builder->bytes = realloc(builder->bytes, builder->size + size);
    assert_non_null(builder->bytes);
    memcpy(builder->bytes + builder->size, bytes, size);
    builder->size += size;
}

static void append_u32(byte_builder *builder, uint32_t value)
{
    unsigned char bytes[4] = {(unsigned char)(value >> 24U), (unsigned char)(value >> 16U),
                              (unsigned char)(value >> 8U), (unsigned char)value};
    append_bytes(builder, bytes, sizeof(bytes));
}

static void append_zeros(byte_builder *builder, size_t count)
{
    for (size_t index = 0U; index < count; index++) {
        append_bytes(builder, "", 1U);
    }
}

static size_t box_begin(byte_builder *builder, const char *type)
{
    size_t start = builder->size;
    append_u32(builder, 0U);
    append_bytes(builder, type, 4U);
    return start;
}

static void box_end(byte_builder *builder, size_t start)
{
    uint32_t size = (uint32_t)(builder->size - start);
    unsigned char *at = builder->bytes + start;
    at[0] = (unsigned char)(size >> 24U);
    at[1] = (unsigned char)(size >> 16U);
    at[2] = (unsigned char)(size >> 8U);
    at[3] = (unsigned char)size;
}

static unsigned char *adts_to_mp4(const unsigned char *adts, size_t adts_size, uint64_t priming, uint64_t duration,
                                  size_t *mp4_size)
{
    byte_builder frames = {0};
    uint32_t sizes[512];
    uint32_t count = 0U;
    for (size_t offset = 0U; offset + 7U <= adts_size; count++) {
        assert_true(count < 512U);
        size_t frame = (size_t)(adts[offset + 3U] & 3U) << 11U | (size_t)adts[offset + 4U] << 3U |
                       (size_t)(adts[offset + 5U] >> 5U);
        size_t header = (adts[offset + 1U] & 1U) != 0U ? 7U : 9U;
        append_bytes(&frames, adts + offset + header, frame - header);
        sizes[count] = (uint32_t)(frame - header);
        offset += frame;
    }
    byte_builder file = {0};
    size_t box = box_begin(&file, "ftyp");
    append_bytes(&file, "M4A \0\0\0\0isom", 12U);
    box_end(&file, box);
    box = box_begin(&file, "mdat");
    uint32_t data_offset = (uint32_t)file.size;
    append_bytes(&file, frames.bytes, frames.size);
    box_end(&file, box);
    free(frames.bytes);
    size_t moov = box_begin(&file, "moov");
    box = box_begin(&file, "mvhd");
    append_zeros(&file, 12U);
    append_u32(&file, 1000U);
    append_u32(&file, (uint32_t)(duration * 1000U / 44100U));
    append_zeros(&file, 80U);
    box_end(&file, box);
    size_t trak = box_begin(&file, "trak");
    size_t edts = box_begin(&file, "edts");
    box = box_begin(&file, "elst");
    append_zeros(&file, 4U);
    append_u32(&file, 1U);
    append_u32(&file, (uint32_t)(duration * 1000U / 44100U));
    append_u32(&file, (uint32_t)priming);
    append_u32(&file, 0x00010000U);
    box_end(&file, box);
    box_end(&file, edts);
    size_t mdia = box_begin(&file, "mdia");
    box = box_begin(&file, "mdhd");
    append_zeros(&file, 12U);
    append_u32(&file, 44100U);
    append_u32(&file, count * 1024U);
    append_zeros(&file, 4U);
    box_end(&file, box);
    box = box_begin(&file, "hdlr");
    append_zeros(&file, 8U);
    append_bytes(&file, "soun", 4U);
    append_zeros(&file, 13U);
    box_end(&file, box);
    size_t minf = box_begin(&file, "minf");
    size_t stbl = box_begin(&file, "stbl");
    size_t stsd = box_begin(&file, "stsd");
    append_zeros(&file, 4U);
    append_u32(&file, 1U);
    size_t entry = box_begin(&file, "mp4a");
    static const unsigned char audio_entry[28] = {0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0,
                                                  0, 2, 0, 16, 0, 0, 0, 0, 0xAC, 0x44, 0, 0};
    append_bytes(&file, audio_entry, sizeof(audio_entry));
    box = box_begin(&file, "esds");
    static const unsigned char descriptor[] = {0,    0,    0,    0,    0x03, 25,   0,    1,    0,    0x04, 17,
                                               0x40, 0x15, 0,    0,    0,    0,    0,    0,    0,    0,    0,
                                               0,    0,    0x05, 2,    0x12, 0x10, 0x06, 1,    0x02};
    append_bytes(&file, descriptor, sizeof(descriptor));
    box_end(&file, box);
    box_end(&file, entry);
    box_end(&file, stsd);
    box = box_begin(&file, "stts");
    append_zeros(&file, 4U);
    append_u32(&file, 1U);
    append_u32(&file, count);
    append_u32(&file, 1024U);
    box_end(&file, box);
    box = box_begin(&file, "stsc");
    append_zeros(&file, 4U);
    append_u32(&file, 1U);
    append_u32(&file, 1U);
    append_u32(&file, count);
    append_u32(&file, 1U);
    box_end(&file, box);
    box = box_begin(&file, "stsz");
    append_zeros(&file, 8U);
    append_u32(&file, count);
    for (uint32_t index = 0U; index < count; index++) {
        append_u32(&file, sizes[index]);
    }
    box_end(&file, box);
    box = box_begin(&file, "stco");
    append_zeros(&file, 4U);
    append_u32(&file, 1U);
    append_u32(&file, data_offset);
    box_end(&file, box);
    box_end(&file, stbl);
    box_end(&file, minf);
    box_end(&file, mdia);
    box_end(&file, trak);
    box_end(&file, moov);
    *mp4_size = file.size;
    return file.bytes;
}

static void test_aac_round_trip(void **state)
{
    (void)state;
    static const sulfur_audio_channel mono[] = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER};
    round_trip trip = {
        .codec = sulfur_audio_aac_codec(),
        .sample_rate = 44100U,
        .channel_count = 2U,
        .channels = stereo,
        .frames = 44100U,
        .decoded_rate = 44100U,
        .length_tolerance = 2100U,
        .tone_ratio = 0.95,
        .level_tolerance = 0.08,
    };
    const void *encoded = NULL;
    size_t encoded_size = 0U;
    check_round_trip(&trip, &encoded, &encoded_size);
    trip.channel_count = 1U;
    trip.channels = mono;
    trip.sample_rate = 48000U;
    trip.decoded_rate = 48000U;
    trip.frames = 30000U;
    trip.options.quality = 0.8f;
    check_round_trip(&trip, NULL, NULL);

    size_t codec_count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&codec_count);
    sulfur_audio_decoder *adts = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, encoded, encoded_size, &adts),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource *adts_resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(adts, NULL, &adts_resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view adts_view;
    sulfur_audio_resource_get_view(adts_resource, &adts_view);

    size_t mp4_size = 0U;
    unsigned char *mp4 = adts_to_mp4(encoded, encoded_size, 1024U, 44100U, &mp4_size);
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, mp4, mp4_size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_decoder_info info;
    sulfur_audio_decoder_get_info(decoder, &info);
    assert_ptr_equal(info.codec, sulfur_audio_aac_codec());
    assert_int_equal(info.format.sample_rate, 44100U);
    assert_int_equal(info.format.channel_count, 2U);
    assert_int_equal(info.frame_count, 44100U);
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, &adts_view.format, &resource),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view;
    sulfur_audio_resource_get_view(resource, &view);
    assert_int_equal(view.frames, 44100U);
    for (uint32_t channel = 0U; channel < 2U; channel++) {
        const float *trimmed = view.planes[channel];
        const float *whole = (const float *)adts_view.planes[channel] + 1024U;
        for (size_t frame = 0U; frame < view.frames; frame++) {
            assert_float_equal(trimmed[frame], whole[frame], 1e-6f);
        }
    }
    assert_int_equal(sulfur_audio_decoder_seek(decoder, 44101U), SULFUR_STATUS_INVALID_RANGE);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_resource_destroy(adts_resource);
    sulfur_audio_decoder_destroy(adts);
    free(mp4);

    sulfur_audio_format surround = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    surround.sample_rate = 44000U;
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create(sulfur_audio_aac_codec(), &surround, &encoder),
                     SULFUR_STATUS_UNSUPPORTED);
    unsigned char *truncated = malloc(encoded_size);
    assert_non_null(truncated);
    memcpy(truncated, encoded, encoded_size);
    truncated[4] = 0xFFU;
    sulfur_audio_decoder *broken = NULL;
    const sulfur_audio_codec *aac[] = {sulfur_audio_aac_codec()};
    assert_int_equal(sulfur_audio_decoder_open(aac, 1U, truncated, 9U, &broken), SULFUR_STATUS_UNSUPPORTED);
    free(truncated);
    free((void *)encoded);
}

static void test_aac_transients(void **state)
{
    (void)state;
    enum { RATE = 44100, FRAMES = 44100, SEARCH = 4096 };
    sulfur_audio_format format = make_format(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    format.sample_rate = RATE;
    float *samples = malloc(FRAMES * 2U * sizeof(float));
    assert_non_null(samples);
    uint32_t noise = 12345U;
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        size_t since = frame % 5000U;
        double burst = since < 600U ? exp(-(double)since / 80.0) : 0.0;
        noise = noise * 1664525U + 1013904223U;
        double click = burst * ((double)(noise >> 8U) / 8388608.0 - 1.0);
        double tone = 0.2 * sin(2.0 * 3.14159265358979323846 * 330.0 * (double)frame / RATE);
        samples[frame * 2U] = (float)(0.6 * click + tone);
        samples[frame * 2U + 1U] = (float)(0.4 * click - tone);
    }
    sulfur_audio_encoder_options options = {.bitrate = 192000U};
    sulfur_audio_encoder *encoder = NULL;
    assert_int_equal(sulfur_audio_encoder_create_with_options(sulfur_audio_aac_codec(), &format, &options, &encoder),
                     SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view source = {.format = format, .planes = {samples}, .frames = FRAMES};
    assert_int_equal(sulfur_audio_encoder_write(encoder, &source), SULFUR_STATUS_SUCCESS);
    const void *data = NULL;
    size_t size = 0U;
    assert_int_equal(sulfur_audio_encoder_finish(encoder, &data, &size), SULFUR_STATUS_SUCCESS);
    const sulfur_audio_codec *aac[] = {sulfur_audio_aac_codec()};
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(aac, 1U, data, size, &decoder), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_decoder_create_resource(decoder, &format, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view decoded;
    sulfur_audio_resource_get_view(resource, &decoded);
    const float *output = decoded.planes[0];
    assert_true(decoded.frames >= FRAMES);
    size_t best_lag = 0U;
    double best = -1.0;
    for (size_t lag = 0U; lag < SEARCH; lag++) {
        double product = 0.0;
        for (size_t frame = 10000U; frame < 20000U; frame++) {
            product += (double)samples[frame * 2U] * output[(frame + lag) * 2U];
        }
        if (product > best) {
            best = product;
            best_lag = lag;
        }
    }
    double signal = 0.0;
    double error = 0.0;
    for (size_t frame = 0U; frame + best_lag < decoded.frames && frame < FRAMES; frame++) {
        for (size_t channel = 0U; channel < 2U; channel++) {
            double expected = samples[frame * 2U + channel];
            double difference = output[(frame + best_lag) * 2U + channel] - expected;
            signal += expected * expected;
            error += difference * difference;
        }
    }
    assert_true(10.0 * log10(signal / error) >= 15.0);
    sulfur_audio_resource_destroy(resource);
    sulfur_audio_decoder_destroy(decoder);
    sulfur_audio_encoder_destroy(encoder);
    free(samples);
}

static void test_mp3_silent_frames(void **state)
{
    (void)state;
    enum { FRAMES = 20, FRAME_BYTES = 417, TAG_BYTES = 30 };
    static unsigned char file[TAG_BYTES + FRAMES * FRAME_BYTES];
    memset(file, 0, sizeof(file));
    memcpy(file, "ID3\x04\x00\x00\x00\x00\x00\x14", 10);
    for (size_t frame = 0U; frame < FRAMES; frame++) {
        unsigned char *header = file + TAG_BYTES + frame * FRAME_BYTES;
        header[0] = 0xFFU;
        header[1] = 0xFBU;
        header[2] = 0x90U;
        header[3] = 0xC0U;
    }
    size_t codec_count = 0U;
    const sulfur_audio_codec *const *codecs = sulfur_format_audio_codecs(&codec_count);
    for (size_t offset = 0U; offset <= TAG_BYTES; offset += TAG_BYTES) {
        sulfur_audio_decoder *decoder = NULL;
        assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, file + offset, sizeof(file) - offset, &decoder),
                         SULFUR_STATUS_SUCCESS);
        sulfur_audio_decoder_info info;
        sulfur_audio_decoder_get_info(decoder, &info);
        assert_ptr_equal(info.codec, sulfur_audio_mp3_codec());
        assert_int_equal(info.format.sample_rate, 44100U);
        assert_int_equal(info.format.channel_count, 1U);
        assert_int_equal(info.format.channels[0], SULFUR_AUDIO_CHANNEL_FRONT_CENTER);
        assert_int_equal(info.frame_count, FRAMES * 1152U);
        sulfur_audio_resource *resource = NULL;
        assert_int_equal(sulfur_audio_decoder_create_resource(decoder, NULL, &resource), SULFUR_STATUS_SUCCESS);
        sulfur_audio_buffer_view decoded;
        sulfur_audio_resource_get_view(resource, &decoded);
        assert_int_equal(decoded.frames, FRAMES * 1152U);
        const float *samples = decoded.planes[0];
        for (size_t index = 0U; index < decoded.frames; index++) {
            assert_float_equal(samples[index], 0.0f, 0.0f);
        }
        assert_int_equal(sulfur_audio_decoder_seek(decoder, 5000U), SULFUR_STATUS_SUCCESS);
        float chunk[3000];
        sulfur_audio_buffer_view view = {.format = info.format, .planes = {chunk}, .frames = 3000U};
        size_t read = 0U;
        assert_int_equal(sulfur_audio_decoder_read(decoder, &view, &read), SULFUR_STATUS_SUCCESS);
        assert_int_equal(read, 3000U);
        assert_int_equal(sulfur_audio_decoder_seek(decoder, FRAMES * 1152U + 1U), SULFUR_STATUS_INVALID_RANGE);
        sulfur_audio_resource_destroy(resource);
        sulfur_audio_decoder_destroy(decoder);
    }
    sulfur_audio_encoder *encoder = NULL;
    sulfur_audio_format format = make_format(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED, 2U, stereo);
    if (sulfur_audio_encoder_create(sulfur_audio_mp3_codec(), &format, &encoder) == SULFUR_STATUS_SUCCESS) {
        sulfur_audio_encoder_destroy(encoder);
    }
    const unsigned char noise[] = {0xFF, 0xFB, 0x90, 0xC0, 1, 2, 3};
    sulfur_audio_decoder *decoder = NULL;
    assert_int_equal(sulfur_audio_decoder_open(codecs, codec_count, noise, sizeof(noise), &decoder),
                     SULFUR_STATUS_UNSUPPORTED);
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
        cmocka_unit_test(test_decoder_feeds_stream),
        cmocka_unit_test(test_midi_sequence),
        cmocka_unit_test(test_midi_rejects),
        cmocka_unit_test(test_midi_decoding),
        cmocka_unit_test(test_vorbis_round_trip),
        cmocka_unit_test(test_opus_round_trip),
        cmocka_unit_test(test_flac_lossless),
        cmocka_unit_test(test_aac_round_trip),
        cmocka_unit_test(test_aac_transients),
        cmocka_unit_test(test_mp3_silent_frames),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
