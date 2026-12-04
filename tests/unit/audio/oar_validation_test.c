#include <sulfur/audio/binaural.h>
#include <sulfur/audio/post.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <cmocka.h>

enum {
    SAMPLE_RATE = 48000,
    BLOCK_FRAMES = 256,
    BINAURAL_FRAMES = 2048,
};

static const double pi = 3.14159265358979323846;

#define L SULFUR_AUDIO_CHANNEL_FRONT_LEFT
#define R SULFUR_AUDIO_CHANNEL_FRONT_RIGHT
#define C SULFUR_AUDIO_CHANNEL_FRONT_CENTER
#define LFE SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY
#define LFE2 SULFUR_AUDIO_CHANNEL_LOW_FREQUENCY_2
#define BL SULFUR_AUDIO_CHANNEL_BACK_LEFT
#define BR SULFUR_AUDIO_CHANNEL_BACK_RIGHT
#define BC SULFUR_AUDIO_CHANNEL_BACK_CENTER
#define SL SULFUR_AUDIO_CHANNEL_SIDE_LEFT
#define SR SULFUR_AUDIO_CHANNEL_SIDE_RIGHT
#define WL SULFUR_AUDIO_CHANNEL_FRONT_LEFT_WIDE
#define WR SULFUR_AUDIO_CHANNEL_FRONT_RIGHT_WIDE
#define TFL SULFUR_AUDIO_CHANNEL_TOP_FRONT_LEFT
#define TFR SULFUR_AUDIO_CHANNEL_TOP_FRONT_RIGHT
#define TFC SULFUR_AUDIO_CHANNEL_TOP_FRONT_CENTER
#define TC SULFUR_AUDIO_CHANNEL_TOP_CENTER
#define TBL SULFUR_AUDIO_CHANNEL_TOP_BACK_LEFT
#define TBR SULFUR_AUDIO_CHANNEL_TOP_BACK_RIGHT
#define TBC SULFUR_AUDIO_CHANNEL_TOP_BACK_CENTER
#define TSL SULFUR_AUDIO_CHANNEL_TOP_SIDE_LEFT
#define TSR SULFUR_AUDIO_CHANNEL_TOP_SIDE_RIGHT
#define BFC SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_CENTER
#define BFL SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_LEFT
#define BFR SULFUR_AUDIO_CHANNEL_BOTTOM_FRONT_RIGHT
#define BBL SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_LEFT
#define BBR SULFUR_AUDIO_CHANNEL_BOTTOM_BACK_RIGHT

typedef struct oar_layout {
    sulfur_audio_standard_layout standard;
    uint32_t count;
    sulfur_audio_channel channels[24];
} oar_layout;

static const oar_layout oar_layouts[] = {
    {SULFUR_AUDIO_LAYOUT_MONO, 1U, {C}},
    {SULFUR_AUDIO_LAYOUT_STEREO, 2U, {L, R}},
    {SULFUR_AUDIO_LAYOUT_5_1, 6U, {L, R, C, LFE, SL, SR}},
    {SULFUR_AUDIO_LAYOUT_5_1_2, 8U, {L, R, C, LFE, SL, SR, TFL, TFR}},
    {SULFUR_AUDIO_LAYOUT_5_1_4, 10U, {L, R, C, LFE, SL, SR, TFL, TFR, TBL, TBR}},
    {SULFUR_AUDIO_LAYOUT_7_1, 8U, {L, R, C, LFE, SL, SR, BL, BR}},
    {SULFUR_AUDIO_LAYOUT_7_1_2, 10U, {L, R, C, LFE, SL, SR, BL, BR, TFL, TFR}},
    {SULFUR_AUDIO_LAYOUT_7_1_4, 12U, {L, R, C, LFE, SL, SR, BL, BR, TFL, TFR, TBL, TBR}},
    {SULFUR_AUDIO_LAYOUT_3_1_2, 6U, {L, R, C, LFE, TFL, TFR}},
    {SULFUR_AUDIO_LAYOUT_9_1_6, 16U, {WL, WR, C, LFE, BL, BR, L, R, SL, SR, TFL, TFR, TBL, TBR, TSL, TSR}},
    {SULFUR_AUDIO_LAYOUT_22_2,
     24U,
     {WL, WR, C, LFE, BL, BR, L, R, BC, LFE2, SL, SR, TFL, TFR, TFC, TC, TBL, TBR, TSL, TSR, TBC, BFC, BFL, BFR}},
    {SULFUR_AUDIO_LAYOUT_7_1_5_4,
     17U,
     {L, R, C, LFE, SL, SR, BL, BR, TFL, TFR, TC, TBL, TBR, BFL, BFR, BBL, BBR}},
};

