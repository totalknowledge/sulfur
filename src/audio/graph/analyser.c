#include "graph_internal.h"

#include <sulfur/math/fft.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

enum {
    ANALYSER_HISTORY = 2 * SULFUR_AUDIO_ANALYSER_MAX_FFT_SIZE,
    ANALYSER_READ_ATTEMPTS = 8,
};

typedef struct analyser_spectrum {
    float *recent;
    sulfur_complexf *work;
    float *smoothed;
    float *decibels;
} analyser_spectrum;

typedef struct analyser_node {
    atomic_uint_least32_t *history;
    atomic_uint_least64_t written;
    float *mono;
    sulfur_audio_analyser_configuration config;
    analyser_spectrum spectrum;
    uint64_t analysed_frame;
    bool analysed;
} analyser_node;

static const double two_pi = 2.0 * 3.14159265358979323846264338327950288;

static void process_analyser(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    analyser_node *analyser = node->state;
    sulfur_audio_graph *graph = node->graph;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    output->channel_count = input->channel_count;
    memcpy(output->samples, input->samples, (size_t)input->channel_count * graph->block_frames * sizeof(float));
    graph_mix_to_mono(graph, input, analyser->mono);
    uint64_t written = atomic_load_explicit(&analyser->written, memory_order_relaxed);
    for (uint32_t index = 0U; index < graph->block_frames; index++) {
        uint32_t bits = 0U;
        memcpy(&bits, &analyser->mono[index], sizeof(bits));
        atomic_store_explicit(&analyser->history[(written + index) % ANALYSER_HISTORY], bits, memory_order_relaxed);
    }
    atomic_store_explicit(&analyser->written, written + graph->block_frames, memory_order_release);
}

static void free_spectrum(analyser_spectrum *spectrum)
{
    free(spectrum->decibels);
    free(spectrum->smoothed);
    free(spectrum->work);
    free(spectrum->recent);
}

static void release_analyser(sulfur_audio_node *node)
{
    analyser_node *analyser = node->state;
    if (analyser != NULL) {
        free_spectrum(&analyser->spectrum);
        free(analyser->mono);
        free(analyser->history);
    }
}

static const graph_node_type analyser_type = {
    .kind = SULFUR_AUDIO_NODE_ANALYSER,
    .process = process_analyser,
    .release = release_analyser,
};

