#include <sulfur/audio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    ZERO_CROSSINGS = 8,
    TABLE_STEPS_PER_CROSSING = 512,
    TABLE_SIZE = ZERO_CROSSINGS * TABLE_STEPS_PER_CROSSING + 2,
    RESAMPLER_CHUNK_FRAMES = 256,
};

struct sulfur_audio_resampler {
    sulfur_audio_format input_format;
    uint32_t output_rate;
    double rate_ratio;
    double step;
    size_t widest_half;
    sulfur_audio_buffer *history;
    sulfur_audio_buffer_view history_view;
    size_t history_capacity;
    size_t history_frames;
    double position;
    sulfur_audio_buffer *produced;
    sulfur_audio_buffer_view produced_view;
    float table[TABLE_SIZE];
};

static void fill_kernel_table(float *table)
{
    const double pi = 3.14159265358979323846;
    for (size_t index = 0U; index < TABLE_SIZE; index++) {
        double distance = (double)index / TABLE_STEPS_PER_CROSSING;
        if (distance >= ZERO_CROSSINGS) {
            table[index] = 0.0f;
            continue;
        }
        double sinc = index == 0U ? 1.0 : sin(pi * distance) / (pi * distance);
        double phase = pi * (distance / ZERO_CROSSINGS + 1.0);
        double blackman = 0.42 - 0.5 * cos(phase) + 0.08 * cos(2.0 * phase);
        table[index] = (float)(sinc * blackman);
    }
}

static double kernel_at(const sulfur_audio_resampler *resampler, double distance)
{
    double scaled = fabs(distance) * TABLE_STEPS_PER_CROSSING;
    size_t index = (size_t)scaled;
    if (index >= ZERO_CROSSINGS * TABLE_STEPS_PER_CROSSING) {
        return 0.0;
    }
    double fraction = scaled - (double)index;
    return resampler->table[index] + fraction * (resampler->table[index + 1U] - resampler->table[index]);
}

static size_t half_width(double step)
{
    double cutoff = step > 1.0 ? 1.0 / step : 1.0;
    return (size_t)ceil(ZERO_CROSSINGS / cutoff);
}

static sulfur_status create_planar_buffer(const sulfur_audio_format *source, uint32_t sample_rate, size_t frames,
                                          sulfur_audio_buffer **buffer, sulfur_audio_buffer_view *view)
{
    sulfur_audio_format format = *source;
    format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    format.layout = SULFUR_AUDIO_PLANAR;
    format.sample_rate = sample_rate;
    sulfur_status status = sulfur_audio_buffer_create(&format, frames, buffer);
    if (status == SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_get_view(*buffer, view);
    }
    return status;
}