static const size_t oar_layout_count = sizeof(oar_layouts) / sizeof(oar_layouts[0]);

static sulfur_audio_layout standard_layout(sulfur_audio_standard_layout standard)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_layout_get_standard(standard, &layout), SULFUR_STATUS_SUCCESS);
    return layout;
}

static sulfur_audio_sound *planar_sound(const sulfur_audio_format *format, const float *samples, size_t frames)
{
    sulfur_audio_buffer_view view = {.format = *format, .frames = frames};
    for (uint32_t channel = 0U; channel < format->channel_count; channel++) {
        view.planes[channel] = (void *)&samples[channel * frames];
    }
    sulfur_audio_resource *resource = NULL;
    assert_int_equal(sulfur_audio_resource_create(&view, &resource), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create(resource, &sound), SULFUR_STATUS_SUCCESS);
    sulfur_audio_resource_destroy(resource);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    return sound;
}

static void render_block(sulfur_audio_renderer *renderer, uint64_t frame, float *samples, size_t frames)
{
    sulfur_audio_layout layout;
    assert_int_equal(sulfur_audio_renderer_get_layout(renderer, &layout), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE},
                                     .frames = frames};
    sulfur_audio_layout_fill_format(&layout, &view.format);
    for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
        view.planes[speaker] = &samples[speaker * frames];
    }
    assert_int_equal(sulfur_audio_renderer_render(renderer, frame, &view), SULFUR_STATUS_SUCCESS);
}

static void test_layout_table(void **state)
{
    (void)state;
    for (size_t index = 0U; index < oar_layout_count; index++) {
        sulfur_audio_layout layout = standard_layout(oar_layouts[index].standard);
        assert_int_equal(layout.speaker_count, oar_layouts[index].count);
        for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
            assert_int_equal(layout.speakers[speaker].channel, oar_layouts[index].channels[speaker]);
        }
    }
}

static void test_channel_identity_and_lfe(void **state)
{
    (void)state;
    static float samples[24 * 1024];
    static float output[24 * BLOCK_FRAMES];
    for (size_t index = 0U; index < oar_layout_count; index++) {
        sulfur_audio_layout layout = standard_layout(oar_layouts[index].standard);
        sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                      .layout = SULFUR_AUDIO_PLANAR,
                                      .sample_rate = SAMPLE_RATE};
        sulfur_audio_layout_fill_format(&layout, &format);
        for (uint32_t channel = 0U; channel < layout.speaker_count; channel++) {
            for (size_t frame = 0U; frame < 1024U; frame++) {
                samples[channel * 1024U + frame] = (float)(channel + 1U) / 32.0f;
            }
        }
        sulfur_audio_sound *bed = planar_sound(&format, samples, 1024U);
        sulfur_audio_element *element = NULL;
        assert_int_equal(sulfur_audio_element_create_channel_based(bed, &element), SULFUR_STATUS_SUCCESS);
        sulfur_audio_renderer *renderer = NULL;
        assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_renderer_add(renderer, element), SULFUR_STATUS_SUCCESS);
        render_block(renderer, 0U, output, BLOCK_FRAMES);
        for (uint32_t speaker = 0U; speaker < layout.speaker_count; speaker++) {
            assert_float_equal(output[speaker * BLOCK_FRAMES], (float)(speaker + 1U) / 32.0f, 1e-6);
        }
        sulfur_audio_renderer_destroy(renderer);

        sulfur_audio_layout seven = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
        assert_int_equal(sulfur_audio_renderer_create(&seven, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_renderer_add(renderer, element), SULFUR_STATUS_SUCCESS);
        render_block(renderer, BLOCK_FRAMES, output, BLOCK_FRAMES);
        float bass = 0.0f;
        for (uint32_t channel = 0U; channel < layout.speaker_count; channel++) {
            if (sulfur_audio_layout_is_low_frequency(&layout.speakers[channel])) {
                bass += (float)(channel + 1U) / 32.0f;
            }
        }
        assert_float_equal(output[3U * BLOCK_FRAMES], bass, 1e-6);
        sulfur_audio_renderer_destroy(renderer);
        sulfur_audio_element_destroy(element);
        sulfur_audio_sound_destroy(bed);
    }
}

