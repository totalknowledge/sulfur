#include <sulfur/audio/acoustics.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>

static const double sabine_constant = 0.161;
static const double lowest_band_hertz = 125.0;

typedef struct preset_table {
    float absorption[SULFUR_AUDIO_ACOUSTIC_BANDS];
    float scattering;
    float transmission;
} preset_table;

static const preset_table presets[] = {
    [SULFUR_AUDIO_ACOUSTIC_CONCRETE] = {{0.01f, 0.02f, 0.04f, 0.06f, 0.08f, 0.10f}, 0.10f, 0.0f},
    [SULFUR_AUDIO_ACOUSTIC_BRICK] = {{0.03f, 0.03f, 0.03f, 0.04f, 0.05f, 0.07f}, 0.20f, 0.0f},
    [SULFUR_AUDIO_ACOUSTIC_PLASTER] = {{0.013f, 0.015f, 0.02f, 0.03f, 0.04f, 0.05f}, 0.10f, 0.0f},
    [SULFUR_AUDIO_ACOUSTIC_WOOD_FLOOR] = {{0.15f, 0.11f, 0.10f, 0.07f, 0.06f, 0.07f}, 0.10f, 0.0f},
    [SULFUR_AUDIO_ACOUSTIC_GLASS] = {{0.35f, 0.25f, 0.18f, 0.12f, 0.07f, 0.04f}, 0.05f, 0.02f},
    [SULFUR_AUDIO_ACOUSTIC_CARPET] = {{0.02f, 0.06f, 0.14f, 0.37f, 0.60f, 0.65f}, 0.20f, 0.0f},
    [SULFUR_AUDIO_ACOUSTIC_CURTAIN] = {{0.14f, 0.35f, 0.55f, 0.72f, 0.70f, 0.65f}, 0.50f, 0.0f},
    [SULFUR_AUDIO_ACOUSTIC_CEILING_TILE] = {{0.50f, 0.70f, 0.60f, 0.70f, 0.70f, 0.50f}, 0.30f, 0.0f},
};

static bool unit_interval(float value)
{
    return isfinite(value) && value >= 0.0f && value <= 1.0f;
}

