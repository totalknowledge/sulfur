#ifndef SULFUR_AUDIO_DSP_INTERNAL_H
#define SULFUR_AUDIO_DSP_INTERNAL_H

#include <sulfur/audio/graph.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/fft.h>
#include <sulfur/status.h>

#include <math.h>
#include <stddef.h>
#include <stdint.h>

typedef struct biquad_coefficients {
    double b0;
    double b1;
    double b2;
    double a1;
    double a2;
} biquad_coefficients;

typedef struct biquad_history {
    double input1;
    double input2;
    double output1;
    double output2;
} biquad_history;

static inline double biquad_step(const biquad_coefficients *coefficients, biquad_history *history, double input)
{
    double result = coefficients->b0 * input + coefficients->b1 * history->input1 +
                    coefficients->b2 * history->input2 - coefficients->a1 * history->output1 -
                    coefficients->a2 * history->output2;
    if (!isfinite(result) || fabs(result) < 1e-30) {
        result = 0.0;
    }
    history->input2 = history->input1;
    history->input1 = input;
    history->output2 = history->output1;
    history->output1 = result;
    return result;
}

biquad_coefficients biquad_compute(sulfur_audio_biquad_type type, double sample_rate, double frequency, double detune,
                                   double quality, double gain);

typedef struct partitioned_convolution {
    uint32_t block_frames;
    uint32_t fft_frames;
    uint32_t bins;
    uint32_t partitions;
    uint32_t input_count;
    uint32_t response_count;
    uint32_t newest;
    sulfur_complexf *responses;
    sulfur_complexf *input_spectra;
    float *history;
    sulfur_complexf *work;
    sulfur_complexf *transformed;
    sulfur_complexf *sum;
} partitioned_convolution;

sulfur_status partitioned_convolution_create(uint32_t block_frames, size_t response_frames, uint32_t input_count,
                                             uint32_t response_count, partitioned_convolution **convolution);
void partitioned_convolution_destroy(partitioned_convolution *convolution);
void partitioned_convolution_set_response(partitioned_convolution *convolution, uint32_t response,
                                          const float *samples, size_t frames, float scale);
void partitioned_convolution_advance(partitioned_convolution *convolution);
void partitioned_convolution_push(partitioned_convolution *convolution, uint32_t input, const float *block);
void partitioned_convolution_transform(partitioned_convolution *convolution, const sulfur_math_executor *executor);
void partitioned_convolution_begin_output(partitioned_convolution *convolution);
void partitioned_convolution_accumulate(partitioned_convolution *convolution, uint32_t input, uint32_t response);
void partitioned_convolution_finish_output(partitioned_convolution *convolution, float *output);

#endif