static void test_height_downmix_equation(void **state)
{
    (void)state;
    const float levels[12] = {0.1f, 0.2f, 0.3f, 0.05f, 0.4f, 0.5f, 0.6f, 0.7f, 0.11f, 0.13f, 0.17f, 0.19f};
    static float samples[12 * 1024];
    for (uint32_t channel = 0U; channel < 12U; channel++) {
        for (size_t frame = 0U; frame < 1024U; frame++) {
            samples[channel * 1024U + frame] = levels[channel];
        }
    }
    sulfur_audio_layout source = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    sulfur_audio_layout target = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_2);
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_PLANAR,
                                  .sample_rate = SAMPLE_RATE};
    sulfur_audio_layout_fill_format(&source, &format);
    sulfur_audio_sound *bed = planar_sound(&format, samples, 1024U);
    sulfur_audio_element *element = NULL;
    assert_int_equal(sulfur_audio_element_create_channel_based(bed, &element), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&target, SAMPLE_RATE, 1U, &renderer), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, element), SULFUR_STATUS_SUCCESS);
    static float output[10 * BLOCK_FRAMES];
    render_block(renderer, 0U, output, BLOCK_FRAMES);
    assert_float_equal(output[8U * BLOCK_FRAMES], levels[8] + 0.707f * levels[10], 1e-6);
    assert_float_equal(output[9U * BLOCK_FRAMES], levels[9] + 0.707f * levels[11], 1e-6);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(element);
    sulfur_audio_sound_destroy(bed);
}

static void pan_at(const sulfur_audio_layout *layout, double azimuth, double elevation, double distance,
                   float gains[SULFUR_AUDIO_MAX_CHANNELS])
{
    sulfur_audio_polar position = {azimuth, elevation, distance};
    assert_int_equal(sulfur_audio_layout_pan_position(layout, &position, gains), SULFUR_STATUS_SUCCESS);
}

static double power_of(const float *gains, uint32_t count)
{
    double power = 0.0;
    for (uint32_t index = 0U; index < count; index++) {
        power += (double)gains[index] * gains[index];
    }
    return power;
}

static void test_object_distance_zones(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    float direction_only[SULFUR_AUDIO_MAX_CHANNELS];
    for (double azimuth = -180.0; azimuth < 180.0; azimuth += 22.5) {
        for (double elevation = 0.0; elevation <= 30.0; elevation += 15.0) {
            assert_int_equal(sulfur_audio_layout_pan(&layout, azimuth, elevation, direction_only),
                             SULFUR_STATUS_SUCCESS);
            pan_at(&layout, azimuth, elevation, 1.0, gains);
            for (uint32_t speaker = 0U; speaker < 12U; speaker++) {
                assert_float_equal(gains[speaker], direction_only[speaker], 1e-6);
            }
            pan_at(&layout, azimuth, elevation, 3.0, gains);
            for (uint32_t speaker = 0U; speaker < 12U; speaker++) {
                assert_float_equal(gains[speaker], direction_only[speaker], 1e-6);
            }
            const double distances[] = {0.0, 0.25, 0.4999, 0.5, 0.7, 0.8999, 0.9, 0.95, 0.9999};
            for (size_t index = 0U; index < sizeof(distances) / sizeof(distances[0]); index++) {
                pan_at(&layout, azimuth, elevation, distances[index], gains);
                assert_float_equal(power_of(gains, 12U), 1.0, 1e-5);
                assert_float_equal(gains[3], 0.0f, 0.0f);
            }
            float below[SULFUR_AUDIO_MAX_CHANNELS];
            float above[SULFUR_AUDIO_MAX_CHANNELS];
            const double boundaries[] = {0.5, 0.9, 1.0};
            for (size_t index = 0U; index < 3U; index++) {
                pan_at(&layout, azimuth, elevation, boundaries[index] - 1e-9, below);
                pan_at(&layout, azimuth, elevation, boundaries[index], above);
                for (uint32_t speaker = 0U; speaker < 12U; speaker++) {
                    assert_float_equal(below[speaker], above[speaker], 1e-3);
                }
            }
        }
    }
    pan_at(&layout, 70.0, 20.0, 0.0, gains);
    for (uint32_t speaker = 0U; speaker < 12U; speaker++) {
        assert_float_equal(gains[speaker], speaker == 3U ? 0.0f : 1.0f / sqrtf(11.0f), 1e-5);
    }
}

