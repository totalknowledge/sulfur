#include "graph_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct compressor_node {
    float *lookahead;
    uint32_t lookahead_frames;
    uint32_t position;
    uint32_t channel_count;
    double envelope;
    atomic_uint_least32_t reduction;
} compressor_node;

static const double lookahead_seconds = 0.006;
static const double silence_decibels = -200.0;

static double compressed_level(double level, double threshold, double knee, double ratio)
{
    if (level <= threshold) {
        return level;
    }
    if (level < threshold + knee) {
        double over = level - threshold;
        return level + (1.0 / ratio - 1.0) * over * over / (2.0 * knee);
    }
    return threshold + knee / 2.0 + knee / (2.0 * ratio) + (level - threshold - knee) / ratio;
}

static double smoothing(double seconds, double sample_rate)
{
    return seconds > 0.0 ? exp(-1.0 / (seconds * sample_rate)) : 0.0;
}

static void process_compressor(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    compressor_node *compressor = node->state;
    sulfur_audio_graph *graph = node->graph;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    if (input->channel_count > compressor->channel_count) {
        for (uint32_t channel = compressor->channel_count; channel < input->channel_count; channel++) {
            memset(compressor->lookahead + (size_t)channel * compressor->lookahead_frames, 0,
                   compressor->lookahead_frames * sizeof(float));
        }
    }
    compressor->channel_count = input->channel_count;
    output->channel_count = input->channel_count;
    double rate = graph->format.sample_rate;
    double threshold = node->params[0].values[0];
    double knee = node->params[1].values[0];
    double ratio = node->params[2].values[0];
    double attack = smoothing(node->params[3].values[0], rate);
    double release = smoothing(node->params[4].values[0], rate);
    double makeup = -0.6 * (compressed_level(0.0, threshold, knee, ratio) - 0.0);
    for (uint32_t index = 0U; index < graph->block_frames; index++) {
        double peak = 0.0;
        for (uint32_t channel = 0U; channel < input->channel_count; channel++) {
            double sample = fabs(graph_channel(graph, input, channel)[index]);
            peak = sample > peak ? sample : peak;
        }
        double level = peak > 0.0 ? 20.0 * log10(peak) : silence_decibels;
        level = level < silence_decibels ? silence_decibels : level;
        double target = compressed_level(level, threshold, knee, ratio) - level;
        double coefficient = target < compressor->envelope ? attack : release;
        compressor->envelope = target + coefficient * (compressor->envelope - target);
        float gain = (float)pow(10.0, (compressor->envelope + makeup) / 20.0);
        for (uint32_t channel = 0U; channel < input->channel_count; channel++) {
            float *delayed = compressor->lookahead + (size_t)channel * compressor->lookahead_frames;
            float sample = graph_channel(graph, input, channel)[index];
            graph_channel(graph, output, channel)[index] = delayed[compressor->position] * gain;
            delayed[compressor->position] = sample;
        }
        compressor->position = compressor->position + 1U == compressor->lookahead_frames ? 0U
                                                                                          : compressor->position + 1U;
    }
    float reduction = (float)compressor->envelope;
    uint32_t bits = 0U;
    memcpy(&bits, &reduction, sizeof(bits));
    atomic_store_explicit(&compressor->reduction, bits, memory_order_relaxed);
}

static void release_compressor(sulfur_audio_node *node)
{
    compressor_node *compressor = node->state;
    if (compressor != NULL) {
        free(compressor->lookahead);
    }
}

static const graph_node_type compressor_type = {
    .kind = SULFUR_AUDIO_NODE_COMPRESSOR,
    .process = process_compressor,
    .release = release_compressor,
};

sulfur_status sulfur_audio_graph_create_compressor(sulfur_audio_graph *graph, sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &compressor_type, 1U, 1U, sizeof(compressor_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    compressor_node *compressor = created->state;
    compressor->lookahead_frames = (uint32_t)ceil(lookahead_seconds * graph->format.sample_rate);
    compressor->lookahead = calloc((size_t)graph->channel_capacity * compressor->lookahead_frames, sizeof(float));
    compressor->channel_count = 1U;
    atomic_init(&compressor->reduction, 0U);
    static const sulfur_audio_param names[] = {
        SULFUR_AUDIO_PARAM_THRESHOLD, SULFUR_AUDIO_PARAM_KNEE,    SULFUR_AUDIO_PARAM_RATIO,
        SULFUR_AUDIO_PARAM_ATTACK,    SULFUR_AUDIO_PARAM_RELEASE,
    };
    static const sulfur_audio_param_information infos[] = {
        {.default_value = -24.0f, .minimum = -100.0f, .maximum = 0.0f},
        {.default_value = 30.0f, .minimum = 0.0f, .maximum = 40.0f},
        {.default_value = 12.0f, .minimum = 1.0f, .maximum = 20.0f},
        {.default_value = 0.003f, .minimum = 0.0f, .maximum = 1.0f},
        {.default_value = 0.25f, .minimum = 0.0f, .maximum = 1.0f},
    };
    status = compressor->lookahead == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
                                           : graph_node_add_params(created, names, infos, 5U);
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    graph_node_lock_channels(created, 2U, SULFUR_AUDIO_CHANNELS_CLAMPED_MAX, 0U);
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

sulfur_status sulfur_audio_node_compressor_reduction(const sulfur_audio_node *node, float *decibels)
{
    if (node == NULL || decibels == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (node->type != &compressor_type) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    compressor_node *compressor = node->state;
    uint32_t bits = atomic_load_explicit(&compressor->reduction, memory_order_relaxed);
    memcpy(decibels, &bits, sizeof(*decibels));
    return SULFUR_STATUS_SUCCESS;
}
