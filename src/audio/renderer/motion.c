#include "renderer_internal.h"

#include <math.h>
#include <stdlib.h>

static const double max_delay_change_per_frame = 0.75;
enum { INTERPOLATION_MARGIN_FRAMES = 4 };

sulfur_audio_motion sulfur_audio_motion_default(void)
{
    return (sulfur_audio_motion){.speed_of_sound = 343.0, .doppler_factor = 1.0, .max_delay_seconds = 1.0};
}

sulfur_status motion_line_create(size_t max_delay_frames, motion_line *line)
{
    size_t needed = max_delay_frames + RENDER_CHUNK_FRAMES + INTERPOLATION_MARGIN_FRAMES;
    size_t capacity = 1U;
    while (capacity < needed) {
        if (capacity > SIZE_MAX / 2U) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        capacity *= 2U;
    }
    float *history = calloc(capacity, sizeof(float));
    if (history == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *line = (motion_line){.history = history, .mask = capacity - 1U};
    return SULFUR_STATUS_SUCCESS;
}

void motion_line_destroy(motion_line *line)
{
    free(line->history);
    *line = (motion_line){0};
}

void motion_line_reset(motion_line *line)
{
    line->written = 0U;
    line->delay_frames = 0.0;
    line->primed = false;
}

static float history_at(const motion_line *line, int64_t index, int64_t newest)
{
    if (index > newest) {
        index = newest;
    }
    if (index < 0 || newest - index > (int64_t)line->mask) {
        return 0.0f;
    }
    return line->history[(uint64_t)index & line->mask];
}

static float hermite(float before, float first, float second, float after, float fraction)
{
    float slope_first = 0.5f * (second - before);
    float slope_second = 0.5f * (after - first);
    float difference = first - second;
    float cubic = slope_first + slope_second + 2.0f * difference;
    float quadratic = -(difference + slope_first + cubic);
    return ((cubic * fraction + quadratic) * fraction + slope_first) * fraction + first;
}

void motion_line_process(motion_line *line, const float *input, float *output, size_t frames,
                         double target_delay_frames)
{
    uint64_t first_frame = line->written;
    for (size_t frame = 0U; frame < frames; frame++) {
        line->history[(first_frame + frame) & line->mask] = input[frame];
    }
    line->written += frames;
    double max_delay = (double)(line->mask + 1U - RENDER_CHUNK_FRAMES - INTERPOLATION_MARGIN_FRAMES);
    double target = fmin(fmax(target_delay_frames, 0.0), max_delay);
    if (!line->primed) {
        line->delay_frames = target;
        line->primed = true;
    }
    double start = line->delay_frames;
    double reach = max_delay_change_per_frame * (double)frames;
    double end = fmin(fmax(target, start - reach), start + reach);
    int64_t newest = (int64_t)line->written - 1;
    for (size_t frame = 0U; frame < frames; frame++) {
        double delay = start + (end - start) * (double)(frame + 1U) / (double)frames;
        double position = (double)(first_frame + frame) - delay;
        double whole = floor(position);
        int64_t index = (int64_t)whole;
        output[frame] = hermite(history_at(line, index - 1, newest), history_at(line, index, newest),
                                history_at(line, index + 1, newest), history_at(line, index + 2, newest),
                                (float)(position - whole));
    }
    line->delay_frames = end;
}