static void test_asymmetric_layers(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_2);
    float gains[SULFUR_AUDIO_MAX_CHANNELS];
    for (double azimuth = -45.0; azimuth <= 45.0; azimuth += 15.0) {
        assert_int_equal(sulfur_audio_layout_pan(&layout, azimuth, 30.0, gains), SULFUR_STATUS_SUCCESS);
        assert_float_equal(gains[8] * gains[8] + gains[9] * gains[9], 1.0, 1e-5);
    }
    double previous_height = 1.0;
    for (double azimuth = 45.0; azimuth <= 180.0; azimuth += 15.0) {
        assert_int_equal(sulfur_audio_layout_pan(&layout, azimuth, 30.0, gains), SULFUR_STATUS_SUCCESS);
        double height = (double)gains[8] * gains[8] + (double)gains[9] * gains[9];
        assert_true(height <= previous_height + 1e-9);
        assert_true(gains[8] >= gains[9]);
        previous_height = height;
    }
    assert_float_equal(previous_height, 0.0, 1e-9);
}

static void test_ambisonic_indexing(void **state)
{
    (void)state;
    for (uint32_t channel = 0U; channel < SULFUR_AUDIO_MAX_CHANNELS; channel++) {
        uint32_t order = 0U;
        int32_t degree = 0;
        assert_int_equal(sulfur_audio_ambisonics_component(channel, &order, &degree), SULFUR_STATUS_SUCCESS);
        assert_int_equal(order, (uint32_t)floor(sqrt((double)channel)));
        assert_int_equal(degree, (int32_t)channel - (int32_t)(order * (order + 1U)));
    }
    float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
    double a = 50.0 * pi / 180.0;
    double e = -20.0 * pi / 180.0;
    assert_int_equal(sulfur_audio_ambisonics_encode(3U, SULFUR_AUDIO_AMBISONICS_SN3D, 50.0, -20.0, harmonics),
                     SULFUR_STATUS_SUCCESS);
    double cosine = cos(e);
    double sine = sin(e);
    assert_float_equal(harmonics[9], sqrt(5.0 / 8.0) * pow(cosine, 3.0) * sin(3.0 * a), 1e-6);
    assert_float_equal(harmonics[12], 0.5 * sine * (5.0 * sine * sine - 3.0), 1e-6);
    assert_float_equal(harmonics[15], sqrt(5.0 / 8.0) * pow(cosine, 3.0) * cos(3.0 * a), 1e-6);
}

static void render_binaural_object(const sulfur_audio_hrtf *hrtf, double azimuth, double distance,
                                   sulfur_quatd head, float *left, float *right)
{
    static float samples[BINAURAL_FRAMES];
    memset(samples, 0, sizeof(samples));
    samples[0] = 1.0f;
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_PLANAR,
                                  .sample_rate = SAMPLE_RATE,
                                  .channel_count = 1U,
                                  .channels = {C}};
    sulfur_audio_sound *click = planar_sound(&format, samples, BINAURAL_FRAMES);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(click, &object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_polar position = {.azimuth_degrees = azimuth, .distance = distance};
    assert_int_equal(sulfur_audio_element_set_position(object, &position), SULFUR_STATUS_SUCCESS);
    sulfur_audio_binaural_desc desc = {.hrtf = hrtf, .order = 3U};
    sulfur_audio_renderer *renderer = NULL;
    assert_int_equal(sulfur_audio_renderer_create_binaural(&desc, SAMPLE_RATE, 1U, &renderer),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_set_head_orientation(renderer, head), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(renderer, object), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = SAMPLE_RATE,
                                                .channel_count = 2U,
                                                .channels = {L, R}},
                                     .planes = {left, right},
                                     .frames = BINAURAL_FRAMES};
    assert_int_equal(sulfur_audio_renderer_render(renderer, 0U, &view), SULFUR_STATUS_SUCCESS);
    sulfur_audio_renderer_destroy(renderer);
    sulfur_audio_element_destroy(object);
    sulfur_audio_sound_destroy(click);
}

