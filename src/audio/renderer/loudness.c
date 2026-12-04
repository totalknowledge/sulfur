#include "renderer_internal.h"

#include <sulfur/audio/post.h>
#include <sulfur/math/arithmetic.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    SUBBLOCKS_PER_MOMENTARY = 4,
    SUBBLOCKS_PER_SHORT_TERM = 30,
    HISTOGRAM_BINS = 800,
};

static const double loudness_offset = -0.691;
static const double absolute_gate_lufs = -70.0;
static const double relative_gate_lu = -10.0;
static const double histogram_floor_lufs = -70.0;
static const double histogram_step_lu = 0.1;
static const double subblock_seconds = 0.1;
static const double surround_weight = 1.41;
static const double silence_lufs = -INFINITY;

typedef struct biquad {
    double b0, b1, b2, a1, a2;
} biquad;

typedef struct biquad_state {
    double input1, input2, output1, output2;
} biquad_state;

typedef struct meter_channel {
    double weight;
    biquad_state shelf;
    biquad_state high_pass;
    true_peak_history peak_history;
} meter_channel;

struct sulfur_audio_loudness_meter {
    sulfur_audio_layout layout;
    uint32_t sample_rate;
    uint32_t channel_count;
    biquad shelf;
    biquad high_pass;
    true_peak_filter peak_filter;
    meter_channel channels[SULFUR_AUDIO_MAX_CHANNELS];
    float *converted;
    size_t subblock_frames;
    size_t subblock_filled;
    double subblock_energy;
    double subblocks[SUBBLOCKS_PER_SHORT_TERM];
    uint32_t subblock_count;
    uint32_t newest_subblock;
    double histogram_energy[HISTOGRAM_BINS];
    uint64_t histogram_count[HISTOGRAM_BINS];
    double sample_peak;
    double true_peak;
    uint64_t frames;
};

static const double pi = SULFUR_MATH_PI_F64;

void true_peak_filter_init(true_peak_filter *filter)
{
    for (uint32_t phase = 1U; phase < TRUE_PEAK_PHASES; phase++) {
        double sum = 0.0;
        double taps[TRUE_PEAK_TAPS];
        for (uint32_t tap = 0U; tap < TRUE_PEAK_TAPS; tap++) {
            double offset = (double)(TRUE_PEAK_DELAY_FRAMES - 1) - (double)tap + (double)phase / TRUE_PEAK_PHASES;
            double sinc = offset == 0.0 ? 1.0 : sin(pi * offset) / (pi * offset);
            double window = 0.5 + 0.5 * cos(pi * offset / TRUE_PEAK_DELAY_FRAMES);
            taps[tap] = sinc * window;
            sum += taps[tap];
        }
        for (uint32_t tap = 0U; tap < TRUE_PEAK_TAPS; tap++) {
            filter->taps[phase - 1U][tap] = (float)(taps[tap] / sum);
        }
    }
}

float true_peak_push(const true_peak_filter *filter, true_peak_history *history, float sample)
{
    memmove(history->samples, history->samples + 1, (TRUE_PEAK_TAPS - 1U) * sizeof(float));
    history->samples[TRUE_PEAK_TAPS - 1U] = sample;
    float peak = fabsf(history->samples[TRUE_PEAK_DELAY_FRAMES - 1U]);
    for (uint32_t phase = 0U; phase < TRUE_PEAK_PHASES - 1U; phase++) {
        float value = 0.0f;
        for (uint32_t tap = 0U; tap < TRUE_PEAK_TAPS; tap++) {
            value += filter->taps[phase][tap] * history->samples[tap];
        }
        peak = fmaxf(peak, fabsf(value));
    }
    return peak;
}

static biquad shelving_filter(uint32_t sample_rate)
{
    const double centre = 1681.974450955533;
    const double gain_db = 3.999843853973347;
    const double quality = 0.7071752369554196;
    double k = tan(pi * centre / sample_rate);
    double high = pow(10.0, gain_db / 20.0);
    double band = pow(high, 0.4996667741545416);
    double denominator = 1.0 + k / quality + k * k;
    return (biquad){
        .b0 = (high + band * k / quality + k * k) / denominator,
        .b1 = 2.0 * (k * k - high) / denominator,
        .b2 = (high - band * k / quality + k * k) / denominator,
        .a1 = 2.0 * (k * k - 1.0) / denominator,
        .a2 = (1.0 - k / quality + k * k) / denominator,
    };
}

