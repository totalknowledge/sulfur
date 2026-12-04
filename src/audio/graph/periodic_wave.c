#include "graph_internal.h"

#include <math.h>
#include <stdlib.h>

enum {
    WAVE_TABLE_SIZE = 2048,
    WAVE_TABLE_STRIDE = WAVE_TABLE_SIZE + 1,
    WAVE_MAX_HARMONICS = WAVE_TABLE_SIZE / 2,
};

struct sulfur_audio_periodic_wave {
    atomic_size_t references;
    uint32_t top_harmonic;
    uint32_t table_count;
    float *tables;
};

static const double pi = 3.14159265358979323846264338327950288;
static const double two_pi = 2.0 * 3.14159265358979323846264338327950288;

static void fill_table(float *table, const float *real, const float *imaginary, uint32_t harmonics)
{
    double samples[WAVE_TABLE_SIZE] = {0.0};
    for (uint32_t harmonic = 1U; harmonic <= harmonics; harmonic++) {
        double cosine = real != NULL ? real[harmonic] : 0.0;
        double sine = imaginary != NULL ? imaginary[harmonic] : 0.0;
        if (cosine == 0.0 && sine == 0.0) {
            continue;
        }
        double step_cos = cos(two_pi * harmonic / WAVE_TABLE_SIZE);
        double step_sin = sin(two_pi * harmonic / WAVE_TABLE_SIZE);
        double phase_cos = 1.0;
        double phase_sin = 0.0;
        for (uint32_t index = 0U; index < WAVE_TABLE_SIZE; index++) {
            samples[index] += cosine * phase_cos + sine * phase_sin;
            double next_cos = phase_cos * step_cos - phase_sin * step_sin;
            phase_sin = phase_sin * step_cos + phase_cos * step_sin;
            phase_cos = next_cos;
        }
    }
    for (uint32_t index = 0U; index < WAVE_TABLE_SIZE; index++) {
        table[index] = (float)samples[index];
    }
    table[WAVE_TABLE_SIZE] = table[0];
}

sulfur_status sulfur_audio_periodic_wave_create(const float *real, const float *imaginary, size_t count,
                                                bool normalize, sulfur_audio_periodic_wave **wave)
{
    if (wave != NULL) {
        *wave = NULL;
    }
    if (wave == NULL || count < 2U || (real == NULL && imaginary == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < count; index++) {
        if ((real != NULL && !isfinite(real[index])) || (imaginary != NULL && !isfinite(imaginary[index]))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    uint32_t top = count - 1U > WAVE_MAX_HARMONICS ? WAVE_MAX_HARMONICS : (uint32_t)(count - 1U);
    uint32_t table_count = 1U;
    while ((top >> table_count) > 0U) {
        table_count++;
    }
    sulfur_audio_periodic_wave *created = calloc(1, sizeof(*created));
    float *tables = calloc((size_t)table_count * WAVE_TABLE_STRIDE, sizeof(float));
    if (created == NULL || tables == NULL) {
        free(tables);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (uint32_t table = 0U; table < table_count; table++) {
        fill_table(tables + (size_t)table * WAVE_TABLE_STRIDE, real, imaginary, top >> table);
    }
    if (normalize) {
        float peak = 0.0f;
        for (uint32_t index = 0U; index < WAVE_TABLE_SIZE; index++) {
            peak = fabsf(tables[index]) > peak ? fabsf(tables[index]) : peak;
        }
        float scale = peak > 0.0f ? 1.0f / peak : 1.0f;
        for (size_t index = 0U; index < (size_t)table_count * WAVE_TABLE_STRIDE; index++) {
            tables[index] *= scale;
        }
    }
    atomic_init(&created->references, 1U);
    created->top_harmonic = top;
    created->table_count = table_count;
    created->tables = tables;
    *wave = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_periodic_wave_retain(const sulfur_audio_periodic_wave *wave,
                                                sulfur_audio_periodic_wave **reference)
{
    if (wave == NULL || reference == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_periodic_wave *shared = (sulfur_audio_periodic_wave *)wave;
    size_t count = atomic_load_explicit(&shared->references, memory_order_relaxed);
    do {
        if (count == SIZE_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    } while (!atomic_compare_exchange_weak_explicit(&shared->references, &count, count + 1U, memory_order_relaxed,
                                                    memory_order_relaxed));
    *reference = shared;
    return SULFUR_STATUS_SUCCESS;
}

void graph_release_wave(void *wave)
{
    sulfur_audio_periodic_wave_destroy(wave);
}

void sulfur_audio_periodic_wave_destroy(sulfur_audio_periodic_wave *wave)
{
    if (wave == NULL || atomic_fetch_sub_explicit(&wave->references, 1U, memory_order_acq_rel) != 1U) {
        return;
    }
    free(wave->tables);
    free(wave);
}

float graph_wave_sample(const sulfur_audio_periodic_wave *wave, double phase, double cycles_per_frame)
{
    double allowed = cycles_per_frame > 0.0 ? 0.5 / cycles_per_frame : (double)wave->top_harmonic;
    uint32_t table = 0U;
    while (table + 1U < wave->table_count && (double)(wave->top_harmonic >> table) > allowed) {
        table++;
    }
    const float *samples = wave->tables + (size_t)table * WAVE_TABLE_STRIDE;
    double position = phase * WAVE_TABLE_SIZE;
    uint32_t index = (uint32_t)position;
    index = index >= WAVE_TABLE_SIZE ? WAVE_TABLE_SIZE - 1U : index;
    float fraction = (float)(position - index);
    return samples[index] + (samples[index + 1U] - samples[index]) * fraction;
}

sulfur_status graph_wave_builtin(sulfur_audio_oscillator_type type, sulfur_audio_periodic_wave **wave)
{
    float coefficients[WAVE_MAX_HARMONICS + 1];
    for (uint32_t harmonic = 1U; harmonic <= WAVE_MAX_HARMONICS; harmonic++) {
        double scale = 2.0 / (pi * harmonic);
        switch (type) {
        case SULFUR_AUDIO_OSCILLATOR_SQUARE:
            coefficients[harmonic] = (float)(harmonic % 2U == 1U ? 2.0 * scale : 0.0);
            break;
        case SULFUR_AUDIO_OSCILLATOR_SAWTOOTH:
            coefficients[harmonic] = (float)(harmonic % 2U == 1U ? scale : -scale);
            break;
        default:
            coefficients[harmonic] = (float)(8.0 * sin(pi * harmonic / 2.0) / ((pi * harmonic) * (pi * harmonic)));
            break;
        }
    }
    coefficients[0] = 0.0f;
    return sulfur_audio_periodic_wave_create(NULL, coefficients, WAVE_MAX_HARMONICS + 1U, true, wave);
}
