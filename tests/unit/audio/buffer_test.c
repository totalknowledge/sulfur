#include <sulfur/audio.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <cmocka.h>

static sulfur_audio_format stereo(sulfur_audio_sample_type sample_type, sulfur_audio_sample_layout layout)
{
    return (sulfur_audio_format){
        .sample_type = sample_type,
        .layout = layout,
        .sample_rate = 48000U,
        .channel_count = 2U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
    };
}

static sulfur_audio_format mono(sulfur_audio_sample_type sample_type)
{
    return (sulfur_audio_format){
        .sample_type = sample_type,
        .layout = SULFUR_AUDIO_INTERLEAVED,
        .sample_rate = 48000U,
        .channel_count = 1U,
        .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER},
    };
}

static sulfur_audio_buffer_view mono_view(sulfur_audio_sample_type sample_type, void *samples, size_t frames)
{
    return (sulfur_audio_buffer_view){.format = mono(sample_type), .planes = {samples}, .frames = frames};
}

#ifdef __linux__
static bool failing_calloc;
static unsigned remaining_callocs;
void *__real_calloc(size_t count, size_t size);
void *__wrap_calloc(size_t count, size_t size)
{
    if (failing_calloc && remaining_callocs-- == 0U) {
        failing_calloc = false;
        return NULL;
    }
    return __real_calloc(count, size);
}
#endif

