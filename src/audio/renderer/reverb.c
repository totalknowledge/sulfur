#include <sulfur/audio/reverb.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { LINES = 8 };

static const double reference_rate = 48000.0;
static const double maximum_pre_delay_seconds = 0.5;
static const double minimum_size = 0.1;
static const double maximum_size = 4.0;
static const double reference_room_meters = 10.0;
static const double speed_of_sound = 343.0;
static const uint32_t line_lengths[LINES] = {1031U, 1327U, 1523U, 1871U, 2053U, 2311U, 2539U, 2789U};

typedef struct reverb_line {
    float *samples;
    uint32_t length;
    uint32_t position;
    float gain;
    float pole;
    float filtered;
} reverb_line;

struct sulfur_audio_reverb {
    sulfur_audio_reverb_description desc;
    uint32_t channel_count;
    uint32_t sample_rate;
    reverb_line lines[LINES];
    float *pre_delay;
    uint32_t pre_delay_capacity;
    uint32_t pre_delay_frames;
    uint32_t pre_delay_position;
};

static bool valid_desc(const sulfur_audio_reverb_description *desc)
{
    if (desc == NULL || !isfinite(desc->pre_delay_seconds) || desc->pre_delay_seconds < 0.0 ||
        desc->pre_delay_seconds > maximum_pre_delay_seconds || !isfinite(desc->size) || desc->size < minimum_size ||
        desc->size > maximum_size || !isfinite(desc->wet) || !isfinite(desc->dry) || desc->wet < 0.0f ||
        desc->dry < 0.0f) {
        return false;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        if (isnan(desc->decay_seconds[band]) || desc->decay_seconds[band] <= 0.0) {
            return false;
        }
    }
    return true;
}

sulfur_audio_reverb_description sulfur_audio_reverb_description_default(void)
{
    sulfur_audio_reverb_description desc = {.pre_delay_seconds = 0.02, .size = 1.0, .wet = 0.3f, .dry = 1.0f};
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        desc.decay_seconds[band] = 1.5;
    }
    return desc;
}

