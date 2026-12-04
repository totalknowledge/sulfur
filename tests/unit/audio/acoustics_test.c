#include <sulfur/audio/acoustics.h>
#include <sulfur/audio/physical.h>
#include <sulfur/math.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <cmocka.h>

static void test_bands_and_presets(void **state)
{
    (void)state;
    double hertz = 0.0;
    assert_int_equal(sulfur_audio_acoustic_band_frequency(0U, &hertz), SULFUR_STATUS_SUCCESS);
    assert_float_equal(hertz, 125.0, 1e-9);
    assert_int_equal(sulfur_audio_acoustic_band_frequency(5U, &hertz), SULFUR_STATUS_SUCCESS);
    assert_float_equal(hertz, 4000.0, 1e-9);
    assert_int_equal(sulfur_audio_acoustic_band_frequency(SULFUR_AUDIO_ACOUSTIC_BANDS, &hertz),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    sulfur_audio_acoustic_material material = sulfur_audio_acoustic_material_default();
    assert_int_equal(sulfur_audio_acoustic_material_validate(&material), SULFUR_STATUS_SUCCESS);
    for (int preset = SULFUR_AUDIO_ACOUSTIC_CONCRETE; preset <= SULFUR_AUDIO_ACOUSTIC_CEILING_TILE; preset++) {
        assert_int_equal(sulfur_audio_acoustic_material_get_preset((sulfur_audio_acoustic_preset)preset, &material),
                         SULFUR_STATUS_SUCCESS);
        assert_int_equal(sulfur_audio_acoustic_material_validate(&material), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_audio_acoustic_material_get_preset(SULFUR_AUDIO_ACOUSTIC_CARPET, &material),
                     SULFUR_STATUS_SUCCESS);
    assert_true(material.absorption[5] > material.absorption[0]);
    assert_int_equal(sulfur_audio_acoustic_material_get_preset((sulfur_audio_acoustic_preset)0, &material),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    material = sulfur_audio_acoustic_material_default();
    material.absorption[2] = 1.5f;
    assert_int_equal(sulfur_audio_acoustic_material_validate(&material), SULFUR_STATUS_INVALID_ARGUMENT);
    material = sulfur_audio_acoustic_material_default();
    material.transmission[1] = 0.5f;
    assert_int_equal(sulfur_audio_acoustic_material_validate(&material), SULFUR_STATUS_INVALID_ARGUMENT);
    material.transmission[1] = NAN;
    assert_int_equal(sulfur_audio_acoustic_material_validate(&material), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_reflection_energy(void **state)
{
    (void)state;
    sulfur_audio_acoustic_material material;
    assert_int_equal(sulfur_audio_acoustic_material_from_coefficients(0.2f, 0.3f, 0.1f, 0.4f, &material),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(material.absorption[0], 0.3f, 1e-6);
    assert_float_equal(material.transmission[0], 0.1f, 1e-6);
    assert_float_equal(material.scattering[0], 3.0f / 7.0f, 1e-6);
    sulfur_audio_acoustic_reflection reflection;
    assert_int_equal(sulfur_audio_acoustic_material_reflect(&material, &reflection), SULFUR_STATUS_SUCCESS);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_float_equal(reflection.specular[band] * reflection.specular[band], 0.4f, 1e-6);
        assert_float_equal(reflection.diffuse[band] * reflection.diffuse[band], 0.3f, 1e-6);
        assert_float_equal(reflection.transmitted[band] * reflection.transmitted[band], 0.1f, 1e-6);
    }
    assert_int_equal(sulfur_audio_acoustic_material_from_coefficients(0.5f, 0.5f, 0.5f, 0.0f, &material),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_acoustic_material_from_coefficients(-0.1f, 0.5f, 0.0f, 0.0f, &material),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_acoustic_material_reflect(NULL, &reflection), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_reverberation_time(void **state)
{
    (void)state;
    sulfur_audio_acoustic_surface room[2];
    room[0].material = sulfur_audio_acoustic_material_default();
    room[0].area = 100.0;
    assert_int_equal(sulfur_audio_acoustic_material_get_preset(SULFUR_AUDIO_ACOUSTIC_CARPET, &room[1].material),
                     SULFUR_STATUS_SUCCESS);
    room[1].area = 50.0;
    double sabine[SULFUR_AUDIO_ACOUSTIC_BANDS];
    double eyring[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(room, 2U, 200.0, SULFUR_AUDIO_REVERBERATION_SABINE,
                                                              sabine),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(room, 2U, 200.0, SULFUR_AUDIO_REVERBERATION_EYRING,
                                                              eyring),
                     SULFUR_STATUS_SUCCESS);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        double absorbing = 100.0 * 0.1 + 50.0 * room[1].material.absorption[band];
        assert_float_equal(sabine[band], 0.161 * 200.0 / absorbing, 1e-5);
        double mean = absorbing / 150.0;
        assert_float_equal(eyring[band], 0.161 * 200.0 / (-150.0 * log(1.0 - mean)), 1e-5);
        assert_true(eyring[band] < sabine[band]);
    }
    assert_true(sabine[5] < sabine[0]);

    sulfur_audio_acoustic_surface reflective = {.material = {0}, .area = 10.0};
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(&reflective, 1U, 10.0,
                                                              SULFUR_AUDIO_REVERBERATION_SABINE, sabine),
                     SULFUR_STATUS_SUCCESS);
    assert_true(isinf(sabine[0]));
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(room, 2U, 0.0, SULFUR_AUDIO_REVERBERATION_SABINE,
                                                              sabine),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(room, 0U, 200.0, SULFUR_AUDIO_REVERBERATION_SABINE,
                                                              sabine),
                     SULFUR_STATUS_INVALID_ARGUMENT);
    assert_int_equal(sulfur_audio_acoustic_reverberation_time(room, 2U, 200.0,
                                                              (sulfur_audio_reverberation_formula)0, sabine),
                     SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_refraction(void **state)
{
    (void)state;
    const sulfur_audio_acoustic_medium air = {343.0, 1.204};
    const sulfur_audio_acoustic_medium water = {1481.0, 998.0};
    sulfur_audio_acoustic_refraction result;
    assert_int_equal(sulfur_audio_acoustic_refract(&air, &air, 0.6, &result), SULFUR_STATUS_SUCCESS);
    assert_float_equal(result.refracted_angle, 0.6, 1e-12);
    assert_float_equal(result.transmitted, 1.0, 1e-12);
    assert_int_equal(sulfur_audio_acoustic_refract(&air, &water, 0.0, &result), SULFUR_STATUS_SUCCESS);
    double air_impedance = 343.0 * 1.204;
    double water_impedance = 1481.0 * 998.0;
    double expected = 4.0 * air_impedance * water_impedance /
                      ((air_impedance + water_impedance) * (air_impedance + water_impedance));
    assert_float_equal(result.transmitted, expected, 1e-12);
    assert_float_equal(result.reflected + result.transmitted, 1.0, 1e-12);
    assert_int_equal(sulfur_audio_acoustic_refract(&air, &water, 0.2, &result), SULFUR_STATUS_SUCCESS);
    assert_float_equal(sin(result.refracted_angle) / 1481.0, sin(0.2) / 343.0, 1e-12);
    assert_int_equal(sulfur_audio_acoustic_refract(&air, &water, 0.5, &result), SULFUR_STATUS_SUCCESS);
    assert_true(result.total_reflection);
    assert_float_equal(result.transmitted, 0.0, 0.0);
    assert_int_equal(sulfur_audio_acoustic_refract(&air, &water, 2.0, &result), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_diffraction(void **state)
{
    (void)state;
    double difference = 0.0;
    assert_int_equal(sulfur_audio_acoustic_path_difference((sulfur_vec3d){-3.0, 0.0, 0.0}, (sulfur_vec3d){0.0, 4.0, 0.0},
                                                           (sulfur_vec3d){3.0, 0.0, 0.0}, &difference),
                     SULFUR_STATUS_SUCCESS);
    assert_float_equal(difference, 4.0, 1e-12);
    float gains[SULFUR_AUDIO_ACOUSTIC_BANDS];
    assert_int_equal(sulfur_audio_acoustic_diffraction(0.1, 343.0, gains), SULFUR_STATUS_SUCCESS);
    double fresnel = 2.0 * 0.1 * 125.0 / 343.0;
    assert_float_equal(gains[0], pow(10.0, -10.0 * log10(3.0 + 20.0 * fresnel) / 20.0), 1e-6);
    for (uint32_t band = 1U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        assert_true(gains[band] < gains[band - 1U]);
    }
    assert_int_equal(sulfur_audio_acoustic_diffraction(100.0, 343.0, gains), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[5], pow(10.0, -24.0 / 20.0), 1e-6);
    assert_int_equal(sulfur_audio_acoustic_diffraction(0.0, 343.0, gains), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], pow(10.0, -10.0 * log10(3.0) / 20.0), 1e-6);
    assert_int_equal(sulfur_audio_acoustic_diffraction(-1.0, 343.0, gains), SULFUR_STATUS_SUCCESS);
    assert_float_equal(gains[0], 1.0f, 0.0f);
    assert_int_equal(sulfur_audio_acoustic_diffraction(0.1, 0.0, gains), SULFUR_STATUS_INVALID_ARGUMENT);
}

static void test_physical_bodies(void **state)
{
    (void)state;
    sulfur_elastic_material steel;
    assert_int_equal(sulfur_elastic_material_get_preset(SULFUR_ELASTIC_STEEL, &steel), SULFUR_STATUS_SUCCESS);
    sulfur_audio_physical_body plate = {.mode_count = 4U};
    assert_int_equal(sulfur_vibration_modes_plate(&steel, 1.0, 1.0, 0.002, plate.mode_count, plate.modes),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_physical_body_validate(&plate), SULFUR_STATUS_SUCCESS);
    plate.mode_count = SULFUR_AUDIO_PHYSICAL_MAX_MODES + 1U;
    assert_int_equal(sulfur_audio_physical_body_validate(&plate), SULFUR_STATUS_INVALID_ARGUMENT);
    plate.mode_count = 4U;
    plate.modes[0].decay_seconds = 0.0;
    assert_int_equal(sulfur_audio_physical_body_validate(&plate), SULFUR_STATUS_INVALID_ARGUMENT);
}

enum { PHYSICAL_RATE = 48000, PHYSICAL_FRAMES = 4800 };

static sulfur_audio_format physical_format(void)
{
    return (sulfur_audio_format){.sample_type = SULFUR_AUDIO_SAMPLE_F32,
                                 .layout = SULFUR_AUDIO_PLANAR,
                                 .sample_rate = PHYSICAL_RATE,
                                 .channel_count = 1U,
                                 .channels = {SULFUR_AUDIO_CHANNEL_FRONT_CENTER}};
}

static void render_physical(sulfur_audio_physical_synth *synth, uint64_t frame, float *samples, size_t frames)
{
    sulfur_audio_buffer_view view = {.format = physical_format(), .planes = {samples}, .frames = frames};
    assert_int_equal(sulfur_audio_physical_synth_render(synth, frame, &view), SULFUR_STATUS_SUCCESS);
}

static double window_peak(const float *samples, size_t first, size_t last)
{
    double peak = 0.0;
    for (size_t index = first; index < last; index++) {
        peak = fmax(peak, fabs(samples[index]));
    }
    return peak;
}

static void test_physical_synthesis(void **state)
{
    (void)state;
    sulfur_audio_physical_body bell = {.mode_count = 1U, .modes = {{.frequency = 1000.0, .decay_seconds = 0.5,
                                                                     .amplitude = 1.0}}};
    sulfur_audio_format format = physical_format();
    sulfur_audio_physical_synth *synth = NULL;
    assert_int_equal(sulfur_audio_physical_synth_create(&format, 2U, 4U, &synth), SULFUR_STATUS_SUCCESS);
    sulfur_audio_physical_impact tap = {.speed = 1.0, .contact_seconds = 0.0, .gain = 1.0f};
    assert_int_equal(sulfur_audio_physical_synth_strike(synth, 100U, &bell, &tap), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_physical_synth_strike(synth, 50U, &bell, &tap), SULFUR_STATUS_INVALID_RANGE);
    static float samples[PHYSICAL_FRAMES * 30];
    render_physical(synth, 0U, samples, PHYSICAL_FRAMES * 3U);
    assert_float_equal(window_peak(samples, 0U, 100U), 0.0, 0.0);
    size_t crossings = 0U;
    for (size_t index = 101U; index < 4900U; index++) {
        crossings += samples[index - 1U] < 0.0f && samples[index] >= 0.0f ? 1U : 0U;
    }
    assert_true(crossings >= 99U && crossings <= 101U);
    double early = window_peak(samples, 100U, 2500U);
    double late = window_peak(samples, 100U + 12000U, 2500U + 12000U);
    assert_float_equal(early, 1.0, 0.02);
    assert_float_equal(late / early, pow(10.0, -3.0 * 0.25 / 0.5), 0.003);
    size_t active = 0U;
    assert_int_equal(sulfur_audio_physical_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 1U);
    render_physical(synth, PHYSICAL_FRAMES * 3U, samples, PHYSICAL_FRAMES * 30U);
    assert_int_equal(sulfur_audio_physical_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 0U);

    sulfur_audio_physical_impact soft = {.speed = 1.0, .contact_seconds = 0.0015, .gain = 1.0f};
    uint64_t later = PHYSICAL_FRAMES * 33U;
    assert_int_equal(sulfur_audio_physical_synth_strike(synth, later, &bell, &soft), SULFUR_STATUS_SUCCESS);
    render_physical(synth, later, samples, PHYSICAL_FRAMES);
    assert_true(window_peak(samples, 0U, PHYSICAL_FRAMES) < 1e-6);

    sulfur_audio_physical_scrape drag = {.speed = 0.5, .roughness_meters = 0.001, .seconds = 0.05, .gain = 1.0f};
    later += PHYSICAL_FRAMES;
    assert_int_equal(sulfur_audio_physical_synth_scrape(synth, later, &bell, &drag), SULFUR_STATUS_SUCCESS);
    sulfur_audio_sound *sound = NULL;
    assert_int_equal(sulfur_audio_sound_create_generator(&format, sulfur_audio_physical_synth_generate, synth, &sound),
                     SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_audio_sound_start(sound, 0U), SULFUR_STATUS_SUCCESS);
    sulfur_audio_buffer_view view = {.format = format, .planes = {samples}, .frames = PHYSICAL_FRAMES};
    assert_int_equal(sulfur_audio_sound_render(sound, later, &view), SULFUR_STATUS_SUCCESS);
    assert_true(window_peak(samples, 0U, PHYSICAL_FRAMES) > 1e-4);
    sulfur_audio_sound_destroy(sound);

    sulfur_audio_physical_synth_reset(synth);
    for (uint64_t index = 0U; index < 4U; index++) {
        assert_int_equal(sulfur_audio_physical_synth_strike(synth, index, &bell, &tap), SULFUR_STATUS_SUCCESS);
    }
    assert_int_equal(sulfur_audio_physical_synth_strike(synth, 9U, &bell, &tap), SULFUR_STATUS_RESOURCE_BUSY);
    render_physical(synth, 0U, samples, 16U);
    assert_int_equal(sulfur_audio_physical_synth_active_voices(synth, &active), SULFUR_STATUS_SUCCESS);
    assert_int_equal(active, 2U);
    sulfur_audio_format stereo = format;
    stereo.channel_count = 2U;
    stereo.channels[1] = SULFUR_AUDIO_CHANNEL_FRONT_RIGHT;
    stereo.channels[0] = SULFUR_AUDIO_CHANNEL_FRONT_LEFT;
    float right[16];
    sulfur_audio_buffer_view wide = {.format = stereo, .planes = {samples, right}, .frames = 16U};
    assert_int_equal(sulfur_audio_physical_synth_render(synth, 16U, &wide), SULFUR_STATUS_UNSUPPORTED);
    sulfur_audio_physical_impact reversed = {.speed = -1.0, .gain = 1.0f};
    assert_int_equal(sulfur_audio_physical_synth_strike(synth, 20U, &bell, &reversed), SULFUR_STATUS_INVALID_ARGUMENT);
    drag.roughness_meters = 0.0;
    assert_int_equal(sulfur_audio_physical_synth_scrape(synth, 20U, &bell, &drag), SULFUR_STATUS_INVALID_ARGUMENT);
    sulfur_audio_physical_synth_destroy(synth);
    sulfur_audio_physical_synth *rejected = NULL;
    assert_int_equal(sulfur_audio_physical_synth_create(&format, 0U, 4U, &rejected), SULFUR_STATUS_INVALID_ARGUMENT);
    assert_null(rejected);
}

static void test_acoustic_wave(void **state)
{
    (void)state;
    float impulse[25] = {[12] = 1.0f};
    float step[25];
    assert_int_equal(sulfur_acoustic_wave_2d_f32(NULL, impulse, impulse, step, 5U, 5U,
                                                1.0f, 1.0f, 1.0f, 0.25f, 1U, SULFUR_HEAT_BC_DIRICHLET),
                     SULFUR_STATUS_SUCCESS);
    for (size_t index = 0; index < 25U; ++index) {
        float expected = index == 12U ? 0.75f :
            (index == 7U || index == 11U || index == 13U || index == 17U ? 0.0625f : 0.0f);
        assert_float_equal(step[index], expected, 0.0f);
    }
    assert_int_equal(sulfur_acoustic_wave_2d_f32(NULL, impulse, impulse, impulse, 5U, 5U,
                                                1.0f, 1.0f, 1.0f, 0.25f, 1U, SULFUR_HEAT_BC_DIRICHLET),
                     SULFUR_STATUS_SUCCESS);
    assert_memory_equal(impulse, step, sizeof(step));
    assert_int_equal(sulfur_acoustic_wave_2d_f32(NULL, impulse, impulse, step, 5U, 5U,
                                                1.0f, 1.0f, 1.0f, 1.0f, 1U, SULFUR_HEAT_BC_DIRICHLET),
                     SULFUR_STATUS_INVALID_ARGUMENT);

    enum { WIDTH = 129, HEIGHT = 131, STEPS = 64 };
    static double current[WIDTH * HEIGHT];
    static double cpu[WIDTH * HEIGHT];
    static double actual[WIDTH * HEIGHT];
    current[(HEIGHT / 2U) * WIDTH + WIDTH / 2U] = 1.0;
    sulfur_math_context *math = NULL;
    assert_int_equal(sulfur_math_context_create(&math), SULFUR_STATUS_SUCCESS);
    assert_int_equal(sulfur_acoustic_wave_2d_f64(NULL, current, current, cpu, WIDTH, HEIGHT,
                                                343.0, 1.0, 1.0, 0.001, STEPS, SULFUR_HEAT_BC_NEUMANN),
                     SULFUR_STATUS_SUCCESS);
    bool scheduled = false;
    for (size_t attempt = 0U; attempt < 6U && !scheduled; ++attempt) {
        assert_int_equal(sulfur_acoustic_wave_2d_f64(math, current, current, actual, WIDTH, HEIGHT,
                                                    343.0, 1.0, 1.0, 0.001, STEPS, SULFUR_HEAT_BC_NEUMANN),
                         SULFUR_STATUS_SUCCESS);
        for (size_t index = 0U; index < WIDTH * HEIGHT; ++index) {
            assert_float_equal(actual[index], cpu[index], 1e-10);
        }
        sulfur_math_diagnostics diagnostics;
        assert_int_equal(sulfur_math_last_diagnostics(math, &diagnostics), SULFUR_STATUS_SUCCESS);
        scheduled = diagnostics.path == SULFUR_MATH_EXECUTION_SCHEDULED;
        if (scheduled) {
            assert_int_equal(diagnostics.dispatches, STEPS);
            printf("Wave stencil: %llu dispatches in %.3f ms on Vulkan\n",
                   (unsigned long long)diagnostics.dispatches, diagnostics.compute_device_seconds * 1000.0);
        }
    }
    if (getenv("SULFUR_TEST_AUDIO_VULKAN") != NULL) {
        assert_true(scheduled);
    }
    sulfur_math_context_destroy(math);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_bands_and_presets),
        cmocka_unit_test(test_reflection_energy),
        cmocka_unit_test(test_reverberation_time),
        cmocka_unit_test(test_refraction),
        cmocka_unit_test(test_diffraction),
        cmocka_unit_test(test_physical_bodies),
        cmocka_unit_test(test_physical_synthesis),
        cmocka_unit_test(test_acoustic_wave),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