static void test_sample_sizes(void **state)
{
    (void)state;
    const struct {
        sulfur_audio_sample_type sample_type;
        size_t bytes;
    } expected[] = {
        {SULFUR_AUDIO_SAMPLE_U8, 1U}, {SULFUR_AUDIO_SAMPLE_S16, 2U}, {SULFUR_AUDIO_SAMPLE_S24, 3U},
        {SULFUR_AUDIO_SAMPLE_S24_32, 4U}, {SULFUR_AUDIO_SAMPLE_S32, 4U}, {SULFUR_AUDIO_SAMPLE_F32, 4U},
        {SULFUR_AUDIO_SAMPLE_F64, 8U},
    };
    for (size_t index = 0U; index < sizeof(expected) / sizeof(expected[0]); index++) {
        size_t bytes = 0U;
        assert_int_equal(sulfur_audio_sample_size(expected[index].sample_type, &bytes), SULFUR_STATUS_SUCCESS);
        assert_int_equal(bytes, expected[index].bytes);
    }
    size_t bytes = 0U;
    assert_int_equal(sulfur_audio_sample_size(SULFUR_AUDIO_SAMPLE_S16, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sample_size((sulfur_audio_sample_type)0, &bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_sample_size((sulfur_audio_sample_type)99, &bytes), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_format_validation(void **state)
{
    (void)state;
    sulfur_audio_format format = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR);
    assert_int_equal(sulfur_audio_format_validate(&format), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_format_validate(NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_format invalid = format;
    invalid.sample_type = (sulfur_audio_sample_type)0;
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = format;
    invalid.layout = (sulfur_audio_sample_layout)0;
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = format;
    invalid.sample_rate = 0U;
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = format;
    invalid.channel_count = 0U;
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid.channel_count = SULFUR_AUDIO_MAX_CHANNELS + 1U;
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = format;
    invalid.channels[1] = SULFUR_AUDIO_CHANNEL_FRONT_LEFT;
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = format;
    invalid.channels[1] = (sulfur_audio_channel)(SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT + 1);
    assert_int_equal(sulfur_audio_format_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_format ambisonic = {
        .sample_type = SULFUR_AUDIO_SAMPLE_F32,
        .layout = SULFUR_AUDIO_PLANAR,
        .sample_rate = 48000U,
        .channel_count = SULFUR_AUDIO_MAX_CHANNELS,
    };
    assert_int_equal(sulfur_audio_format_validate(&ambisonic), SULFUR_STATUS_SUCCESS);
}

static void test_format_equality_and_sizes(void **state)
{
    (void)state;
    sulfur_audio_format first = stereo(SULFUR_AUDIO_SAMPLE_S24, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_format second = first;
    second.channels[5] = SULFUR_AUDIO_CHANNEL_TOP_CENTER;
    assert_true(sulfur_audio_format_equal(&first, &second));
    second.channels[1] = SULFUR_AUDIO_CHANNEL_SIDE_RIGHT;
    assert_false(sulfur_audio_format_equal(&first, &second));
    second = first;
    second.layout = SULFUR_AUDIO_PLANAR;
    assert_false(sulfur_audio_format_equal(&first, &second));
    assert_false(sulfur_audio_format_equal(&first, NULL));

    size_t bytes = 0U;
    assert_int_equal(sulfur_audio_format_frame_size(&first, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(bytes, 6U);
    assert_int_equal(sulfur_audio_format_storage_size(&first, 100U, &bytes), SULFUR_STATUS_SUCCESS);
    assert_int_equal(bytes, 600U);
    assert_int_equal(sulfur_audio_format_storage_size(&first, SIZE_MAX / 2U, &bytes), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_format_frame_size(&first, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    first.sample_rate = 0U;
    assert_int_equal(sulfur_audio_format_frame_size(&first, &bytes), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_format_storage_size(&first, 1U, &bytes), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_buffer_storage(void **state)
{
    (void)state;
    sulfur_audio_format interleaved = stereo(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_buffer *buffer = NULL;
    sulfur_audio_buffer_view view;
    assert_int_equal(sulfur_audio_buffer_create(&interleaved, 4U, &buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_get_view(buffer, &view), SULFUR_STATUS_SUCCESS);
    assert_true(sulfur_audio_format_equal(&view.format, &interleaved));
    assert_int_equal(view.frames, 4U);
    assert_non_null(view.planes[0]);
    assert_null(view.planes[1]);
    const int16_t zero[8] = {0};
    assert_memory_equal(view.planes[0], zero, sizeof(zero));
    sulfur_audio_buffer_destroy(buffer);

    sulfur_audio_format planar = stereo(SULFUR_AUDIO_SAMPLE_F64, SULFUR_AUDIO_PLANAR);
    assert_int_equal(sulfur_audio_buffer_create(&planar, 3U, &buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_get_view(buffer, &view), SULFUR_STATUS_SUCCESS);
    unsigned char *left = view.planes[0];
    assert_ptr_equal(view.planes[1], left + 3U * sizeof(double));
    assert_int_equal(sulfur_audio_buffer_view_validate(&view), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_destroy(buffer);

    sulfur_audio_format unsigned_samples = mono(SULFUR_AUDIO_SAMPLE_U8);
    assert_int_equal(sulfur_audio_buffer_create(&unsigned_samples, 5U, &buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_get_view(buffer, &view), SULFUR_STATUS_SUCCESS);
    const unsigned char silent[5] = {128U, 128U, 128U, 128U, 128U};
    assert_memory_equal(view.planes[0], silent, sizeof(silent));
    sulfur_audio_buffer_destroy(buffer);
    sulfur_audio_buffer_destroy(NULL);
}

static void test_buffer_invalid_arguments(void **state)
{
    (void)state;
    sulfur_audio_format format = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_buffer *buffer = NULL;
    sulfur_audio_buffer_view view;
    assert_int_equal(sulfur_audio_buffer_create(&format, 4U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_buffer_create(&format, 0U, &buffer), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(buffer);
    assert_int_equal(sulfur_audio_buffer_create(NULL, 4U, &buffer), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_buffer_create(&format, SIZE_MAX, &buffer), SULFUR_STATUS_INVALID_RANGE);
    assert_null(buffer);
    assert_int_equal(sulfur_audio_buffer_get_view(NULL, &view), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_buffer_create(&format, 4U, &buffer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_get_view(buffer, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_buffer_destroy(buffer);
}

#ifdef __linux__
static void test_buffer_allocation_failure(void **state)
{
    (void)state;
    sulfur_audio_format format = stereo(SULFUR_AUDIO_SAMPLE_S32, SULFUR_AUDIO_PLANAR);
    for (unsigned allocation = 0U; allocation < 2U; allocation++) {
        sulfur_audio_buffer *buffer = NULL;
        remaining_callocs = allocation;
        failing_calloc = true;
        assert_int_equal(sulfur_audio_buffer_create(&format, 16U, &buffer), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_false(failing_calloc);
        assert_null(buffer);
    }
}
#endif

static void test_views(void **state)
{
    (void)state;
    int16_t interleaved[8] = {1, 2, 3, 4, 5, 6, 7, 8};
    sulfur_audio_buffer_view view = {
        .format = stereo(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED), .planes = {interleaved}, .frames = 4U};
    sulfur_audio_buffer_view slice;
    assert_int_equal(sulfur_audio_buffer_view_slice(&view, 1U, 2U, &slice), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(slice.planes[0], &interleaved[2]);
    assert_int_equal(slice.frames, 2U);
    assert_int_equal(sulfur_audio_buffer_view_silence(&slice), SULFUR_STATUS_SUCCESS);
    const int16_t expected[8] = {1, 2, 0, 0, 0, 0, 7, 8};
    assert_memory_equal(interleaved, expected, sizeof(expected));
    assert_int_equal(sulfur_audio_buffer_view_slice(&view, 4U, 0U, &slice), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_view_slice(&view, 3U, 2U, &slice), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_buffer_view_slice(&view, SIZE_MAX, 1U, &slice), SULFUR_STATUS_INVALID_RANGE);
    assert_int_equal(sulfur_audio_buffer_view_slice(&view, 0U, 1U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);

    float left[3] = {1.0f, 2.0f, 3.0f};
    float right[3] = {4.0f, 5.0f, 6.0f};
    sulfur_audio_buffer_view planar = {
        .format = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR), .planes = {left, right}, .frames = 3U};
    assert_int_equal(sulfur_audio_buffer_view_slice(&planar, 2U, 1U, &slice), SULFUR_STATUS_SUCCESS);
    assert_ptr_equal(slice.planes[0], &left[2]);
    assert_ptr_equal(slice.planes[1], &right[2]);

    sulfur_audio_buffer_view missing = planar;
    missing.planes[1] = NULL;
    assert_int_equal(sulfur_audio_buffer_view_validate(&missing), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_buffer_view_silence(&missing), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_buffer_view_validate(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_buffer_view oversized = planar;
    oversized.frames = SIZE_MAX;
    assert_int_equal(sulfur_audio_buffer_view_validate(&oversized), SULFUR_STATUS_INVALID_RANGE);

    unsigned char unsigned_samples[3] = {0U, 1U, 2U};
    sulfur_audio_buffer_view unsigned_view = mono_view(SULFUR_AUDIO_SAMPLE_U8, unsigned_samples, 3U);
    assert_int_equal(sulfur_audio_buffer_view_silence(&unsigned_view), SULFUR_STATUS_SUCCESS);
    const unsigned char silent[3] = {128U, 128U, 128U};
    assert_memory_equal(unsigned_samples, silent, sizeof(silent));
}

static void test_integer_to_float_conversion(void **state)
{
    (void)state;
    int16_t interleaved[6] = {0, 16384, -32768, 32767, -16384, 1};
    float left[3];
    float right[3];
    sulfur_audio_buffer_view source = {
        .format = stereo(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED), .planes = {interleaved},
        .frames = 3U};
    sulfur_audio_buffer_view destination = {
        .format = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR), .planes = {left, right}, .frames = 3U};
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &destination), SULFUR_STATUS_SUCCESS);
    assert_float_equal(left[0], 0.0f, 0.0f);
    assert_float_equal(right[0], 0.5f, 0.0f);
    assert_float_equal(left[1], -1.0f, 0.0f);
    assert_float_equal(right[1], 32767.0f / 32768.0f, 0.0f);
    assert_float_equal(left[2], -0.5f, 0.0f);
    assert_float_equal(right[2], 1.0f / 32768.0f, 0.0f);

    int16_t round_trip[6];
    sulfur_audio_buffer_view back = source;
    back.planes[0] = round_trip;
    assert_int_equal(sulfur_audio_buffer_view_convert(&destination, &back), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(round_trip, interleaved, sizeof(interleaved));
}

static void test_float_to_integer_conversion(void **state)
{
    (void)state;
    float input[8] = {0.0f, 0.5f, 1.0f, -1.0f, -1.5f, 2.0f, NAN, 0.25f / 32768.0f};
    int16_t output[8];
    sulfur_audio_buffer_view source = mono_view(SULFUR_AUDIO_SAMPLE_F32, input, 8U);
    sulfur_audio_buffer_view destination = mono_view(SULFUR_AUDIO_SAMPLE_S16, output, 8U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &destination), SULFUR_STATUS_SUCCESS);
    const int16_t expected[8] = {0, 16384, 32767, -32768, -32768, 32767, 0, 0};
    assert_memory_equal(output, expected, sizeof(expected));

    unsigned char bytes[8];
    destination = mono_view(SULFUR_AUDIO_SAMPLE_U8, bytes, 8U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &destination), SULFUR_STATUS_SUCCESS);
    const unsigned char expected_bytes[8] = {128U, 192U, 255U, 0U, 0U, 255U, 128U, 128U};
    assert_memory_equal(bytes, expected_bytes, sizeof(expected_bytes));
}

static void test_wide_integer_conversion(void **state)
{
    (void)state;
    int32_t wide[4] = {INT32_MIN, INT32_MAX, -1, 1 << 8};
    double exact[4];
    int32_t back[4];
    sulfur_audio_buffer_view source = mono_view(SULFUR_AUDIO_SAMPLE_S32, wide, 4U);
    sulfur_audio_buffer_view doubles = mono_view(SULFUR_AUDIO_SAMPLE_F64, exact, 4U);
    sulfur_audio_buffer_view restored = mono_view(SULFUR_AUDIO_SAMPLE_S32, back, 4U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &doubles), SULFUR_STATUS_SUCCESS);
    assert_true(exact[0] == -1.0);
    assert_true(exact[2] == -1.0 / 2147483648.0);
    assert_int_equal(sulfur_audio_buffer_view_convert(&doubles, &restored), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(back, wide, sizeof(wide));

    int32_t padded[4];
    sulfur_audio_buffer_view padded_view = mono_view(SULFUR_AUDIO_SAMPLE_S24_32, padded, 4U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &padded_view), SULFUR_STATUS_SUCCESS);
    const int32_t expected_padded[4] = {-8388608, 8388607, 0, 1};
    assert_memory_equal(padded, expected_padded, sizeof(expected_padded));

    unsigned char packed[12];
    sulfur_audio_buffer_view packed_view = mono_view(SULFUR_AUDIO_SAMPLE_S24, packed, 4U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&padded_view, &packed_view), SULFUR_STATUS_SUCCESS);
    int32_t unpacked[4];
    sulfur_audio_buffer_view unpacked_view = mono_view(SULFUR_AUDIO_SAMPLE_S24_32, unpacked, 4U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&packed_view, &unpacked_view), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(unpacked, expected_padded, sizeof(expected_padded));

    const uint16_t probe = 1U;
    unsigned char probe_bytes[2];
    memcpy(probe_bytes, &probe, sizeof(probe));
    const unsigned char minimum_le[3] = {0x00U, 0x00U, 0x80U};
    const unsigned char minimum_be[3] = {0x80U, 0x00U, 0x00U};
    assert_memory_equal(packed, probe_bytes[0] == 1U ? minimum_le : minimum_be, 3U);

    int32_t unextended[1] = {0x00FFFFFF};
    float value[1];
    sulfur_audio_buffer_view unextended_view = mono_view(SULFUR_AUDIO_SAMPLE_S24_32, unextended, 1U);
    sulfur_audio_buffer_view value_view = mono_view(SULFUR_AUDIO_SAMPLE_F32, value, 1U);
    assert_int_equal(sulfur_audio_buffer_view_convert(&unextended_view, &value_view), SULFUR_STATUS_SUCCESS);
    assert_float_equal(value[0], -1.0f / 8388608.0f, 0.0f);
}

static void test_conversion_contract(void **state)
{
    (void)state;
    float input[4] = {0.25f, -0.25f, 0.5f, -0.5f};
    float output[4] = {0};
    sulfur_audio_buffer_view source = {
        .format = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_INTERLEAVED), .planes = {input}, .frames = 2U};
    sulfur_audio_buffer_view destination = source;
    destination.planes[0] = output;
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &destination), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(output, input, sizeof(input));

    sulfur_audio_buffer_view mismatch = destination;
    mismatch.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &mismatch), SULFUR_STATUS_UNSUPPORTED);
    mismatch = destination;
    mismatch.format.channels[1] = SULFUR_AUDIO_CHANNEL_SIDE_RIGHT;
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &mismatch), SULFUR_STATUS_UNSUPPORTED);
    mismatch = destination;
    mismatch.format.channel_count = 1U;
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &mismatch), SULFUR_STATUS_UNSUPPORTED);
    mismatch = destination;
    mismatch.frames = 1U;
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &mismatch), SULFUR_STATUS_INVALID_RANGE);
    mismatch.planes[0] = NULL;
    assert_int_equal(sulfur_audio_buffer_view_convert(&source, &mismatch), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_buffer_view_convert(NULL, &destination), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_buffers_convert_through_views(void **state)
{
    (void)state;
    sulfur_audio_format planar = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR);
    sulfur_audio_format device = stereo(SULFUR_AUDIO_SAMPLE_S24, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_buffer *mix = NULL;
    sulfur_audio_buffer *output = NULL;
    sulfur_audio_buffer_view mix_view;
    sulfur_audio_buffer_view output_view;
    assert_int_equal(sulfur_audio_buffer_create(&planar, 8U, &mix), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_create(&device, 8U, &output), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_get_view(mix, &mix_view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_get_view(output, &output_view), SULFUR_STATUS_SUCCESS);
    float *left = mix_view.planes[0];
    float *right = mix_view.planes[1];
    for (size_t frame = 0U; frame < 8U; frame++) {
        left[frame] = (float)frame / 8.0f;
        right[frame] = -(float)frame / 8.0f;
    }
    sulfur_audio_buffer_view mix_slice;
    sulfur_audio_buffer_view output_slice;
    assert_int_equal(sulfur_audio_buffer_view_slice(&mix_view, 4U, 4U, &mix_slice), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_view_slice(&output_view, 0U, 4U, &output_slice), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_view_convert(&mix_slice, &output_slice), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_view_silence(&mix_view), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_buffer_view_convert(&output_slice, &mix_slice), SULFUR_STATUS_SUCCESS);
    for (size_t frame = 0U; frame < 4U; frame++) {
        assert_float_equal(left[frame], 0.0f, 0.0f);
        assert_float_equal(left[frame + 4U], (float)(frame + 4U) / 8.0f, 0.0f);
        assert_float_equal(right[frame + 4U], -(float)(frame + 4U) / 8.0f, 0.0f);
    }
    sulfur_audio_buffer_destroy(output);
    sulfur_audio_buffer_destroy(mix);
}

static sulfur_audio_format mono_at(uint32_t sample_rate)
{
    sulfur_audio_format format = mono(SULFUR_AUDIO_SAMPLE_F32);
    format.sample_rate = sample_rate;
    return format;
}

static void resample_all(sulfur_audio_resampler *resampler, uint32_t input_rate, const float *input,
                         size_t input_frames, size_t block_frames, float *output, size_t output_frames,
                         uint32_t output_rate)
{
    static float silence[64];
    size_t consumed_total = 0U;
    size_t produced_total = 0U;
    while (produced_total < output_frames) {
        size_t remaining = input_frames - consumed_total;
        sulfur_audio_buffer_view input_view = {.format = mono_at(input_rate)};
        if (remaining == 0U) {
            input_view.planes[0] = silence;
            input_view.frames = 64U;
        } else {
            input_view.planes[0] = (void *)(input + consumed_total);
            input_view.frames = remaining < block_frames ? remaining : block_frames;
        }
        size_t wanted = output_frames - produced_total < block_frames ? output_frames - produced_total
                                                                       : block_frames;
        sulfur_audio_buffer_view output_view = {.format = mono_at(output_rate), .planes = {output + produced_total},
                                                .frames = wanted};
        size_t consumed = 0U;
        size_t produced = 0U;
        assert_int_equal(sulfur_audio_resampler_process(resampler, &input_view, &consumed, &output_view, &produced),
                         SULFUR_STATUS_SUCCESS);
        assert_true(consumed > 0U || produced > 0U);
        if (remaining > 0U) {
            consumed_total += consumed;
        }
        produced_total += produced;
    }
}

static void assert_sine(const float *samples, size_t first, size_t last, double frequency, uint32_t sample_rate,
                        double tolerance)
{
    const double pi = 3.14159265358979323846;
    for (size_t frame = first; frame < last; frame++) {
        double expected = sin(2.0 * pi * frequency * (double)frame / sample_rate);
        assert_float_equal(samples[frame], expected, tolerance);
    }
}

static void fill_sine(float *samples, size_t frames, double frequency, uint32_t sample_rate)
{
    const double pi = 3.14159265358979323846;
    for (size_t frame = 0U; frame < frames; frame++) {
        samples[frame] = (float)sin(2.0 * pi * frequency * (double)frame / sample_rate);
    }
}

static void test_resampler_identity(void **state)
{
    (void)state;
    float input[1000];
    float output[1000];
    fill_sine(input, 1000U, 1000.0, 48000U);
    sulfur_audio_format format = mono_at(48000U);
    sulfur_audio_resampler *resampler = NULL;
    assert_int_equal(sulfur_audio_resampler_create(&format, 48000U, &resampler), SULFUR_STATUS_SUCCESS);
    resample_all(resampler, 48000U, input, 1000U, 37U, output, 1000U, 48000U);
    for (size_t frame = 0U; frame < 1000U; frame++) {
        assert_float_equal(output[frame], input[frame], 1e-6);
    }
    size_t latency = 0U;
    assert_int_equal(sulfur_audio_resampler_latency(resampler, &latency), SULFUR_STATUS_SUCCESS);
    assert_int_equal(latency, 8U);
    sulfur_audio_resampler_destroy(resampler);
    sulfur_audio_resampler_destroy(NULL);
}

static void test_resampler_rates(void **state)
{
    (void)state;
    static float input[8820];
    static float output[19200];
    sulfur_audio_resampler *resampler = NULL;

    fill_sine(input, 4800U, 1000.0, 48000U);
    sulfur_audio_format format = mono_at(48000U);
    assert_int_equal(sulfur_audio_resampler_create(&format, 44100U, &resampler), SULFUR_STATUS_SUCCESS);
    resample_all(resampler, 48000U, input, 4800U, 128U, output, 4410U, 44100U);
    assert_sine(output, 32U, 4380U, 1000.0, 44100U, 1e-3);
    sulfur_audio_resampler_destroy(resampler);

    fill_sine(input, 8820U, 440.0, 22050U);
    format = mono_at(22050U);
    assert_int_equal(sulfur_audio_resampler_create(&format, 48000U, &resampler), SULFUR_STATUS_SUCCESS);
    resample_all(resampler, 22050U, input, 8820U, 500U, output, 19200U, 48000U);
    assert_sine(output, 32U, 19150U, 440.0, 48000U, 1e-3);
    sulfur_audio_resampler_destroy(resampler);

    for (size_t frame = 0U; frame < 8820U; frame++) {
        input[frame] = (frame / 2U) % 2U == 0U ? 0.5f : -0.5f;
    }
    format = mono_at(192000U);
    assert_int_equal(sulfur_audio_resampler_create(&format, 48000U, &resampler), SULFUR_STATUS_SUCCESS);
    resample_all(resampler, 192000U, input, 8820U, 256U, output, 2000U, 48000U);
    for (size_t frame = 100U; frame < 2000U; frame++) {
        assert_float_equal(output[frame], 0.0f, 2e-3);
    }
    sulfur_audio_resampler_destroy(resampler);
}

static void test_resampler_pitch(void **state)
{
    (void)state;
    static float input[9600];
    static float output[4800];
    fill_sine(input, 9600U, 500.0, 48000U);
    sulfur_audio_format format = mono_at(48000U);
    sulfur_audio_resampler *resampler = NULL;
    assert_int_equal(sulfur_audio_resampler_create(&format, 48000U, &resampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_resampler_set_pitch(resampler, 2.0f), SULFUR_STATUS_SUCCESS);
    resample_all(resampler, 48000U, input, 9600U, 300U, output, 4790U, 48000U);
    assert_sine(output, 32U, 4760U, 1000.0, 48000U, 1e-3);
    size_t latency = 0U;
    assert_int_equal(sulfur_audio_resampler_latency(resampler, &latency), SULFUR_STATUS_SUCCESS);
    assert_int_equal(latency, 16U);

    assert_int_equal(sulfur_audio_resampler_reset(resampler), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_resampler_set_pitch(resampler, 0.5f), SULFUR_STATUS_SUCCESS);
    resample_all(resampler, 48000U, input, 9600U, 300U, output, 4800U, 48000U);
    assert_sine(output, 32U, 4800U, 250.0, 48000U, 1e-3);

    assert_int_equal(sulfur_audio_resampler_set_pitch(resampler, 0.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_set_pitch(resampler, SULFUR_AUDIO_MAX_PITCH * 2.0f),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_set_pitch(resampler, NAN), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_set_pitch(NULL, 1.0f), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_resampler_destroy(resampler);
}

static void test_resampler_contract(void **state)
{
    (void)state;
    sulfur_audio_format format = stereo(SULFUR_AUDIO_SAMPLE_S16, SULFUR_AUDIO_INTERLEAVED);
    sulfur_audio_resampler *resampler = (sulfur_audio_resampler *)1;
    assert_int_equal(sulfur_audio_resampler_create(&format, 0U, &resampler), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(resampler);
    assert_int_equal(sulfur_audio_resampler_create(NULL, 48000U, &resampler), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_create(&format, 48000U, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_create(&format, 100U, &resampler), SULFUR_STATUS_UNSUPPORTED);
    assert_int_equal(sulfur_audio_resampler_create(&format, 44100U, &resampler), SULFUR_STATUS_SUCCESS);

    int16_t input[8] = {16384, -16384, 16384, -16384, 16384, -16384, 16384, -16384};
    float output[2][8];
    sulfur_audio_buffer_view input_view = {.format = format, .planes = {input}, .frames = 4U};
    sulfur_audio_buffer_view output_view = {.format = stereo(SULFUR_AUDIO_SAMPLE_F32, SULFUR_AUDIO_PLANAR),
                                            .planes = {output[0], output[1]}, .frames = 8U};
    output_view.format.sample_rate = 44100U;
    size_t consumed = 1U;
    size_t produced = 1U;
    assert_int_equal(sulfur_audio_resampler_process(resampler, &input_view, &consumed, &output_view, &produced),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 4U);
    assert_int_equal(produced, 0U);
    assert_int_equal(sulfur_audio_resampler_process(resampler, NULL, &consumed, &output_view, &produced),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(consumed, 0U);
    assert_int_equal(produced, 0U);

    output_view.format.sample_rate = 48000U;
    assert_int_equal(sulfur_audio_resampler_process(resampler, &input_view, &consumed, &output_view, &produced),
                     SULFUR_STATUS_UNSUPPORTED);
    output_view.format.sample_rate = 44100U;
    input_view.format.sample_rate = 44100U;
    assert_int_equal(sulfur_audio_resampler_process(resampler, &input_view, &consumed, &output_view, &produced),
                     SULFUR_STATUS_UNSUPPORTED);
    input_view.format.sample_rate = 48000U;
    input_view.planes[0] = NULL;
    assert_int_equal(sulfur_audio_resampler_process(resampler, &input_view, &consumed, &output_view, &produced),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_process(resampler, NULL, &consumed, NULL, &produced),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_process(resampler, NULL, NULL, &output_view, &produced),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_process(NULL, NULL, &consumed, &output_view, &produced),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_reset(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_resampler_latency(NULL, &consumed), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_resampler_destroy(resampler);

#ifdef __linux__
    for (unsigned failure = 0U; failure < 5U; failure++) {
        failing_calloc = true;
        remaining_callocs = failure;
        assert_int_equal(sulfur_audio_resampler_create(&format, 44100U, &resampler), SULFUR_STATUS_ALLOCATION_FAILED);
        assert_null(resampler);
    }
    failing_calloc = false;
#endif
}

static void assert_speaker(const sulfur_audio_speaker *speaker, sulfur_audio_channel channel, double azimuth,
                           double elevation)
{
    assert_int_equal(speaker->channel, channel);
    assert_float_equal(speaker->azimuth_degrees, azimuth, 0.0);
    assert_float_equal(speaker->elevation_degrees, elevation, 0.0);
}

static void test_standard_layouts(void **state)
{
    (void)state;
    const struct {
        sulfur_audio_standard_layout standard;
        uint32_t speakers;
    } expected[] = {
        {SULFUR_AUDIO_LAYOUT_MONO, 1U},   {SULFUR_AUDIO_LAYOUT_STEREO, 2U}, {SULFUR_AUDIO_LAYOUT_3_1_2, 6U},
        {SULFUR_AUDIO_LAYOUT_5_1, 6U},    {SULFUR_AUDIO_LAYOUT_5_1_2, 8U},  {SULFUR_AUDIO_LAYOUT_5_1_4, 10U},
        {SULFUR_AUDIO_LAYOUT_7_1, 8U},    {SULFUR_AUDIO_LAYOUT_7_1_2, 10U}, {SULFUR_AUDIO_LAYOUT_7_1_4, 12U},
    };
    for (size_t index = 0U; index < sizeof(expected) / sizeof(expected[0]); index++) {
        sulfur_audio_layout layout;
        assert_int_equal(sulfur_audio_layout_get_standard(expected[index].standard, &layout), SULFUR_STATUS_SUCCESS);
        assert_int_equal(layout.speaker_count, expected[index].speakers);
        assert_int_equal(sulfur_audio_layout_validate(&layout), SULFUR_STATUS_SUCCESS);
    }

    sulfur_audio_layout surround;
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_5_1_4, &surround), SULFUR_STATUS_SUCCESS);
    assert_speaker(&surround.speakers[0], SULFUR_AUDIO_CHANNEL_FRONT_LEFT, 30.0, 0.0);
    assert_speaker(&surround.speakers[3], SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY, 0.0, 0.0);
    assert_speaker(&surround.speakers[4], SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 110.0, 0.0);
    assert_speaker(&surround.speakers[9], SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT, -110.0, 30.0);
    assert_true(sulfur_audio_layout_is_low_frequency(&surround.speakers[3]));
    assert_false(sulfur_audio_layout_is_low_frequency(&surround.speakers[2]));
    assert_false(sulfur_audio_layout_is_low_frequency(NULL));

    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_PLANAR,
                                  .sample_rate = 48000U};
    assert_int_equal(sulfur_audio_layout_fill_format(&surround, &format), SULFUR_STATUS_SUCCESS);
    assert_int_equal(format.channel_count, 10U);
    assert_int_equal(format.channels[8], SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT);
    assert_int_equal(sulfur_audio_format_validate(&format), SULFUR_STATUS_SUCCESS);

    sulfur_audio_layout recovered;
    assert_int_equal(sulfur_audio_layout_from_format(&format, &recovered), SULFUR_STATUS_SUCCESS);
    assert_memory_equal(recovered.speakers, surround.speakers, 10U * sizeof(surround.speakers[0]));

    sulfur_audio_format reordered = format;
    reordered.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT;
    reordered.channels[1] = SULFUR_AUDIO_CHANNEL_FRONT_LEFT;
    assert_int_equal(sulfur_audio_layout_from_format(&reordered, &recovered), SULFUR_STATUS_SUCCESS);
    assert_speaker(&recovered.speakers[0], SULFUR_AUDIO_CHANNEL_FRONT_RIGHT, -30.0, 0.0);
    assert_speaker(&recovered.speakers[4], SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 110.0, 0.0);

    sulfur_audio_format unusual = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                   .layout = SULFUR_AUDIO_INTERLEAVED,
                                   .sample_rate = 48000U,
                                   .channel_count = 3U,
                                   .channels = {SULFUR_AUDIO_CHANNEL_SIDE_LEFT, SULFUR_AUDIO_CHANNEL_TOP_CENTER,
                                                SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE}};
    assert_int_equal(sulfur_audio_layout_from_format(&unusual, &recovered), SULFUR_STATUS_SUCCESS);
    assert_int_equal(recovered.speaker_count, 3U);
    assert_speaker(&recovered.speakers[0], SULFUR_AUDIO_CHANNEL_SIDE_LEFT, 90.0, 0.0);
    assert_speaker(&recovered.speakers[1], SULFUR_AUDIO_CHANNEL_TOP_CENTER, 0.0, 90.0);
    assert_speaker(&recovered.speakers[2], SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE, -60.0, 0.0);

    unusual.channels[1] = SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    assert_int_equal(sulfur_audio_layout_from_format(&unusual, &recovered), SULFUR_STATUS_UNSUPPORTED);
}

static void test_layout_contract(void **state)
{
    (void)state;
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(0, &layout), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, NULL),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_validate(NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_get_standard(SULFUR_AUDIO_LAYOUT_STEREO, &layout), SULFUR_STATUS_SUCCESS);
    sulfur_audio_layout invalid = layout;
    invalid.speakers[1].channel = SULFUR_AUDIO_CHANNEL_FRONT_LEFT;
    assert_int_equal(sulfur_audio_layout_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = layout;
    invalid.speakers[1].channel = SULFUR_AUDIO_CHANNEL_UNPOSITIONED;
    assert_int_equal(sulfur_audio_layout_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = layout;
    invalid.speakers[0].elevation_degrees = 120.0;
    assert_int_equal(sulfur_audio_layout_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = layout;
    invalid.speakers[0].azimuth_degrees = NAN;
    assert_int_equal(sulfur_audio_layout_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    invalid = layout;
    invalid.speaker_count = 0U;
    assert_int_equal(sulfur_audio_layout_validate(&invalid), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_format format = {0};
    assert_int_equal(sulfur_audio_layout_fill_format(&invalid, &format), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_fill_format(&layout, NULL), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_layout_from_format(&format, &layout), SULFUR_STATUS_INVALID_ARGUMENT);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_sample_sizes),
        cmocka_unit_test(test_format_validation),
        cmocka_unit_test(test_format_equality_and_sizes),
        cmocka_unit_test(test_buffer_storage),
        cmocka_unit_test(test_buffer_invalid_arguments),
#ifdef __linux__
        cmocka_unit_test(test_buffer_allocation_failure),
#endif
        cmocka_unit_test(test_views),
        cmocka_unit_test(test_integer_to_float_conversion),
        cmocka_unit_test(test_float_to_integer_conversion),
        cmocka_unit_test(test_wide_integer_conversion),
        cmocka_unit_test(test_conversion_contract),
        cmocka_unit_test(test_buffers_convert_through_views),
        cmocka_unit_test(test_resampler_identity),
        cmocka_unit_test(test_resampler_rates),
        cmocka_unit_test(test_resampler_pitch),
        cmocka_unit_test(test_resampler_contract),
        cmocka_unit_test(test_standard_layouts),
        cmocka_unit_test(test_layout_contract),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