static void test_binaural_distance_and_rotation(void **state)
{
    (void)state;
    sulfur_audio_spherical_head head = sulfur_audio_spherical_head_default();
    sulfur_audio_hrtf *hrtf = NULL;
    assert_int_equal(sulfur_audio_hrtf_create_spherical_head(&head, SAMPLE_RATE, &hrtf), SULFUR_STATUS_SUCCESS);
    static float reference[2][BINAURAL_FRAMES];
    static float heard[2][BINAURAL_FRAMES];
    render_binaural_object(hrtf, 60.0, 1.0, sulfur_quatd_identity(), reference[0], reference[1]);
    const double unprocessed[] = {0.1, 0.5, 2.0};
    for (size_t index = 0U; index < 3U; index++) {
        render_binaural_object(hrtf, 60.0, unprocessed[index], sulfur_quatd_identity(), heard[0], heard[1]);
        for (size_t frame = 0U; frame < BINAURAL_FRAMES; frame++) {
            assert_float_equal(heard[0][frame], reference[0][frame], 1e-6);
            assert_float_equal(heard[1][frame], reference[1][frame], 1e-6);
        }
    }
    double previous_difference = INFINITY;
    const double near[] = {0.08, 0.05, 0.02, 0.0};
    for (size_t index = 0U; index < 4U; index++) {
        render_binaural_object(hrtf, 60.0, near[index], sulfur_quatd_identity(), heard[0], heard[1]);
        double difference = 0.0;
        for (size_t frame = 0U; frame < BINAURAL_FRAMES; frame++) {
            difference += fabs((double)heard[0][frame] - heard[1][frame]);
        }
        assert_true(difference < previous_difference);
        previous_difference = difference;
    }
    assert_float_equal(previous_difference, 0.0, 1e-3);

    sulfur_quatd turn = {.y = sin(25.0 * pi / 360.0), .w = cos(25.0 * pi / 360.0)};
    render_binaural_object(hrtf, 85.0, 1.0, turn, heard[0], heard[1]);
    for (size_t frame = 0U; frame < BINAURAL_FRAMES; frame++) {
        assert_float_equal(heard[0][frame], reference[0][frame], 1e-4);
        assert_float_equal(heard[1][frame], reference[1][frame], 1e-4);
    }
    sulfur_audio_hrtf_destroy(hrtf);
}

static sulfur_audio_element *placed_object(sulfur_audio_sound **sound, const float *samples,
                                           const sulfur_audio_polar *position, float gain)
{
    sulfur_audio_format format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                  .layout = SULFUR_AUDIO_PLANAR,
                                  .sample_rate = SAMPLE_RATE,
                                  .channel_count = 1U,
                                  .channels = {C}};
    *sound = planar_sound(&format, samples, 1024U);
    sulfur_audio_element *object = NULL;
    assert_int_equal(sulfur_audio_element_create_object_based(*sound, &object), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_position(object, position), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_element_set_gain(object, gain), SULFUR_STATUS_SUCCESS);
    return object;
}