sulfur_status sulfur_audio_acoustic_band_frequency(uint32_t band, double *hertz)
{
    if (hertz == NULL || band >= SULFUR_AUDIO_ACOUSTIC_BANDS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *hertz = lowest_band_hertz * exp2((double)band);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_audio_acoustic_material sulfur_audio_acoustic_material_default(void)
{
    sulfur_audio_acoustic_material material = {0};
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        material.absorption[band] = 0.1f;
    }
    return material;
}

sulfur_status sulfur_audio_acoustic_material_validate(const sulfur_audio_acoustic_material *material)
{
    if (material == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        if (!unit_interval(material->absorption[band]) || !unit_interval(material->scattering[band]) ||
            !unit_interval(material->transmission[band]) ||
            material->transmission[band] > material->absorption[band]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_acoustic_material_get_preset(sulfur_audio_acoustic_preset preset,
                                                        sulfur_audio_acoustic_material *material)
{
    if (material == NULL || preset < SULFUR_AUDIO_ACOUSTIC_CONCRETE || preset > SULFUR_AUDIO_ACOUSTIC_CEILING_TILE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const preset_table *table = &presets[preset];
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        material->absorption[band] = table->absorption[band];
        material->scattering[band] = table->scattering;
        material->transmission[band] = table->transmission;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_acoustic_material_from_coefficients(float absorption, float diffuse, float refraction,
                                                               float specular,
                                                               sulfur_audio_acoustic_material *material)
{
    if (material == NULL || !unit_interval(absorption) || !unit_interval(diffuse) || !unit_interval(refraction) ||
        !unit_interval(specular) || absorption + diffuse + refraction + specular > 1.0f + 1e-6f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float reflected = diffuse + specular;
    float total = absorption + refraction + reflected;
    float lost = total > 0.0f ? (absorption + refraction) / total : 0.0f;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        material->absorption[band] = lost;
        material->transmission[band] = total > 0.0f ? refraction / total : 0.0f;
        material->scattering[band] = reflected > 0.0f ? diffuse / reflected : 0.0f;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_acoustic_material_reflect(const sulfur_audio_acoustic_material *material,
                                                     sulfur_audio_acoustic_reflection *reflection)
{
    if (reflection == NULL || sulfur_audio_acoustic_material_validate(material) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        float reflected = 1.0f - material->absorption[band];
        reflection->specular[band] = sqrtf(reflected * (1.0f - material->scattering[band]));
        reflection->diffuse[band] = sqrtf(reflected * material->scattering[band]);
        reflection->transmitted[band] = sqrtf(material->transmission[band]);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_acoustic_reverberation_time(const sulfur_audio_acoustic_surface *surfaces, size_t count,
                                                       double volume, sulfur_audio_reverberation_formula formula,
                                                       double seconds[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    if (surfaces == NULL || count == 0U || seconds == NULL || !isfinite(volume) || volume <= 0.0 ||
        (formula != SULFUR_AUDIO_REVERBERATION_SABINE && formula != SULFUR_AUDIO_REVERBERATION_EYRING)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double total_area = 0.0;
    double absorption_area[SULFUR_AUDIO_ACOUSTIC_BANDS] = {0.0};
    for (size_t index = 0U; index < count; index++) {
        if (!isfinite(surfaces[index].area) || surfaces[index].area < 0.0 ||
            sulfur_audio_acoustic_material_validate(&surfaces[index].material) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        total_area += surfaces[index].area;
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            absorption_area[band] += surfaces[index].area * surfaces[index].material.absorption[band];
        }
    }
    if (total_area <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        double absorbing = absorption_area[band];
        if (formula == SULFUR_AUDIO_REVERBERATION_EYRING) {
            double mean = absorbing / total_area;
            absorbing = mean >= 1.0 ? INFINITY : -total_area * log1p(-mean);
        }
        seconds[band] = absorbing > 0.0 ? sabine_constant * volume / absorbing : INFINITY;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_medium(const sulfur_audio_acoustic_medium *medium)
{
    return medium != NULL && isfinite(medium->speed_of_sound) && medium->speed_of_sound > 0.0 &&
           isfinite(medium->density) && medium->density > 0.0;
}

sulfur_status sulfur_audio_acoustic_refract(const sulfur_audio_acoustic_medium *incident,
                                            const sulfur_audio_acoustic_medium *transmitted, double incident_angle,
                                            sulfur_audio_acoustic_refraction *refraction)
{
    if (refraction == NULL || !valid_medium(incident) || !valid_medium(transmitted) || !isfinite(incident_angle) ||
        incident_angle < 0.0 || incident_angle >= (SULFUR_MATH_PI_F64 / 2.0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double sine = sin(incident_angle) * transmitted->speed_of_sound / incident->speed_of_sound;
    if (sine >= 1.0) {
        *refraction = (sulfur_audio_acoustic_refraction){.refracted_angle = (SULFUR_MATH_PI_F64 / 2.0),
                                                         .transmitted = 0.0,
                                                         .reflected = 1.0,
                                                         .total_reflection = true};
        return SULFUR_STATUS_SUCCESS;
    }
    double refracted = asin(sine);
    double incident_impedance = incident->density * incident->speed_of_sound;
    double transmitted_impedance = transmitted->density * transmitted->speed_of_sound;
    double incident_cosine = cos(incident_angle);
    double refracted_cosine = cos(refracted);
    double denominator = transmitted_impedance * incident_cosine + incident_impedance * refracted_cosine;
    double share = 4.0 * incident_impedance * transmitted_impedance * incident_cosine * refracted_cosine /
                   (denominator * denominator);
    *refraction = (sulfur_audio_acoustic_refraction){.refracted_angle = refracted,
                                                     .transmitted = share,
                                                     .reflected = 1.0 - share,
                                                     .total_reflection = false};
    return SULFUR_STATUS_SUCCESS;
}

static const double maximum_barrier_decibels = 24.0;
static const double shadow_boundary_fresnel = -0.1916;

sulfur_status sulfur_audio_acoustic_path_difference(sulfur_vec3d source, sulfur_vec3d edge, sulfur_vec3d listener,
                                                    double *difference)
{
    if (difference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double value = sulfur_vec3d_distance(source, edge) + sulfur_vec3d_distance(edge, listener) -
                   sulfur_vec3d_distance(source, listener);
    if (!isfinite(value)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *difference = value;
    return SULFUR_STATUS_SUCCESS;
}

static double barrier_decibels(double fresnel)
{
    if (fresnel <= shadow_boundary_fresnel) {
        return 0.0;
    }
    if (fresnel < 0.0) {
        double root = sqrt(-2.0 * SULFUR_MATH_PI_F64 * fresnel);
        return fmax(0.0, 5.0 + 20.0 * log10(root / tan(root)));
    }
    return fmin(10.0 * log10(3.0 + 20.0 * fresnel), maximum_barrier_decibels);
}

sulfur_status sulfur_audio_acoustic_diffraction(double path_difference, double speed_of_sound,
                                                float gains[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    if (gains == NULL || !isfinite(path_difference) || !isfinite(speed_of_sound) || speed_of_sound <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        double hertz = lowest_band_hertz * exp2((double)band);
        double fresnel = 2.0 * path_difference * hertz / speed_of_sound;
        gains[band] = (float)pow(10.0, -barrier_decibels(fresnel) / 20.0);
    }
    return SULFUR_STATUS_SUCCESS;
}
