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
    invalid.channels[1] = (sulfur_audio_channel)(SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2 + 1);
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
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
