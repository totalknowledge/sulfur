#include "renderer_internal.h"

#include <sulfur/audio/ambisonics.h>
#include <sulfur/math/fft.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    BLOCK_FRAMES = RENDER_CHUNK_FRAMES,
    TRANSFORM_FRAMES = 2 * RENDER_CHUNK_FRAMES,
    BINS = RENDER_CHUNK_FRAMES + 1,
    EARS = 2,
    MINIMUM_VIRTUAL_SPEAKERS = 50,
    VIRTUAL_SPEAKERS_PER_CHANNEL = 4,
};

struct binaural_engine {
    uint32_t channel_count;
    uint32_t partitions;
    uint32_t newest;
    uint32_t filled;
    sulfur_complexf *filters;
    sulfur_complexf *spectra;
    sulfur_complexf *work;
    float *previous_input;
    float *pending_input;
    float *pending_bypass;
    float *ready_output;
};

static sulfur_complexf *filter_spectrum(binaural_engine *engine, uint32_t channel, uint32_t ear, uint32_t partition)
{
    return engine->filters + (((size_t)channel * EARS + ear) * engine->partitions + partition) * BINS;
}

static sulfur_complexf *input_spectrum(binaural_engine *engine, uint32_t channel, uint32_t slot)
{
    return engine->spectra + ((size_t)channel * engine->partitions + slot) * BINS;
}

void binaural_engine_destroy(binaural_engine *engine)
{
    if (engine == NULL) {
        return;
    }
    free(engine->ready_output);
    free(engine->pending_bypass);
    free(engine->pending_input);
    free(engine->previous_input);
    free(engine->work);
    free(engine->spectra);
    free(engine->filters);
    free(engine);
}

