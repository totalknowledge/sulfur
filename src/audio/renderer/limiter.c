#include "renderer_internal.h"

#include <sulfur/audio/post.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const double maximum_lookahead_seconds = 0.05;
static const double maximum_release_seconds = 10.0;

struct sulfur_audio_limiter {
    sulfur_audio_limiter_description desc;
    uint32_t channel_count;
    float threshold;
    double release_step;
    true_peak_filter peak_filter;
    true_peak_history peak_history[SULFUR_AUDIO_MAX_CHANNELS];
    size_t lookahead_frames;
    size_t delay_frames;
    float *delay_line;
    size_t delay_position;
    float *window_values;
    uint64_t *window_frames;
    size_t window_head;
    size_t window_length;
    float *average_values;
    size_t average_position;
    double average_sum;
    double envelope;
    uint64_t frame;
};

sulfur_audio_limiter_description sulfur_audio_limiter_description_default(void)
{
    return (sulfur_audio_limiter_description){.threshold_dbtp = -1.0, .release_seconds = 0.05, .lookahead_seconds = 0.002};
}

void sulfur_audio_limiter_destroy(sulfur_audio_limiter *limiter)
{
    if (limiter == NULL) {
        return;
    }
    free(limiter->average_values);
    free(limiter->window_frames);
    free(limiter->window_values);
    free(limiter->delay_line);
    free(limiter);
}

bool limiter_desc_valid(const sulfur_audio_limiter_description *desc)
{
    return desc != NULL && isfinite(desc->threshold_dbtp) && desc->threshold_dbtp <= 0.0 &&
           desc->threshold_dbtp >= -60.0 && isfinite(desc->release_seconds) && desc->release_seconds > 0.0 &&
           desc->release_seconds <= maximum_release_seconds && isfinite(desc->lookahead_seconds) &&
           desc->lookahead_seconds > 0.0 && desc->lookahead_seconds <= maximum_lookahead_seconds;
}

sulfur_status sulfur_audio_limiter_create(const sulfur_audio_limiter_description *desc, uint32_t channel_count,
                                          uint32_t sample_rate, sulfur_audio_limiter **limiter)
{
    if (limiter != NULL) {
        *limiter = NULL;
    }
    if (limiter == NULL || !limiter_desc_valid(desc) || channel_count == 0U ||
        channel_count > SULFUR_AUDIO_MAX_CHANNELS || sample_rate == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_limiter *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->desc = *desc;
    created->channel_count = channel_count;
    created->threshold = (float)pow(10.0, desc->threshold_dbtp / 20.0);
    created->release_step = 1.0 - exp(-1.0 / (desc->release_seconds * sample_rate));
    created->lookahead_frames = (size_t)ceil(desc->lookahead_seconds * sample_rate);
    created->delay_frames = created->lookahead_frames + TRUE_PEAK_DELAY_FRAMES;
    created->delay_line = calloc((size_t)channel_count * created->delay_frames, sizeof(float));
    created->window_values = calloc(created->lookahead_frames + 1U, sizeof(float));
    created->window_frames = calloc(created->lookahead_frames + 1U, sizeof(uint64_t));
    created->average_values = calloc(created->lookahead_frames, sizeof(float));
    if (created->delay_line == NULL || created->window_values == NULL || created->window_frames == NULL ||
        created->average_values == NULL) {
        sulfur_audio_limiter_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    for (size_t index = 0U; index < created->lookahead_frames; index++) {
        created->average_values[index] = 1.0f;
    }
    created->average_sum = (double)created->lookahead_frames;
    created->envelope = 1.0;
    true_peak_filter_init(&created->peak_filter);
    *limiter = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_limiter_latency(const sulfur_audio_limiter *limiter, size_t *frames)
{
    if (limiter == NULL || frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *frames = limiter->delay_frames;
    return SULFUR_STATUS_SUCCESS;
}

static float window_minimum(sulfur_audio_limiter *limiter, float required)
{
    size_t capacity = limiter->lookahead_frames + 1U;
    while (limiter->window_length > 0U) {
        size_t last = (limiter->window_head + limiter->window_length - 1U) % capacity;
        if (limiter->window_values[last] < required) {
            break;
        }
        limiter->window_length--;
    }
    size_t slot = (limiter->window_head + limiter->window_length) % capacity;
    limiter->window_values[slot] = required;
    limiter->window_frames[slot] = limiter->frame;
    limiter->window_length++;
    while (limiter->frame - limiter->window_frames[limiter->window_head] > limiter->lookahead_frames) {
        limiter->window_head = (limiter->window_head + 1U) % capacity;
        limiter->window_length--;
    }
    return limiter->window_values[limiter->window_head];
}

static float smoothed_gain(sulfur_audio_limiter *limiter, float minimum)
{
    limiter->average_sum += (double)minimum - limiter->average_values[limiter->average_position];
    limiter->average_values[limiter->average_position] = minimum;
    limiter->average_position = (limiter->average_position + 1U) % limiter->lookahead_frames;
    double target = fmin(limiter->average_sum / (double)limiter->lookahead_frames, 1.0);
    if (target < limiter->envelope) {
        limiter->envelope = target;
    } else {
        limiter->envelope += (target - limiter->envelope) * limiter->release_step;
    }
    return (float)limiter->envelope;
}

static void limit_frame(sulfur_audio_limiter *limiter, float *const *planes, size_t frame)
{
    float peak = 0.0f;
    for (uint32_t channel = 0U; channel < limiter->channel_count; channel++) {
        peak = fmaxf(peak, true_peak_push(&limiter->peak_filter, &limiter->peak_history[channel],
                                          planes[channel][frame]));
    }
    float required = peak > limiter->threshold ? limiter->threshold / peak : 1.0f;
    float gain = smoothed_gain(limiter, window_minimum(limiter, required));
    for (uint32_t channel = 0U; channel < limiter->channel_count; channel++) {
        float *delayed = limiter->delay_line + (size_t)channel * limiter->delay_frames + limiter->delay_position;
        float incoming = planes[channel][frame];
        planes[channel][frame] = *delayed * gain;
        *delayed = incoming;
    }
    limiter->delay_position = (limiter->delay_position + 1U) % limiter->delay_frames;
    limiter->frame++;
}

sulfur_status limiter_process_planes(sulfur_audio_limiter *limiter, float *const *planes, size_t frames)
{
    for (size_t frame = 0U; frame < frames; frame++) {
        limit_frame(limiter, planes, frame);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_limiter_process(sulfur_audio_limiter *limiter, const sulfur_audio_buffer_view *samples)
{
    if (limiter == NULL || sulfur_audio_buffer_view_validate(samples) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (samples->format.channel_count != limiter->channel_count ||
        samples->format.sample_type != SULFUR_AUDIO_SAMPLE_F32 || samples->format.layout != SULFUR_AUDIO_PLANAR) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return limiter_process_planes(limiter, (float *const *)samples->planes, samples->frames);
}

sulfur_status sulfur_audio_limiter_gain_reduction(const sulfur_audio_limiter *limiter, double *decibels)
{
    if (limiter == NULL || decibels == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *decibels = -20.0 * log10(limiter->envelope);
    return SULFUR_STATUS_SUCCESS;
}
