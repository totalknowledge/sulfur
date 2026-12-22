#include "graph_internal.h"

#include <float.h>
#include <math.h>

typedef struct oscillator_node {
    sulfur_audio_oscillator_type type;
    sulfur_audio_periodic_wave *wave;
    double phase;
} oscillator_node;

static const double two_pi = 2.0 * 3.14159265358979323846264338327950288;

static void process_oscillator(sulfur_audio_node *node, uint64_t frame)
{
    oscillator_node *oscillator = node->state;
    graph_port *output = &node->outputs[0];
    graph_silence(node->graph, output, 1U);
    uint32_t first = 0U;
    uint32_t end = 0U;
    if (!graph_schedule_span(node, frame, &first, &end)) {
        return;
    }
    const graph_param *frequency = &node->params[0];
    const graph_param *detune = &node->params[1];
    double rate = node->graph->format.sample_rate;
    double nyquist = 0.5 * rate;
    double detune_ratio = exp2(detune->values[0] / 1200.0);
    for (uint32_t index = first; index < end; index++) {
        if (!detune->constant) {
            detune_ratio = exp2(detune->values[index] / 1200.0);
        }
        double hertz = frequency->values[index] * detune_ratio;
        hertz = hertz > nyquist ? nyquist : (hertz < -nyquist ? -nyquist : hertz);
        double cycles = hertz / rate;
        output->samples[index] = oscillator->type == SULFUR_AUDIO_OSCILLATOR_SINE
                                     ? (float)sin(two_pi * oscillator->phase)
                                     : graph_wave_sample(oscillator->wave, oscillator->phase, fabs(cycles));
        oscillator->phase += cycles;
        oscillator->phase -= floor(oscillator->phase);
    }
}

static void apply_oscillator(sulfur_audio_node *node, const graph_command *command)
{
    oscillator_node *oscillator = node->state;
    graph_retire_swap(node->graph, oscillator->wave, graph_release_wave);
    oscillator->type = (sulfur_audio_oscillator_type)command->index;
    oscillator->wave = command->object;
}

static void release_oscillator(sulfur_audio_node *node)
{
    oscillator_node *oscillator = node->state;
    if (oscillator != NULL) {
        sulfur_audio_periodic_wave_destroy(oscillator->wave);
    }
}

static const graph_node_type oscillator_type = {
    .kind = SULFUR_AUDIO_NODE_OSCILLATOR,
    .process = process_oscillator,
    .apply = apply_oscillator,
    .release = release_oscillator,
};

static bool valid_type(sulfur_audio_oscillator_type type)
{
    return type == SULFUR_AUDIO_OSCILLATOR_SINE || type == SULFUR_AUDIO_OSCILLATOR_SQUARE ||
           type == SULFUR_AUDIO_OSCILLATOR_SAWTOOTH || type == SULFUR_AUDIO_OSCILLATOR_TRIANGLE;
}

static sulfur_status waveform(sulfur_audio_graph *graph, sulfur_audio_oscillator_type type,
                              const sulfur_audio_periodic_wave *custom, sulfur_audio_periodic_wave **wave)
{
    *wave = NULL;
    if (type == SULFUR_AUDIO_OSCILLATOR_SINE) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (custom != NULL) {
        return sulfur_audio_periodic_wave_retain(custom, wave);
    }
    sulfur_audio_periodic_wave **builtin = &graph->builtin_waves[type - SULFUR_AUDIO_OSCILLATOR_SQUARE];
    if (*builtin == NULL) {
        sulfur_status status = graph_wave_builtin(type, builtin);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return sulfur_audio_periodic_wave_retain(*builtin, wave);
}

sulfur_status sulfur_audio_graph_create_oscillator(sulfur_audio_graph *graph, sulfur_audio_oscillator_type type,
                                                   sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL || !valid_type(type)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &oscillator_type, 0U, 1U, sizeof(oscillator_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    float nyquist = 0.5f * (float)graph->format.sample_rate;
    float detune_limit = 1200.0f * log2f(FLT_MAX);
    const sulfur_audio_param names[] = {SULFUR_AUDIO_PARAM_FREQUENCY, SULFUR_AUDIO_PARAM_DETUNE};
    const sulfur_audio_param_information infos[] = {
        {.default_value = 440.0f, .minimum = -nyquist, .maximum = nyquist, .audio_rate = true},
        {.default_value = 0.0f, .minimum = -detune_limit, .maximum = detune_limit, .audio_rate = true},
    };
    oscillator_node *oscillator = created->state;
    oscillator->type = type;
    status = graph_node_add_params(created, names, infos, 2U);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = waveform(graph, type, NULL, &oscillator->wave);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    created->scheduled = true;
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

static sulfur_status change_waveform(sulfur_audio_node *node, sulfur_audio_oscillator_type type,
                                     const sulfur_audio_periodic_wave *custom)
{
    if (node->type != &oscillator_type) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_graph *graph = node->graph;
    if (!graph_reserve_swap(graph)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_audio_periodic_wave *wave = NULL;
    sulfur_status status = waveform(graph, type, custom, &wave);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = graph_post(graph, &(graph_command){
                                   .type = GRAPH_COMMAND_NODE,
                                   .node = node,
                                   .index = (uint32_t)type,
                                   .object = wave,
                                   .release = graph_release_wave,
                               });
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_periodic_wave_destroy(wave);
        return status;
    }
    graph->pending_swaps++;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_set_oscillator(sulfur_audio_node *node, sulfur_audio_oscillator_type type)
{
    if (node == NULL || node->destroyed || !valid_type(type)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return change_waveform(node, type, NULL);
}

sulfur_status sulfur_audio_node_set_periodic_wave(sulfur_audio_node *node, const sulfur_audio_periodic_wave *wave)
{
    if (node == NULL || node->destroyed || wave == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return change_waveform(node, SULFUR_AUDIO_OSCILLATOR_CUSTOM, wave);
}
