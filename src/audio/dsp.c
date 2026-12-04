#include "dsp_internal.h"

#include <sulfur/math.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static sulfur_complexf *spectrum(const partitioned_convolution *convolution, sulfur_complexf *spectra,
                                 uint32_t channel, uint32_t partition)
{
    return spectra + ((size_t)channel * convolution->partitions + partition) * convolution->bins;
}

void partitioned_convolution_destroy(partitioned_convolution *convolution)
{
    if (convolution == NULL) {
        return;
    }
    free(convolution->sum);
    free(convolution->transformed);
    free(convolution->work);
    free(convolution->history);
    free(convolution->input_spectra);
    free(convolution->responses);
    free(convolution);
}

sulfur_status partitioned_convolution_create(uint32_t block_frames, size_t response_frames, uint32_t input_count,
                                             uint32_t response_count, partitioned_convolution **convolution)
{
    if (block_frames == 0U || block_frames > (UINT32_C(1) << 30U) || input_count == 0U || response_count == 0U ||
        convolution == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t size = 1U;
    while (size < 2U * block_frames) {
        size <<= 1U;
    }
    size_t partitions = response_frames / block_frames + (response_frames % block_frames != 0U ? 1U : 0U);
    if (partitions == 0U) {
        partitions = 1U;
    }
    uint32_t bins = size / 2U + 1U;
    uint32_t channels = input_count > response_count ? input_count : response_count;
    if (partitions > UINT32_MAX || partitions > SIZE_MAX / sizeof(sulfur_complexf) / bins / channels ||
        input_count > SIZE_MAX / sizeof(sulfur_complexf) / size) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    partitioned_convolution *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->block_frames = block_frames;
    created->fft_frames = size;
    created->bins = bins;
    created->partitions = (uint32_t)partitions;
    created->input_count = input_count;
    created->response_count = response_count;
    size_t spectrum_count = partitions * bins;
    created->responses = calloc(spectrum_count * response_count, sizeof(sulfur_complexf));
    created->input_spectra = calloc(spectrum_count * input_count, sizeof(sulfur_complexf));
    created->history = calloc((size_t)size * input_count, sizeof(float));
    created->work = calloc((size_t)size * input_count, sizeof(sulfur_complexf));
    created->transformed = calloc((size_t)size * input_count, sizeof(sulfur_complexf));
    created->sum = calloc(size, sizeof(sulfur_complexf));
    if (created->responses == NULL || created->input_spectra == NULL || created->history == NULL ||
        created->work == NULL || created->transformed == NULL || created->sum == NULL) {
        partitioned_convolution_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *convolution = created;
    return SULFUR_STATUS_SUCCESS;
}

void partitioned_convolution_set_response(partitioned_convolution *convolution, uint32_t response,
                                          const float *samples, size_t frames, float scale)
{
    uint32_t block = convolution->block_frames;
    for (uint32_t partition = 0U; partition < convolution->partitions; partition++) {
        memset(convolution->work, 0, (size_t)convolution->fft_frames * sizeof(*convolution->work));
        size_t first = (size_t)partition * block;
        size_t count = first >= frames ? 0U : (frames - first < block ? frames - first : block);
        for (size_t index = 0U; index < count; index++) {
            convolution->work[index].re = samples[first + index] * scale;
        }
        sulfur_fft_1d_native_f32(convolution->work, convolution->work, convolution->fft_frames, SULFUR_FFT_FORWARD);
        memcpy(spectrum(convolution, convolution->responses, response, partition), convolution->work,
               (size_t)convolution->bins * sizeof(sulfur_complexf));
    }
}

void partitioned_convolution_advance(partitioned_convolution *convolution)
{
    convolution->newest = (convolution->newest + 1U) % convolution->partitions;
}

void partitioned_convolution_push(partitioned_convolution *convolution, uint32_t input, const float *block)
{
    uint32_t size = convolution->fft_frames;
    uint32_t frames = convolution->block_frames;
    float *history = convolution->history + (size_t)input * size;
    memmove(history, history + frames, (size_t)(size - frames) * sizeof(float));
    memcpy(history + size - frames, block, (size_t)frames * sizeof(float));
    sulfur_complexf *work = convolution->work + (size_t)input * size;
    for (uint32_t index = 0U; index < size; index++) {
        work[index] = (sulfur_complexf){history[index], 0.0f};
    }
}

void partitioned_convolution_transform(partitioned_convolution *convolution, const sulfur_math_executor *executor)
{
    uint32_t size = convolution->fft_frames;
    sulfur_complexf *transformed = convolution->transformed;
    if (executor == NULL || executor->fft_f32 == NULL ||
        executor->fft_f32(executor->context, convolution->work, transformed, size, convolution->input_count,
                           SULFUR_FFT_FORWARD) != SULFUR_STATUS_SUCCESS) {
        transformed = convolution->work;
        for (uint32_t input = 0; input < convolution->input_count; ++input) {
            sulfur_complexf *work = transformed + (size_t)input * size;
            sulfur_fft_1d_native_f32(work, work, size, SULFUR_FFT_FORWARD);
        }
    }
    for (uint32_t input = 0; input < convolution->input_count; ++input) {
        memcpy(spectrum(convolution, convolution->input_spectra, input, convolution->newest),
               transformed + (size_t)input * size, (size_t)convolution->bins * sizeof(sulfur_complexf));
    }
}

void partitioned_convolution_begin_output(partitioned_convolution *convolution)
{
    memset(convolution->sum, 0, (size_t)convolution->fft_frames * sizeof(*convolution->sum));
}

void partitioned_convolution_accumulate(partitioned_convolution *convolution, uint32_t input, uint32_t response)
{
    uint32_t bins = convolution->bins;
    uint32_t partitions = convolution->partitions;
    for (uint32_t partition = 0U; partition < partitions; partition++) {
        uint32_t slot = (convolution->newest + partitions - partition) % partitions;
        const sulfur_complexf *signal = spectrum(convolution, convolution->input_spectra, input, slot);
        const sulfur_complexf *filter = spectrum(convolution, convolution->responses, response, partition);
        for (uint32_t bin = 0U; bin < bins; bin++) {
            convolution->sum[bin].re += signal[bin].re * filter[bin].re - signal[bin].im * filter[bin].im;
            convolution->sum[bin].im += signal[bin].re * filter[bin].im + signal[bin].im * filter[bin].re;
        }
    }
}

void partitioned_convolution_finish_output(partitioned_convolution *convolution, float *output)
{
    uint32_t size = convolution->fft_frames;
    uint32_t frames = convolution->block_frames;
    for (uint32_t bin = convolution->bins; bin < size; bin++) {
        convolution->sum[bin] = (sulfur_complexf){convolution->sum[size - bin].re, -convolution->sum[size - bin].im};
    }
    sulfur_fft_1d_native_f32(convolution->sum, convolution->sum, size, SULFUR_FFT_INVERSE);
    for (uint32_t index = 0U; index < frames; index++) {
        output[index] = convolution->sum[size - frames + index].re;
    }
}

biquad_coefficients biquad_compute(sulfur_audio_biquad_type type, double sample_rate, double frequency, double detune,
                                   double quality, double gain)
{
    double hertz = frequency * exp2(detune / 1200.0);
    double angle = 2.0 * SULFUR_MATH_PI_F64 * hertz / sample_rate;
    angle = angle < 1e-6 ? 1e-6 : (angle > SULFUR_MATH_PI_F64 - 1e-6 ? SULFUR_MATH_PI_F64 - 1e-6 : angle);
    double cosine = cos(angle);
    double sine = sin(angle);
    double amplitude = pow(10.0, gain / 40.0);
    double alpha = sine / (2.0 * (quality == 0.0 ? 1e-6 : quality));
    double alpha_db = sine / (2.0 * pow(10.0, quality / 20.0));
    double shelf = sine / 2.0 * sqrt(2.0);
    double root = 2.0 * shelf * sqrt(amplitude);
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;
    switch (type) {
    case SULFUR_AUDIO_BIQUAD_LOWPASS:
        b0 = (1.0 - cosine) / 2.0;
        b1 = 1.0 - cosine;
        b2 = b0;
        a0 = 1.0 + alpha_db;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha_db;
        break;
    case SULFUR_AUDIO_BIQUAD_HIGHPASS:
        b0 = (1.0 + cosine) / 2.0;
        b1 = -(1.0 + cosine);
        b2 = b0;
        a0 = 1.0 + alpha_db;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha_db;
        break;
    case SULFUR_AUDIO_BIQUAD_BANDPASS:
        b0 = alpha;
        b2 = -alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha;
        break;
    case SULFUR_AUDIO_BIQUAD_NOTCH:
        b1 = -2.0 * cosine;
        b2 = 1.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha;
        break;
    case SULFUR_AUDIO_BIQUAD_ALLPASS:
        b0 = 1.0 - alpha;
        b1 = -2.0 * cosine;
        b2 = 1.0 + alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha;
        break;
    case SULFUR_AUDIO_BIQUAD_PEAKING:
        b0 = 1.0 + alpha * amplitude;
        b1 = -2.0 * cosine;
        b2 = 1.0 - alpha * amplitude;
        a0 = 1.0 + alpha / amplitude;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha / amplitude;
        break;
    case SULFUR_AUDIO_BIQUAD_LOWSHELF:
        b0 = amplitude * ((amplitude + 1.0) - (amplitude - 1.0) * cosine + root);
        b1 = 2.0 * amplitude * ((amplitude - 1.0) - (amplitude + 1.0) * cosine);
        b2 = amplitude * ((amplitude + 1.0) - (amplitude - 1.0) * cosine - root);
        a0 = (amplitude + 1.0) + (amplitude - 1.0) * cosine + root;
        a1 = -2.0 * ((amplitude - 1.0) + (amplitude + 1.0) * cosine);
        a2 = (amplitude + 1.0) + (amplitude - 1.0) * cosine - root;
        break;
    case SULFUR_AUDIO_BIQUAD_HIGHSHELF:
        b0 = amplitude * ((amplitude + 1.0) + (amplitude - 1.0) * cosine + root);
        b1 = -2.0 * amplitude * ((amplitude - 1.0) + (amplitude + 1.0) * cosine);
        b2 = amplitude * ((amplitude + 1.0) + (amplitude - 1.0) * cosine - root);
        a0 = (amplitude + 1.0) - (amplitude - 1.0) * cosine + root;
        a1 = 2.0 * ((amplitude - 1.0) - (amplitude + 1.0) * cosine);
        a2 = (amplitude + 1.0) - (amplitude - 1.0) * cosine - root;
        break;
    }
    return (biquad_coefficients){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}
