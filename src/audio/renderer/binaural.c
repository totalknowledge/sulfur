#include "renderer_internal.h"
#include "../dsp_internal.h"

#include <sulfur/audio/ambisonics.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    BLOCK_FRAMES = RENDER_CHUNK_FRAMES,
    EARS = 2,
    MINIMUM_VIRTUAL_SPEAKERS = 50,
    VIRTUAL_SPEAKERS_PER_CHANNEL = 4,
};

struct binaural_engine {
    uint32_t channel_count;
    uint32_t filled;
    partitioned_convolution *convolution;
    float *pending_input;
    float *pending_bypass;
    float *ready_output;
};

void binaural_engine_destroy(binaural_engine *engine)
{
    if (engine == NULL) {
        return;
    }
    free(engine->ready_output);
    free(engine->pending_bypass);
    free(engine->pending_input);
    partitioned_convolution_destroy(engine->convolution);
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
    for (uint32_t response = 0U; response < channel_count * EARS; response++) {
        partitioned_convolution_set_response(engine->convolution, response,
                                             responses + (size_t)response * response_frames, response_frames, 1.0f);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status binaural_engine_create(const sulfur_audio_hrtf *hrtf, uint32_t order, binaural_engine **engine)
{
    sulfur_audio_hrtf_information info;
    sulfur_audio_hrtf_get_information(hrtf, &info);
    binaural_engine *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->channel_count = (order + 1U) * (order + 1U);
    size_t channels = created->channel_count;
    sulfur_status status = partitioned_convolution_create(BLOCK_FRAMES, info.response_frames, created->channel_count,
                                                          created->channel_count * EARS, &created->convolution);
    if (status != SULFUR_STATUS_SUCCESS) {
        binaural_engine_destroy(created);
        return status;
    }
    created->pending_input = calloc(channels * BLOCK_FRAMES, sizeof(float));
    created->pending_bypass = calloc(BLOCK_FRAMES, sizeof(float));
    created->ready_output = calloc((size_t)EARS * BLOCK_FRAMES, sizeof(float));
    float *responses = calloc(channels * EARS * info.response_frames, sizeof(float));
    if (created->pending_input == NULL || created->pending_bypass == NULL ||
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

static void convolve_block(binaural_engine *engine, const sulfur_math_executor *executor)
{
    partitioned_convolution *convolution = engine->convolution;
    partitioned_convolution_advance(convolution);
    for (uint32_t channel = 0U; channel < engine->channel_count; channel++) {
        partitioned_convolution_push(convolution, channel, engine->pending_input + (size_t)channel * BLOCK_FRAMES);
    }
    partitioned_convolution_transform(convolution, executor);
    for (uint32_t ear = 0U; ear < EARS; ear++) {
        partitioned_convolution_begin_output(convolution);
        for (uint32_t channel = 0U; channel < engine->channel_count; channel++) {
            partitioned_convolution_accumulate(convolution, channel, channel * EARS + ear);
        }
        float *output = engine->ready_output + (size_t)ear * BLOCK_FRAMES;
        partitioned_convolution_finish_output(convolution, output);
        for (uint32_t frame = 0U; frame < BLOCK_FRAMES; frame++) {
            output[frame] += engine->pending_bypass[frame];
        }
    }
}

void binaural_engine_process(binaural_engine *engine, const sulfur_math_executor *executor, float *const *field,
                             const float *bypass, size_t frames, float *left, float *right)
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
            convolve_block(engine, executor);
            engine->filled = 0U;
        }
    }
}