sulfur_status sulfur_audio_reverb_description_from_room(const double decay_seconds[SULFUR_AUDIO_ACOUSTIC_BANDS],
                                                 double volume_cubic_meters, sulfur_audio_reverb_description *desc)
{
    if (decay_seconds == NULL || desc == NULL || !isfinite(volume_cubic_meters) || volume_cubic_meters <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_reverb_description built = sulfur_audio_reverb_description_default();
    double width = cbrt(volume_cubic_meters);
    built.size = fmin(fmax(width / reference_room_meters, minimum_size), maximum_size);
    built.pre_delay_seconds = fmin(width / speed_of_sound, maximum_pre_delay_seconds);
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        built.decay_seconds[band] = decay_seconds[band];
    }
    if (!valid_desc(&built)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *desc = built;
    return SULFUR_STATUS_SUCCESS;
}

static double mean_decay(const sulfur_audio_reverb_description *desc, uint32_t first, uint32_t last)
{
    double sum = 0.0;
    for (uint32_t band = first; band <= last; band++) {
        sum += desc->decay_seconds[band];
    }
    return sum / (double)(last - first + 1U);
}

static void tune(sulfur_audio_reverb *reverb)
{
    double low = mean_decay(&reverb->desc, 0U, 2U);
    double high = mean_decay(&reverb->desc, 3U, SULFUR_AUDIO_ACOUSTIC_BANDS - 1U);
    for (uint32_t line = 0U; line < LINES; line++) {
        double seconds = (double)reverb->lines[line].length / reverb->sample_rate;
        double low_gain = isinf(low) ? 1.0 : pow(10.0, -3.0 * seconds / low);
        double high_gain = isinf(high) ? 1.0 : pow(10.0, -3.0 * seconds / high);
        reverb->lines[line].gain = (float)low_gain;
        reverb->lines[line].pole = (float)((low_gain - high_gain) / (low_gain + high_gain));
    }
    reverb->pre_delay_frames = (uint32_t)lround(reverb->desc.pre_delay_seconds * reverb->sample_rate);
}

void sulfur_audio_reverb_destroy(sulfur_audio_reverb *reverb)
{
    if (reverb == NULL) {
        return;
    }
    for (uint32_t line = 0U; line < LINES; line++) {
        free(reverb->lines[line].samples);
    }
    free(reverb->pre_delay);
    free(reverb);
}

sulfur_status sulfur_audio_reverb_create(const sulfur_audio_reverb_description *desc, uint32_t channel_count,
                                         uint32_t sample_rate, sulfur_audio_reverb **reverb)
{
    if (reverb != NULL) {
        *reverb = NULL;
    }
    if (reverb == NULL || !valid_desc(desc) || channel_count == 0U || channel_count > SULFUR_AUDIO_MAX_CHANNELS ||
        sample_rate == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_reverb *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->desc = *desc;
    created->channel_count = channel_count;
    created->sample_rate = sample_rate;
    created->pre_delay_capacity = (uint32_t)ceil(maximum_pre_delay_seconds * sample_rate) + 1U;
    created->pre_delay = calloc(created->pre_delay_capacity, sizeof(float));
    bool allocated = created->pre_delay != NULL;
    for (uint32_t line = 0U; line < LINES && allocated; line++) {
        double length = line_lengths[line] * desc->size * sample_rate / reference_rate;
        created->lines[line].length = length < 1.0 ? 1U : (uint32_t)lround(length);
        created->lines[line].samples = calloc(created->lines[line].length, sizeof(float));
        allocated = created->lines[line].samples != NULL;
    }
    if (!allocated) {
        sulfur_audio_reverb_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    tune(created);
    *reverb = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_reverb_set_description(sulfur_audio_reverb *reverb, const sulfur_audio_reverb_description *desc)
{
    if (reverb == NULL || !valid_desc(desc)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (desc->size != reverb->desc.size) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    reverb->desc = *desc;
    tune(reverb);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_reverb_get_description(const sulfur_audio_reverb *reverb, sulfur_audio_reverb_description *desc)
{
    if (reverb == NULL || desc == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *desc = reverb->desc;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_reverb_reset(sulfur_audio_reverb *reverb)
{
    if (reverb == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t line = 0U; line < LINES; line++) {
        memset(reverb->lines[line].samples, 0, reverb->lines[line].length * sizeof(float));
        reverb->lines[line].position = 0U;
        reverb->lines[line].filtered = 0.0f;
    }
    memset(reverb->pre_delay, 0, reverb->pre_delay_capacity * sizeof(float));
    reverb->pre_delay_position = 0U;
    return SULFUR_STATUS_SUCCESS;
}

static float delayed_input(sulfur_audio_reverb *reverb, float input)
{
    uint32_t capacity = reverb->pre_delay_capacity;
    reverb->pre_delay[reverb->pre_delay_position] = input;
    uint32_t read = (reverb->pre_delay_position + capacity - reverb->pre_delay_frames) % capacity;
    reverb->pre_delay_position = (reverb->pre_delay_position + 1U) % capacity;
    return reverb->pre_delay[read];
}

static void feedback(sulfur_audio_reverb *reverb, float input, float outputs[LINES])
{
    float sum = 0.0f;
    for (uint32_t line = 0U; line < LINES; line++) {
        reverb_line *state = &reverb->lines[line];
        float out = state->samples[state->position];
        state->filtered = state->gain * (1.0f - state->pole) * out + state->pole * state->filtered;
        outputs[line] = state->filtered;
        sum += outputs[line];
    }
    float reflection = 2.0f / LINES * sum;
    for (uint32_t line = 0U; line < LINES; line++) {
        reverb_line *state = &reverb->lines[line];
        state->samples[state->position] = outputs[line] - reflection + input;
        state->position = state->position + 1U == state->length ? 0U : state->position + 1U;
    }
}

sulfur_status sulfur_audio_reverb_process(sulfur_audio_reverb *reverb, const sulfur_audio_buffer_view *buffer)
{
    if (reverb == NULL || sulfur_audio_buffer_view_validate(buffer) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (buffer->format.sample_type != SULFUR_AUDIO_SAMPLE_F32 || buffer->format.layout != SULFUR_AUDIO_PLANAR ||
        buffer->format.channel_count != reverb->channel_count || buffer->format.sample_rate != reverb->sample_rate) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    float input_scale = 1.0f / (float)reverb->channel_count;
    float output_scale = reverb->desc.wet / sqrtf((float)LINES / 2.0f);
    for (size_t frame = 0U; frame < buffer->frames; frame++) {
        float mono = 0.0f;
        for (uint32_t channel = 0U; channel < reverb->channel_count; channel++) {
            mono += ((const float *)buffer->planes[channel])[frame];
        }
        float outputs[LINES];
        feedback(reverb, delayed_input(reverb, mono * input_scale), outputs);
        for (uint32_t channel = 0U; channel < reverb->channel_count; channel++) {
            float wet = 0.0f;
            for (uint32_t line = 0U; line < LINES / 2U; line++) {
                uint32_t tap = (channel + 2U * line) % LINES;
                wet += (line + channel) % 2U == 0U ? outputs[tap] : -outputs[tap];
            }
            float *plane = buffer->planes[channel];
            plane[frame] = reverb->desc.dry * plane[frame] + output_scale * wet;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