static sulfur_status design_filters(binaural_engine *engine, const sulfur_audio_hrtf *hrtf, uint32_t order,
                                    uint32_t response_frames, float *responses)
{
    uint32_t channel_count = engine->channel_count;
    uint32_t speakers = VIRTUAL_SPEAKERS_PER_CHANNEL * channel_count;
    if (speakers < MINIMUM_VIRTUAL_SPEAKERS) {
        speakers = MINIMUM_VIRTUAL_SPEAKERS;
    }
    float left[SULFUR_AUDIO_HRIR_MAX_FRAMES];
    float right[SULFUR_AUDIO_HRIR_MAX_FRAMES];
    uint32_t design_points = speakers / 2U;
    for (uint32_t speaker = 0U; speaker < speakers; speaker++) {
        uint32_t point = speaker / 2U;
        double azimuth = 0.0;
        double elevation = 0.0;
        design_direction(point, design_points, &azimuth, &elevation);
        if (speaker % 2U == 1U) {
            azimuth = -azimuth;
        }
        sulfur_status status = sulfur_audio_hrtf_interpolate(hrtf, azimuth, elevation, left, right, response_frames);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        float harmonics[SULFUR_AUDIO_MAX_CHANNELS];
        sulfur_audio_ambisonics_encode(order, SULFUR_AUDIO_AMBISONICS_SN3D, azimuth, elevation, harmonics);
        for (uint32_t channel = 0U; channel < channel_count; channel++) {
            uint32_t band = (uint32_t)floor(sqrt((double)channel));
            float weight = (float)(2U * band + 1U) * harmonics[channel] / (float)speakers;
            float *channel_left = responses + ((size_t)channel * EARS) * response_frames;
            float *channel_right = channel_left + response_frames;
            for (uint32_t frame = 0U; frame < response_frames; frame++) {
                channel_left[frame] += weight * left[frame];
                channel_right[frame] += weight * right[frame];
            }
        }
    }
    for (uint32_t channel = 0U; channel < channel_count; channel++) {
        for (uint32_t ear = 0U; ear < EARS; ear++) {
            const float *response = responses + ((size_t)channel * EARS + ear) * response_frames;
            for (uint32_t partition = 0U; partition < engine->partitions; partition++) {
                for (uint32_t frame = 0U; frame < TRANSFORM_FRAMES; frame++) {
                    uint32_t source = partition * BLOCK_FRAMES + frame;
                    float value = frame < BLOCK_FRAMES && source < response_frames ? response[source] : 0.0f;
                    engine->work[frame] = (sulfur_complexf){value, 0.0f};
                }
                sulfur_fft_1d_native_f32(engine->work, engine->work, TRANSFORM_FRAMES, SULFUR_FFT_FORWARD);
                memcpy(filter_spectrum(engine, channel, ear, partition), engine->work, BINS * sizeof(sulfur_complexf));
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status binaural_engine_create(const sulfur_audio_hrtf *hrtf, uint32_t order, binaural_engine **engine)
{
    sulfur_audio_hrtf_info info;
    sulfur_audio_hrtf_get_info(hrtf, &info);
    binaural_engine *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->channel_count = (order + 1U) * (order + 1U);
    created->partitions = (info.response_frames + BLOCK_FRAMES - 1U) / BLOCK_FRAMES;
    size_t channels = created->channel_count;
    created->filters = calloc(channels * EARS * created->partitions * BINS, sizeof(sulfur_complexf));
    created->spectra = calloc(channels * created->partitions * BINS, sizeof(sulfur_complexf));
    created->work = calloc(TRANSFORM_FRAMES, sizeof(sulfur_complexf));
    created->previous_input = calloc(channels * BLOCK_FRAMES, sizeof(float));
    created->pending_input = calloc(channels * BLOCK_FRAMES, sizeof(float));
    created->pending_bypass = calloc(BLOCK_FRAMES, sizeof(float));
    created->ready_output = calloc((size_t)EARS * BLOCK_FRAMES, sizeof(float));
    float *responses = calloc(channels * EARS * info.response_frames, sizeof(float));
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (created->filters == NULL || created->spectra == NULL || created->work == NULL ||
        created->previous_input == NULL || created->pending_input == NULL || created->pending_bypass == NULL ||
        created->ready_output == NULL || responses == NULL) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
    } else {
        status = design_filters(created, hrtf, order, info.response_frames, responses);
    }
    free(responses);
    if (status != SULFUR_STATUS_SUCCESS) {
        binaural_engine_destroy(created);
        return status;
    }
    *engine = created;
    return SULFUR_STATUS_SUCCESS;
}

static void convolve_block(binaural_engine *engine)
{
    engine->newest = (engine->newest + 1U) % engine->partitions;
    for (uint32_t channel = 0U; channel < engine->channel_count; channel++) {
        float *previous = engine->previous_input + (size_t)channel * BLOCK_FRAMES;
        const float *current = engine->pending_input + (size_t)channel * BLOCK_FRAMES;
        for (uint32_t frame = 0U; frame < BLOCK_FRAMES; frame++) {
            engine->work[frame] = (sulfur_complexf){previous[frame], 0.0f};
            engine->work[BLOCK_FRAMES + frame] = (sulfur_complexf){current[frame], 0.0f};
        }
        memcpy(previous, current, BLOCK_FRAMES * sizeof(float));
        sulfur_fft_1d_native_f32(engine->work, engine->work, TRANSFORM_FRAMES, SULFUR_FFT_FORWARD);
        memcpy(input_spectrum(engine, channel, engine->newest), engine->work, BINS * sizeof(sulfur_complexf));
    }
    for (uint32_t ear = 0U; ear < EARS; ear++) {
        memset(engine->work, 0, TRANSFORM_FRAMES * sizeof(sulfur_complexf));
        for (uint32_t channel = 0U; channel < engine->channel_count; channel++) {
            for (uint32_t partition = 0U; partition < engine->partitions; partition++) {
                uint32_t slot = (engine->newest + engine->partitions - partition) % engine->partitions;
                const sulfur_complexf *input = input_spectrum(engine, channel, slot);
                const sulfur_complexf *filter = filter_spectrum(engine, channel, ear, partition);
                for (uint32_t bin = 0U; bin < BINS; bin++) {
                    engine->work[bin].re += input[bin].re * filter[bin].re - input[bin].im * filter[bin].im;
                    engine->work[bin].im += input[bin].re * filter[bin].im + input[bin].im * filter[bin].re;
                }
            }
        }
        for (uint32_t bin = BINS; bin < TRANSFORM_FRAMES; bin++) {
            engine->work[bin] = (sulfur_complexf){engine->work[TRANSFORM_FRAMES - bin].re,
                                                  -engine->work[TRANSFORM_FRAMES - bin].im};
        }
        sulfur_fft_1d_native_f32(engine->work, engine->work, TRANSFORM_FRAMES, SULFUR_FFT_INVERSE);
        float *output = engine->ready_output + (size_t)ear * BLOCK_FRAMES;
        for (uint32_t frame = 0U; frame < BLOCK_FRAMES; frame++) {
            output[frame] = engine->work[BLOCK_FRAMES + frame].re + engine->pending_bypass[frame];
        }
    }
}

void binaural_engine_process(binaural_engine *engine, float *const *field, const float *bypass, size_t frames,
                             float *left, float *right)
{
    size_t done = 0U;
    while (done < frames) {
        size_t span = BLOCK_FRAMES - engine->filled;
        if (span > frames - done) {
            span = frames - done;
        }
        for (uint32_t channel = 0U; channel < engine->channel_count; channel++) {
            memcpy(engine->pending_input + (size_t)channel * BLOCK_FRAMES + engine->filled, field[channel] + done,
                   span * sizeof(float));
        }
        memcpy(engine->pending_bypass + engine->filled, bypass + done, span * sizeof(float));
        memcpy(left + done, engine->ready_output + engine->filled, span * sizeof(float));
        memcpy(right + done, engine->ready_output + BLOCK_FRAMES + engine->filled, span * sizeof(float));
        engine->filled += (uint32_t)span;
        done += span;
        if (engine->filled == BLOCK_FRAMES) {
            convolve_block(engine);
            engine->filled = 0U;
        }
    }
}