static void test_mix_linearity(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_5_1_2);
    static float first_samples[1024];
    static float second_samples[1024];
    for (size_t frame = 0U; frame < 1024U; frame++) {
        first_samples[frame] = (float)sin(0.01 * (double)frame);
        second_samples[frame] = (float)cos(0.03 * (double)frame);
    }
    const sulfur_audio_polar first_position = {40.0, 10.0, 0.7};
    const sulfur_audio_polar second_position = {-120.0, 25.0, 1.0};
    sulfur_audio_sound *sounds[4] = {NULL};
    sulfur_audio_element *objects[4] = {
        placed_object(&sounds[0], first_samples, &first_position, 0.5f),
        placed_object(&sounds[1], second_samples, &second_position, 1.5f),
        placed_object(&sounds[2], first_samples, &first_position, 0.5f),
        placed_object(&sounds[3], second_samples, &second_position, 1.5f),
    };
    sulfur_audio_renderer *both = NULL;
    sulfur_audio_renderer *only_first = NULL;
    sulfur_audio_renderer *only_second = NULL;
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 2U, &both), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 1U, &only_first), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_create(&layout, SAMPLE_RATE, 1U, &only_second), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(both, objects[0]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(both, objects[1]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(only_first, objects[2]), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_renderer_add(only_second, objects[3]), SULFUR_STATUS_SUCCESS);
    static float mixed[8 * BLOCK_FRAMES];
    static float first_output[8 * BLOCK_FRAMES];
    static float second_output[8 * BLOCK_FRAMES];
    for (uint64_t block = 0U; block < 4U; block++) {
        render_block(both, block * BLOCK_FRAMES, mixed, BLOCK_FRAMES);
        render_block(only_first, block * BLOCK_FRAMES, first_output, BLOCK_FRAMES);
        render_block(only_second, block * BLOCK_FRAMES, second_output, BLOCK_FRAMES);
        for (size_t index = 0U; index < 8U * BLOCK_FRAMES; index++) {
            assert_float_equal(mixed[index], first_output[index] + second_output[index], 1e-5);
        }
    }
    sulfur_audio_renderer_destroy(only_second);
    sulfur_audio_renderer_destroy(only_first);
    sulfur_audio_renderer_destroy(both);
    for (size_t index = 0U; index < 4U; index++) {
        sulfur_audio_element_destroy(objects[index]);
        sulfur_audio_sound_destroy(sounds[index]);
    }
}

static double integrated_loudness(const sulfur_audio_layout *layout, uint32_t sample_rate, const double *dbfs,
                                  const double *seconds, size_t segments)
{
    sulfur_audio_loudness_meter *meter = NULL;
    assert_int_equal(sulfur_audio_loudness_meter_create(layout, sample_rate, &meter), SULFUR_STATUS_SUCCESS);
    static float samples[SULFUR_AUDIO_MAX_CHANNELS * 4800];
    sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                .layout = SULFUR_AUDIO_PLANAR,
                                                .sample_rate = sample_rate}};
    sulfur_audio_layout_fill_format(layout, &view.format);
    uint64_t phase = 0U;
    for (size_t segment = 0U; segment < segments; segment++) {
        size_t total = (size_t)llround(seconds[segment] * sample_rate);
        for (size_t done = 0U; done < total;) {
            size_t frames = total - done < 4800U ? total - done : 4800U;
            view.frames = frames;
            for (uint32_t channel = 0U; channel < layout->speaker_count; channel++) {
                double level = dbfs[segment * layout->speaker_count + channel];
                float *plane = &samples[channel * 4800U];
                view.planes[channel] = plane;
                for (size_t frame = 0U; frame < frames; frame++) {
                    plane[frame] = isinf(level) ? 0.0f
                                                : (float)(pow(10.0, level / 20.0) *
                                                          sin(2.0 * pi * 1000.0 * (double)(phase + frame) /
                                                              sample_rate));
                }
            }
            assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_SUCCESS);
            phase += frames;
            done += frames;
        }
    }
    sulfur_audio_loudness loudness;
    assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
    sulfur_audio_loudness_meter_destroy(meter);
    return loudness.integrated_lufs;
}