static biquad revised_low_frequency_filter(uint32_t sample_rate)
{
    const double centre = 38.13547087602444;
    const double quality = 0.5003270373238773;
    double k = tan(pi * centre / sample_rate);
    double denominator = 1.0 + k / quality + k * k;
    return (biquad){
        .b0 = 1.0,
        .b1 = -2.0,
        .b2 = 1.0,
        .a1 = 2.0 * (k * k - 1.0) / denominator,
        .a2 = (1.0 - k / quality + k * k) / denominator,
    };
}

static double filter_sample(const biquad *filter, biquad_state *state, double input)
{
    double output = filter->b0 * input + filter->b1 * state->input1 + filter->b2 * state->input2 -
                    filter->a1 * state->output1 - filter->a2 * state->output2;
    state->input2 = state->input1;
    state->input1 = input;
    state->output2 = state->output1;
    state->output1 = output;
    return output;
}

static double channel_weight(const sulfur_audio_speaker *speaker)
{
    if (sulfur_audio_layout_is_low_frequency(speaker)) {
        return 0.0;
    }
    double azimuth = fabs(fmod(speaker->azimuth_degrees + 540.0, 360.0) - 180.0);
    if (fabs(speaker->elevation_degrees) < 30.0 && azimuth >= 60.0 && azimuth <= 120.0) {
        return surround_weight;
    }
    return 1.0;
}