sulfur_status sulfur_audio_resampler_create(const sulfur_audio_format *input, uint32_t output_rate,
                                            sulfur_audio_resampler **resampler)
{
    if (resampler != NULL) {
        *resampler = NULL;
    }
    if (input == NULL || resampler == NULL || output_rate == 0U ||
        sulfur_audio_format_validate(input) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double rate_ratio = (double)input->sample_rate / output_rate;
    if (rate_ratio * SULFUR_AUDIO_MAX_PITCH > 64.0 || rate_ratio < 1.0 / 64.0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_resampler *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->widest_half = half_width(rate_ratio * SULFUR_AUDIO_MAX_PITCH) + 1U;
    created->history_capacity = 2U * created->widest_half + RESAMPLER_CHUNK_FRAMES;
    sulfur_status status = create_planar_buffer(input, input->sample_rate, created->history_capacity,
                                                &created->history, &created->history_view);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = create_planar_buffer(input, output_rate, RESAMPLER_CHUNK_FRAMES, &created->produced,
                                      &created->produced_view);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_buffer_destroy(created->history);
        free(created);
        return status;
    }
    created->input_format = *input;
    created->output_rate = output_rate;
    created->rate_ratio = rate_ratio;
    created->step = rate_ratio;
    fill_kernel_table(created->table);
    sulfur_audio_resampler_reset(created);
    *resampler = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_resampler_destroy(sulfur_audio_resampler *resampler)
{
    if (resampler == NULL) {
        return;
    }
    sulfur_audio_buffer_destroy(resampler->history);
    sulfur_audio_buffer_destroy(resampler->produced);
    free(resampler);
}

sulfur_status sulfur_audio_resampler_set_pitch(sulfur_audio_resampler *resampler, float pitch)
{
    if (resampler == NULL || !isfinite(pitch) || pitch <= 0.0f || pitch > SULFUR_AUDIO_MAX_PITCH) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    resampler->step = resampler->rate_ratio * pitch;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_resampler_reset(sulfur_audio_resampler *resampler)
{
    if (resampler == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_buffer_view_silence(&resampler->history_view);
    resampler->history_frames = resampler->widest_half;
    resampler->position = (double)resampler->widest_half;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_resampler_latency(const sulfur_audio_resampler *resampler, size_t *input_frames)
{
    if (resampler == NULL || input_frames == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *input_frames = half_width(resampler->step);
    return SULFUR_STATUS_SUCCESS;
}

static bool same_channels(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    return first->channel_count == second->channel_count &&
           memcmp(first->channels, second->channels, first->channel_count * sizeof(first->channels[0])) == 0;
}

static void discard_consumed_history(sulfur_audio_resampler *resampler)
{
    size_t keep_from = (size_t)resampler->position;
    if (keep_from <= resampler->widest_half) {
        return;
    }
    size_t dropped = keep_from - resampler->widest_half;
    if (dropped > resampler->history_frames) {
        dropped = resampler->history_frames;
    }
    for (uint32_t channel = 0U; channel < resampler->input_format.channel_count; channel++) {
        float *samples = resampler->history_view.planes[channel];
        memmove(samples, samples + dropped, (resampler->history_frames - dropped) * sizeof(float));
    }
    resampler->history_frames -= dropped;
    resampler->position -= (double)dropped;
}

static sulfur_status append_input(sulfur_audio_resampler *resampler, const sulfur_audio_buffer_view *input,
                                  size_t first_frame, size_t *appended)
{
    discard_consumed_history(resampler);
    size_t space = resampler->history_capacity - resampler->history_frames;
    size_t remaining = input->frames - first_frame;
    size_t frames = remaining < space ? remaining : space;
    sulfur_audio_buffer_view from;
    sulfur_audio_buffer_view to;
    sulfur_status status = sulfur_audio_buffer_view_slice(input, first_frame, frames, &from);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_slice(&resampler->history_view, resampler->history_frames, frames, &to);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_convert(&from, &to);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        resampler->history_frames += frames;
        *appended = frames;
    }
    return status;
}

static void interpolate_frame(sulfur_audio_resampler *resampler, size_t output_index)
{
    double cutoff = resampler->step > 1.0 ? 1.0 / resampler->step : 1.0;
    size_t half = half_width(resampler->step);
    size_t center = (size_t)resampler->position;
    double weights_total = 0.0;
    for (size_t index = center + 1U - half; index <= center + half; index++) {
        weights_total += kernel_at(resampler, (resampler->position - (double)index) * cutoff);
    }
    for (uint32_t channel = 0U; channel < resampler->input_format.channel_count; channel++) {
        const float *history = resampler->history_view.planes[channel];
        double sum = 0.0;
        for (size_t index = center + 1U - half; index <= center + half; index++) {
            sum += history[index] * kernel_at(resampler, (resampler->position - (double)index) * cutoff);
        }
        float *produced = resampler->produced_view.planes[channel];
        produced[output_index] = (float)(sum / weights_total);
    }
}

static sulfur_status flush_produced(sulfur_audio_resampler *resampler, const sulfur_audio_buffer_view *output,
                                    size_t first_frame, size_t frames)
{
    sulfur_audio_buffer_view from;
    sulfur_audio_buffer_view to;
    sulfur_audio_buffer_view_slice(&resampler->produced_view, 0U, frames, &from);
    sulfur_status status = sulfur_audio_buffer_view_slice(output, first_frame, frames, &to);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_view_convert(&from, &to);
    }
    return status;
}

sulfur_status sulfur_audio_resampler_process(sulfur_audio_resampler *resampler, const sulfur_audio_buffer_view *input,
                                             size_t *input_consumed, const sulfur_audio_buffer_view *output,
                                             size_t *output_produced)
{
    if (input_consumed != NULL) {
        *input_consumed = 0U;
    }
    if (output_produced != NULL) {
        *output_produced = 0U;
    }
    if (resampler == NULL || input_consumed == NULL || output == NULL || output_produced == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(output);
    if (status == SULFUR_STATUS_SUCCESS && input != NULL) {
        status = sulfur_audio_buffer_view_validate(input);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (output->format.sample_rate != resampler->output_rate ||
        !same_channels(&output->format, &resampler->input_format) ||
        (input != NULL && (input->format.sample_rate != resampler->input_format.sample_rate ||
                           !same_channels(&input->format, &resampler->input_format)))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    size_t consumed = 0U;
    size_t produced = 0U;
    size_t pending = 0U;
    while (produced + pending < output->frames) {
        size_t needed = (size_t)resampler->position + half_width(resampler->step) + 1U;
        if (needed > resampler->history_frames) {
            if (input == NULL || consumed == input->frames) {
                break;
            }
            size_t appended = 0U;
            status = append_input(resampler, input, consumed, &appended);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            consumed += appended;
            continue;
        }
        interpolate_frame(resampler, pending++);
        resampler->position += resampler->step;
        if (pending == RESAMPLER_CHUNK_FRAMES) {
            status = flush_produced(resampler, output, produced, pending);
            produced += pending;
            pending = 0U;
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
    }
    if (pending > 0U && status == SULFUR_STATUS_SUCCESS) {
        status = flush_produced(resampler, output, produced, pending);
        produced += pending;
    }
    *input_consumed = consumed;
    *output_produced = produced;
    return status;
}