static void test_ebu_loudness_cases(void **state)
{
    (void)state;
    sulfur_audio_layout stereo = standard_layout(SULFUR_AUDIO_LAYOUT_STEREO);
    const uint32_t rates[] = {44100U, 48000U, 96000U};
    for (size_t rate = 0U; rate < 3U; rate++) {
        const double steady[] = {-23.0, -23.0};
        const double one_segment[] = {20.0};
        assert_float_equal(integrated_loudness(&stereo, rates[rate], steady, one_segment, 1U), -23.0, 0.1);
    }
    const double quieter[] = {-33.0, -33.0};
    const double twenty[] = {20.0};
    assert_float_equal(integrated_loudness(&stereo, SAMPLE_RATE, quieter, twenty, 1U), -33.0, 0.1);
    const double gated[] = {-36.0, -36.0, -23.0, -23.0, -36.0, -36.0};
    const double gated_seconds[] = {10.0, 60.0, 10.0};
    assert_float_equal(integrated_loudness(&stereo, SAMPLE_RATE, gated, gated_seconds, 3U), -23.0, 0.1);
    const double absolute[] = {-72.0, -72.0, -36.0, -36.0, -23.0, -23.0, -36.0, -36.0, -72.0, -72.0};
    const double absolute_seconds[] = {10.0, 10.0, 60.0, 10.0, 10.0};
    assert_float_equal(integrated_loudness(&stereo, SAMPLE_RATE, absolute, absolute_seconds, 5U), -23.0, 0.1);
    const double stepped[] = {-26.0, -26.0, -20.0, -20.0, -26.0, -26.0};
    const double stepped_seconds[] = {20.0, 20.1, 20.0};
    assert_float_equal(integrated_loudness(&stereo, SAMPLE_RATE, stepped, stepped_seconds, 3U), -23.0, 0.1);
    sulfur_audio_layout surround = standard_layout(SULFUR_AUDIO_LAYOUT_5_1);
    const double five[] = {-28.0, -28.0, -24.0, -INFINITY, -30.0, -30.0};
    assert_float_equal(integrated_loudness(&surround, SAMPLE_RATE, five, twenty, 1U), -23.0, 0.1);
}

static void test_true_peak_ceiling(void **state)
{
    (void)state;
    sulfur_audio_layout layout = standard_layout(SULFUR_AUDIO_LAYOUT_7_1_4);
    const double frequencies[] = {50.0, 997.0, 11025.0, 19000.0};
    for (size_t index = 0U; index < 4U; index++) {
        sulfur_audio_limiter_desc desc = sulfur_audio_limiter_desc_default();
        sulfur_audio_limiter *limiter = NULL;
        assert_int_equal(sulfur_audio_limiter_create(&desc, 12U, SAMPLE_RATE, &limiter), SULFUR_STATUS_SUCCESS);
        sulfur_audio_loudness_meter *meter = NULL;
        assert_int_equal(sulfur_audio_loudness_meter_create(&layout, SAMPLE_RATE, &meter), SULFUR_STATUS_SUCCESS);
        static float samples[12 * 480];
        sulfur_audio_buffer_view view = {.format = {.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                                    .layout = SULFUR_AUDIO_PLANAR,
                                                    .sample_rate = SAMPLE_RATE},
                                         .frames = 480U};
        sulfur_audio_layout_fill_format(&layout, &view.format);
        for (uint64_t block = 0U; block < 200U; block++) {
            for (uint32_t channel = 0U; channel < 12U; channel++) {
                view.planes[channel] = &samples[channel * 480U];
                for (size_t frame = 0U; frame < 480U; frame++) {
                    double time = (double)(block * 480U + frame) / SAMPLE_RATE;
                    samples[channel * 480U + frame] =
                        (float)(1.8 * sin(2.0 * pi * frequencies[index] * time + 0.3 * channel));
                }
            }
            assert_int_equal(sulfur_audio_limiter_process(limiter, &view), SULFUR_STATUS_SUCCESS);
            assert_int_equal(sulfur_audio_loudness_meter_process(meter, &view), SULFUR_STATUS_SUCCESS);
        }
        sulfur_audio_loudness loudness;
        assert_int_equal(sulfur_audio_loudness_meter_get(meter, &loudness), SULFUR_STATUS_SUCCESS);
        assert_true(loudness.true_peak_dbtp <= -1.0 + 0.2);
        sulfur_audio_loudness_meter_destroy(meter);
        sulfur_audio_limiter_destroy(limiter);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_layout_table),
        cmocka_unit_test(test_channel_identity_and_lfe),
        cmocka_unit_test(test_height_downmix_equation),
        cmocka_unit_test(test_object_distance_zones),
        cmocka_unit_test(test_asymmetric_layers),
        cmocka_unit_test(test_ambisonic_indexing),
        cmocka_unit_test(test_binaural_distance_and_rotation),
        cmocka_unit_test(test_mix_linearity),
        cmocka_unit_test(test_ebu_loudness_cases),
        cmocka_unit_test(test_true_peak_ceiling),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