static sulfur_status allocate_spectrum(uint32_t fft_size, analyser_spectrum *spectrum)
{
    *spectrum = (analyser_spectrum){
        .recent = calloc(fft_size, sizeof(float)),
        .work = calloc(fft_size, sizeof(sulfur_complexf)),
        .smoothed = calloc(fft_size / 2U, sizeof(float)),
        .decibels = calloc(fft_size / 2U, sizeof(float)),
    };
    if (spectrum->recent == NULL || spectrum->work == NULL || spectrum->smoothed == NULL ||
        spectrum->decibels == NULL) {
        free_spectrum(spectrum);
        *spectrum = (analyser_spectrum){0};
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_config(const sulfur_audio_analyser_configuration *config)
{
    uint32_t size = config->fft_size;
    return size >= SULFUR_AUDIO_ANALYSER_MIN_FFT_SIZE && size <= SULFUR_AUDIO_ANALYSER_MAX_FFT_SIZE &&
           (size & (size - 1U)) == 0U && isfinite(config->min_decibels) && isfinite(config->max_decibels) &&
           config->min_decibels < config->max_decibels && config->smoothing >= 0.0f && config->smoothing <= 1.0f;
}

sulfur_status sulfur_audio_graph_create_analyser(sulfur_audio_graph *graph, sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &analyser_type, 1U, 1U, sizeof(analyser_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    analyser_node *analyser = created->state;
    analyser->config = (sulfur_audio_analyser_configuration){
        .fft_size = 2048U,
        .min_decibels = -100.0f,
        .max_decibels = -30.0f,
        .smoothing = 0.8f,
    };
    analyser->history = calloc(ANALYSER_HISTORY, sizeof(*analyser->history));
    analyser->mono = calloc(graph->block_frames, sizeof(float));
    status = analyser->history == NULL || analyser->mono == NULL
                 ? SULFUR_STATUS_ALLOCATION_FAILED
                 : allocate_spectrum(analyser->config.fft_size, &analyser->spectrum);
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    for (size_t index = 0U; index < ANALYSER_HISTORY; index++) {
        atomic_init(&analyser->history[index], 0U);
    }
    atomic_init(&analyser->written, 0U);
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

static analyser_node *analyser_of(const sulfur_audio_node *node, sulfur_status *status)
{
    if (node == NULL || node->destroyed) {
        *status = SULFUR_STATUS_INVALID_ARGUMENT;
        return NULL;
    }
    if (node->type != &analyser_type) {
        *status = SULFUR_STATUS_UNSUPPORTED;
        return NULL;
    }
    *status = SULFUR_STATUS_SUCCESS;
    return node->state;
}

bool sulfur_audio_analyser_configuration_valid(const sulfur_audio_analyser_configuration *config)
{
    return config != NULL && valid_config(config);
}

sulfur_status sulfur_audio_node_set_analyser(sulfur_audio_node *node, const sulfur_audio_analyser_configuration *config)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    analyser_node *analyser = analyser_of(node, &status);
    if (analyser == NULL) {
        return status;
    }
    if (!sulfur_audio_analyser_configuration_valid(config)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (config->fft_size != analyser->config.fft_size) {
        analyser_spectrum spectrum;
        status = allocate_spectrum(config->fft_size, &spectrum);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        free_spectrum(&analyser->spectrum);
        analyser->spectrum = spectrum;
        analyser->analysed = false;
    }
    analyser->config = *config;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_get_analyser(const sulfur_audio_node *node, sulfur_audio_analyser_configuration *config)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    const analyser_node *analyser = analyser_of(node, &status);
    if (analyser == NULL) {
        return status;
    }
    if (config == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *config = analyser->config;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_recent(analyser_node *analyser, uint64_t *frame)
{
    uint32_t size = analyser->config.fft_size;
    float *recent = analyser->spectrum.recent;
    for (uint32_t attempt = 0U; attempt < ANALYSER_READ_ATTEMPTS; attempt++) {
        uint64_t written = atomic_load_explicit(&analyser->written, memory_order_acquire);
        for (uint32_t index = 0U; index < size; index++) {
            uint64_t age = size - index;
            uint32_t bits = age > written ? 0U
                                          : atomic_load_explicit(&analyser->history[(written - age) % ANALYSER_HISTORY],
                                                                 memory_order_relaxed);
            memcpy(&recent[index], &bits, sizeof(bits));
        }
        atomic_thread_fence(memory_order_acquire);
        uint64_t after = atomic_load_explicit(&analyser->written, memory_order_relaxed);
        if (after - written <= ANALYSER_HISTORY - size) {
            *frame = written;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

static sulfur_status time_samples(sulfur_audio_node *node, size_t count, analyser_node **analyser)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    *analyser = analyser_of(node, &status);
    if (*analyser == NULL) {
        return status;
    }
    if (count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t frame = 0U;
    return read_recent(*analyser, &frame);
}

sulfur_status sulfur_audio_node_analyser_time_data(sulfur_audio_node *node, float *samples, size_t count)
{
    analyser_node *analyser = NULL;
    sulfur_status status = samples == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : time_samples(node, count, &analyser);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t size = analyser->config.fft_size;
    memcpy(samples, analyser->spectrum.recent, (count < size ? count : size) * sizeof(float));
    return SULFUR_STATUS_SUCCESS;
}

static uint8_t byte_level(double scaled)
{
    double level = floor(scaled);
    return level <= 0.0 || isnan(level) ? 0U : (level >= 255.0 ? 255U : (uint8_t)level);
}

sulfur_status sulfur_audio_node_analyser_time_bytes(sulfur_audio_node *node, uint8_t *samples, size_t count)
{
    analyser_node *analyser = NULL;
    sulfur_status status = samples == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : time_samples(node, count, &analyser);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t size = analyser->config.fft_size;
    for (size_t index = 0U; index < count && index < size; index++) {
        samples[index] = byte_level(128.0 * (1.0 + analyser->spectrum.recent[index]));
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status analyse(sulfur_audio_node *node, size_t count, analyser_node **analyser)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    *analyser = analyser_of(node, &status);
    if (*analyser == NULL) {
        return status;
    }
    if (count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    analyser_node *state = *analyser;
    uint64_t frame = 0U;
    status = read_recent(state, &frame);
    if (status != SULFUR_STATUS_SUCCESS || (state->analysed && state->analysed_frame == frame)) {
        return status;
    }
    analyser_spectrum *spectrum = &state->spectrum;
    uint32_t size = state->config.fft_size;
    for (uint32_t index = 0U; index < size; index++) {
        double phase = two_pi * index / size;
        double window = 0.42 - 0.5 * cos(phase) + 0.08 * cos(2.0 * phase);
        spectrum->work[index] = (sulfur_complexf){(float)(window * spectrum->recent[index]), 0.0f};
    }
    sulfur_fft_1d_native_f32(spectrum->work, spectrum->work, size, SULFUR_FFT_FORWARD);
    double smoothing = state->config.smoothing;
    for (uint32_t bin = 0U; bin < size / 2U; bin++) {
        double magnitude = hypot(spectrum->work[bin].re, spectrum->work[bin].im) / size;
        double smoothed = smoothing * spectrum->smoothed[bin] + (1.0 - smoothing) * magnitude;
        spectrum->smoothed[bin] = isfinite(smoothed) ? (float)smoothed : 0.0f;
        spectrum->decibels[bin] = (float)(20.0 * log10(spectrum->smoothed[bin]));
    }
    state->analysed = true;
    state->analysed_frame = frame;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_analyser_frequency_data(sulfur_audio_node *node, float *decibels, size_t count)
{
    analyser_node *analyser = NULL;
    sulfur_status status = decibels == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : analyse(node, count, &analyser);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t bins = analyser->config.fft_size / 2U;
    memcpy(decibels, analyser->spectrum.decibels, (count < bins ? count : bins) * sizeof(float));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_analyser_frequency_bytes(sulfur_audio_node *node, uint8_t *levels, size_t count)
{
    analyser_node *analyser = NULL;
    sulfur_status status = levels == NULL ? SULFUR_STATUS_INVALID_ARGUMENT : analyse(node, count, &analyser);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    size_t bins = analyser->config.fft_size / 2U;
    double floor_decibels = analyser->config.min_decibels;
    double range = analyser->config.max_decibels - floor_decibels;
    for (size_t bin = 0U; bin < count && bin < bins; bin++) {
        levels[bin] = byte_level(255.0 / range * (analyser->spectrum.decibels[bin] - floor_decibels));
    }
    return SULFUR_STATUS_SUCCESS;
}
