#include <sulfur/audio/acoustics.h>

#include <math.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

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

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_bands_and_presets),
        cmocka_unit_test(test_reflection_energy),
        cmocka_unit_test(test_reverberation_time),
        cmocka_unit_test(test_refraction),
        cmocka_unit_test(test_diffraction),
    };
    return cmocka_run_group_tests(tests, NULL, NULL);
}