sulfur_status sulfur_audio_loudness_meter_reset(sulfur_audio_loudness_meter *meter)
{
    if (meter == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t channel = 0U; channel < meter->channel_count; channel++) {
        meter->channels[channel] = (meter_channel){.weight = channel_weight(&meter->layout.speakers[channel])};
    }
    meter->subblock_filled = 0U;
    meter->subblock_energy = 0.0;
    meter->subblock_count = 0U;
    meter->newest_subblock = 0U;
    memset(meter->subblocks, 0, sizeof(meter->subblocks));
    memset(meter->histogram_energy, 0, sizeof(meter->histogram_energy));
    memset(meter->histogram_count, 0, sizeof(meter->histogram_count));
    meter->sample_peak = 0.0;
    meter->true_peak = 0.0;
    meter->frames = 0U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_loudness_meter_create(const sulfur_audio_layout *layout, uint32_t sample_rate,
                                                 sulfur_audio_loudness_meter **meter)
{
    if (meter != NULL) {
        *meter = NULL;
    }
    if (meter == NULL || sample_rate < 8000U || sulfur_audio_layout_validate(layout) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_loudness_meter *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->converted = calloc((size_t)layout->speaker_count * RENDER_CHUNK_FRAMES, sizeof(float));
    if (created->converted == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->layout = *layout;
    created->sample_rate = sample_rate;
    created->channel_count = layout->speaker_count;
    created->shelf = shelving_filter(sample_rate);
    created->high_pass = revised_low_frequency_filter(sample_rate);
    created->subblock_frames = (size_t)llround(subblock_seconds * sample_rate);
    true_peak_filter_init(&created->peak_filter);
    sulfur_audio_loudness_meter_reset(created);
    *meter = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_loudness_meter_destroy(sulfur_audio_loudness_meter *meter)
{
    if (meter == NULL) {
        return;
    }
    free(meter->converted);
    free(meter);
}

static double lufs_of(double energy)
{
    return energy > 0.0 ? loudness_offset + 10.0 * log10(energy) : silence_lufs;
}

static double window_energy(const sulfur_audio_loudness_meter *meter, uint32_t subblocks)
{
    if (meter->subblock_count < subblocks) {
        return 0.0;
    }
    double sum = 0.0;
    for (uint32_t step = 0U; step < subblocks; step++) {
        sum += meter->subblocks[(meter->newest_subblock + SUBBLOCKS_PER_SHORT_TERM - step) % SUBBLOCKS_PER_SHORT_TERM];
    }
    return sum / subblocks;
}

static void finish_subblock(sulfur_audio_loudness_meter *meter)
{
    meter->newest_subblock = (meter->newest_subblock + 1U) % SUBBLOCKS_PER_SHORT_TERM;
    meter->subblocks[meter->newest_subblock] = meter->subblock_energy / (double)meter->subblock_frames;
    meter->subblock_count++;
    meter->subblock_energy = 0.0;
    meter->subblock_filled = 0U;
    double gating_block = window_energy(meter, SUBBLOCKS_PER_MOMENTARY);
    double loudness = lufs_of(gating_block);
    if (meter->subblock_count >= SUBBLOCKS_PER_MOMENTARY && loudness > absolute_gate_lufs) {
        long bin = lround(floor((loudness - histogram_floor_lufs) / histogram_step_lu));
        bin = bin >= HISTOGRAM_BINS ? HISTOGRAM_BINS - 1 : bin;
        meter->histogram_energy[bin] += gating_block;
        meter->histogram_count[bin]++;
    }
}

static void measure_chunk(sulfur_audio_loudness_meter *meter, size_t frames)
{
    for (size_t frame = 0U; frame < frames; frame++) {
        double weighted = 0.0;
        for (uint32_t channel = 0U; channel < meter->channel_count; channel++) {
            meter_channel *state = &meter->channels[channel];
            float sample = meter->converted[(size_t)channel * RENDER_CHUNK_FRAMES + frame];
            meter->sample_peak = fmax(meter->sample_peak, fabs((double)sample));
            meter->true_peak = fmax(meter->true_peak,
                                    (double)true_peak_push(&meter->peak_filter, &state->peak_history, sample));
            double shaped = filter_sample(&meter->shelf, &state->shelf, sample);
            shaped = filter_sample(&meter->high_pass, &state->high_pass, shaped);
            weighted += state->weight * shaped * shaped;
        }
        meter->subblock_energy += weighted;
        if (++meter->subblock_filled == meter->subblock_frames) {
            finish_subblock(meter);
        }
    }
    meter->frames += frames;
}

sulfur_status sulfur_audio_loudness_meter_process(sulfur_audio_loudness_meter *meter,
                                                  const sulfur_audio_buffer_view *samples)
{
    if (meter == NULL || sulfur_audio_buffer_view_validate(samples) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (samples->format.sample_rate != meter->sample_rate || samples->format.channel_count != meter->channel_count) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    for (uint32_t channel = 0U; channel < meter->channel_count; channel++) {
        if (samples->format.channels[channel] != meter->layout.speakers[channel].channel) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
    }
    sulfur_audio_buffer_view converted = {.format = samples->format};
    converted.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    converted.format.layout = SULFUR_AUDIO_PLANAR;
    for (size_t done = 0U; done < samples->frames;) {
        size_t frames = samples->frames - done < RENDER_CHUNK_FRAMES ? samples->frames - done : RENDER_CHUNK_FRAMES;
        sulfur_audio_buffer_view part;
        sulfur_audio_buffer_view_slice(samples, done, frames, &part);
        converted.frames = frames;
        for (uint32_t channel = 0U; channel < meter->channel_count; channel++) {
            converted.planes[channel] = meter->converted + (size_t)channel * RENDER_CHUNK_FRAMES;
        }
        sulfur_audio_buffer_view_convert(&part, &converted);
        measure_chunk(meter, frames);
        done += frames;
    }
    return SULFUR_STATUS_SUCCESS;
}

static double integrated_loudness(const sulfur_audio_loudness_meter *meter)
{
    double energy = 0.0;
    uint64_t count = 0U;
    for (uint32_t bin = 0U; bin < HISTOGRAM_BINS; bin++) {
        energy += meter->histogram_energy[bin];
        count += meter->histogram_count[bin];
    }
    if (count == 0U) {
        return silence_lufs;
    }
    double relative_gate = lufs_of(energy / (double)count) + relative_gate_lu;
    energy = 0.0;
    count = 0U;
    for (uint32_t bin = 0U; bin < HISTOGRAM_BINS; bin++) {
        uint64_t blocks = meter->histogram_count[bin];
        if (blocks > 0U && lufs_of(meter->histogram_energy[bin] / (double)blocks) > relative_gate) {
            energy += meter->histogram_energy[bin];
            count += blocks;
        }
    }
    return count == 0U ? silence_lufs : lufs_of(energy / (double)count);
}

static double decibels(double amplitude)
{
    return amplitude > 0.0 ? 20.0 * log10(amplitude) : -INFINITY;
}

sulfur_status sulfur_audio_loudness_meter_get(const sulfur_audio_loudness_meter *meter,
                                              sulfur_audio_loudness *loudness)
{
    if (meter == NULL || loudness == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *loudness = (sulfur_audio_loudness){
        .momentary_lufs = lufs_of(window_energy(meter, SUBBLOCKS_PER_MOMENTARY)),
        .short_term_lufs = lufs_of(window_energy(meter, SUBBLOCKS_PER_SHORT_TERM)),
        .integrated_lufs = integrated_loudness(meter),
        .sample_peak_dbfs = decibels(meter->sample_peak),
        .true_peak_dbtp = decibels(meter->true_peak),
        .frames = meter->frames,
    };
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_loudness_normalization_gain(double program_lufs, double target_lufs,
                                                       double max_gain_db, float *gain)
{
    if (gain == NULL || !isfinite(program_lufs) || !isfinite(target_lufs) || isnan(max_gain_db)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double decibel_gain = fmin(target_lufs - program_lufs, max_gain_db);
    *gain = (float)pow(10.0, decibel_gain / 20.0);
    return SULFUR_STATUS_SUCCESS;
}
