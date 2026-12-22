#include "graph_internal.h"

#include <string.h>

enum {
    LEFT,
    RIGHT,
    CENTER,
    LOW_FREQUENCY,
    SURROUND_LEFT,
    SURROUND_RIGHT,
};

static const float half_power = 0.70710678f;

static bool speaker_count(uint32_t count)
{
    return count == 1U || count == 2U || count == 4U || count == 6U;
}

static void add(float *to, const float *from, float gain, uint32_t frames)
{
    for (uint32_t frame = 0U; frame < frames; frame++) {
        to[frame] += gain * from[frame];
    }
}

static void add_discrete(const float *const *from, uint32_t from_count, float *const *to, uint32_t to_count,
                         uint32_t frames)
{
    uint32_t shared = from_count < to_count ? from_count : to_count;
    for (uint32_t channel = 0U; channel < shared; channel++) {
        add(to[channel], from[channel], 1.0f, frames);
    }
}

static void add_quad_to_surround(const float *const *from, float *const *to, uint32_t frames)
{
    add(to[LEFT], from[0], 1.0f, frames);
    add(to[RIGHT], from[1], 1.0f, frames);
    add(to[SURROUND_LEFT], from[2], 1.0f, frames);
    add(to[SURROUND_RIGHT], from[3], 1.0f, frames);
}

static void add_down(const float *const *from, uint32_t from_count, float *const *to, uint32_t to_count,
                     uint32_t frames)
{
    if (to_count == 1U) {
        if (from_count == 2U) {
            add(to[0], from[LEFT], 0.5f, frames);
            add(to[0], from[RIGHT], 0.5f, frames);
        } else if (from_count == 4U) {
            for (uint32_t channel = 0U; channel < 4U; channel++) {
                add(to[0], from[channel], 0.25f, frames);
            }
        } else {
            add(to[0], from[LEFT], half_power, frames);
            add(to[0], from[RIGHT], half_power, frames);
            add(to[0], from[CENTER], 1.0f, frames);
            add(to[0], from[SURROUND_LEFT], 0.5f, frames);
            add(to[0], from[SURROUND_RIGHT], 0.5f, frames);
        }
        return;
    }
    if (to_count == 2U && from_count == 4U) {
        add(to[LEFT], from[0], 0.5f, frames);
        add(to[LEFT], from[2], 0.5f, frames);
        add(to[RIGHT], from[1], 0.5f, frames);
        add(to[RIGHT], from[3], 0.5f, frames);
        return;
    }
    if (to_count == 2U) {
        add(to[LEFT], from[LEFT], 1.0f, frames);
        add(to[LEFT], from[CENTER], half_power, frames);
        add(to[LEFT], from[SURROUND_LEFT], half_power, frames);
        add(to[RIGHT], from[RIGHT], 1.0f, frames);
        add(to[RIGHT], from[CENTER], half_power, frames);
        add(to[RIGHT], from[SURROUND_RIGHT], half_power, frames);
        return;
    }
    add(to[0], from[LEFT], 1.0f, frames);
    add(to[0], from[CENTER], half_power, frames);
    add(to[1], from[RIGHT], 1.0f, frames);
    add(to[1], from[CENTER], half_power, frames);
    add(to[2], from[SURROUND_LEFT], 1.0f, frames);
    add(to[3], from[SURROUND_RIGHT], 1.0f, frames);
}

static void add_speakers(const float *const *from, uint32_t from_count, float *const *to, uint32_t to_count,
                         uint32_t frames)
{
    if (from_count == to_count) {
        add_discrete(from, from_count, to, to_count, frames);
    } else if (from_count > to_count) {
        add_down(from, from_count, to, to_count, frames);
    } else if (from_count == 1U && to_count == 6U) {
        add(to[CENTER], from[0], 1.0f, frames);
    } else if (from_count == 1U) {
        add(to[LEFT], from[0], 1.0f, frames);
        add(to[RIGHT], from[0], 1.0f, frames);
    } else if (from_count == 4U) {
        add_quad_to_surround(from, to, frames);
    } else {
        add_discrete(from, from_count, to, to_count, frames);
    }
}

void graph_mix_add(const sulfur_audio_graph *graph, const graph_port *source, graph_port *destination,
                   sulfur_audio_channel_interpretation interpretation)
{
    const float *from[SULFUR_AUDIO_MAX_CHANNELS];
    float *to[SULFUR_AUDIO_MAX_CHANNELS];
    for (uint32_t channel = 0U; channel < source->channel_count; channel++) {
        from[channel] = graph_channel(graph, source, channel);
    }
    for (uint32_t channel = 0U; channel < destination->channel_count; channel++) {
        to[channel] = graph_channel(graph, destination, channel);
    }
    if (interpretation == SULFUR_AUDIO_INTERPRETATION_SPEAKERS && speaker_count(source->channel_count) &&
        speaker_count(destination->channel_count)) {
        add_speakers(from, source->channel_count, to, destination->channel_count, graph->block_frames);
    } else {
        add_discrete(from, source->channel_count, to, destination->channel_count, graph->block_frames);
    }
}

void graph_mix_to_mono(const sulfur_audio_graph *graph, const graph_port *source, float *destination)
{
    graph_port mono = {.samples = destination, .channel_count = 1U};
    memset(destination, 0, graph->block_frames * sizeof(float));
    graph_mix_add(graph, source, &mono, SULFUR_AUDIO_INTERPRETATION_SPEAKERS);
}

void graph_gather_input(sulfur_audio_node *node, graph_port *port)
{
    sulfur_audio_graph *graph = node->graph;
    const sulfur_audio_channel_configuration *config = &node->channels;
    uint32_t channel_count = 1U;
    if (config->mode == SULFUR_AUDIO_CHANNELS_EXPLICIT) {
        channel_count = config->channel_count;
    } else {
        for (uint32_t index = port->first_edge; index != GRAPH_NO_EDGE; index = graph->edges[index].next) {
            const graph_edge *edge = &graph->edges[index];
            uint32_t source_channels = edge->source->outputs[edge->output].channel_count;
            channel_count = source_channels > channel_count ? source_channels : channel_count;
        }
        if (config->mode == SULFUR_AUDIO_CHANNELS_CLAMPED_MAX && channel_count > config->channel_count) {
            channel_count = config->channel_count;
        }
    }
    graph_silence(graph, port, channel_count);
    for (uint32_t index = port->first_edge; index != GRAPH_NO_EDGE; index = graph->edges[index].next) {
        const graph_edge *edge = &graph->edges[index];
        graph_mix_add(graph, &edge->source->outputs[edge->output], port, config->interpretation);
    }
}

void graph_node_lock_channels(sulfur_audio_node *node, uint32_t channel_count, sulfur_audio_channel_count_mode mode,
                              uint32_t locks)
{
    node->channels.channel_count = channel_count;
    node->channels.mode = mode;
    if ((locks & GRAPH_LOCK_INTERPRETATION) != 0U) {
        node->channels.interpretation = SULFUR_AUDIO_INTERPRETATION_DISCRETE;
    }
    node->control_channels = node->channels;
    node->channel_locks = locks;
}

sulfur_status sulfur_audio_node_set_channel_configuration(sulfur_audio_node *node, const sulfur_audio_channel_configuration *config)
{
    if (node == NULL || config == NULL || node->destroyed || config->channel_count == 0U ||
        config->channel_count > node->graph->channel_capacity ||
        (config->mode != SULFUR_AUDIO_CHANNELS_MAX && config->mode != SULFUR_AUDIO_CHANNELS_CLAMPED_MAX &&
         config->mode != SULFUR_AUDIO_CHANNELS_EXPLICIT) ||
        (config->interpretation != SULFUR_AUDIO_INTERPRETATION_SPEAKERS &&
         config->interpretation != SULFUR_AUDIO_INTERPRETATION_DISCRETE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_audio_channel_configuration *current = &node->control_channels;
    if (((node->channel_locks & GRAPH_LOCK_COUNT) != 0U && config->channel_count != current->channel_count) ||
        ((node->channel_locks & GRAPH_LOCK_MODE) != 0U && config->mode != current->mode) ||
        ((node->channel_locks & GRAPH_LOCK_INTERPRETATION) != 0U &&
         config->interpretation != current->interpretation) ||
        ((node->channel_locks & GRAPH_LOCK_STEREO) != 0U &&
         (config->channel_count > 2U || config->mode == SULFUR_AUDIO_CHANNELS_MAX))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    graph_collect(node->graph);
    sulfur_status status =
        graph_post(node->graph, &(graph_command){.type = GRAPH_COMMAND_CHANNELS, .node = node, .channels = *config});
    if (status == SULFUR_STATUS_SUCCESS) {
        node->control_channels = *config;
    }
    return status;
}

sulfur_status sulfur_audio_node_get_channel_configuration(const sulfur_audio_node *node, sulfur_audio_channel_configuration *config)
{
    if (node == NULL || config == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *config = node->control_channels;
    return SULFUR_STATUS_SUCCESS;
}

static void process_splitter(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    const graph_port *input = &node->inputs[0];
    for (uint32_t output = 0U; output < node->output_count; output++) {
        graph_port *port = &node->outputs[output];
        port->channel_count = 1U;
        memcpy(port->samples, graph_channel(node->graph, input, output), node->graph->block_frames * sizeof(float));
    }
}

static void process_merger(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    graph_port *output = &node->outputs[0];
    output->channel_count = node->input_count;
    for (uint32_t input = 0U; input < node->input_count; input++) {
        memcpy(graph_channel(node->graph, output, input), node->inputs[input].samples,
               node->graph->block_frames * sizeof(float));
    }
}

typedef struct selector_node {
    uint32_t channel;
} selector_node;

static void process_selector(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    const selector_node *state = node->state;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    if (state->channel >= input->channel_count) {
        graph_silence(node->graph, output, 1U);
        return;
    }
    output->channel_count = 1U;
    memcpy(output->samples, graph_channel(node->graph, input, state->channel),
           node->graph->block_frames * sizeof(float));
}

static void apply_selector(sulfur_audio_node *node, const graph_command *command)
{
    selector_node *state = node->state;
    state->channel = command->index;
}

static const graph_node_type splitter_type = {
    .kind = SULFUR_AUDIO_NODE_CHANNEL_SPLITTER,
    .process = process_splitter,
};

static const graph_node_type merger_type = {
    .kind = SULFUR_AUDIO_NODE_CHANNEL_MERGER,
    .process = process_merger,
};

static const graph_node_type selector_type = {
    .kind = SULFUR_AUDIO_NODE_CHANNEL_SELECTOR,
    .process = process_selector,
    .apply = apply_selector,
};

static sulfur_status create_channel_node(sulfur_audio_graph *graph, const graph_node_type *type, uint32_t inputs,
                                         uint32_t outputs, size_t state_size, sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (inputs == 0U || outputs == 0U || inputs > graph->channel_capacity || outputs > graph->channel_capacity) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return graph_node_create(graph, type, inputs, outputs, state_size, node);
}

sulfur_status sulfur_audio_graph_create_splitter(sulfur_audio_graph *graph, uint32_t output_count,
                                                 sulfur_audio_node **node)
{
    sulfur_audio_node *created = NULL;
    sulfur_status status = create_channel_node(graph, &splitter_type, 1U, output_count, 0U, &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    graph_node_lock_channels(created, output_count, SULFUR_AUDIO_CHANNELS_EXPLICIT,
                             GRAPH_LOCK_COUNT | GRAPH_LOCK_MODE | GRAPH_LOCK_INTERPRETATION);
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

sulfur_status sulfur_audio_graph_create_merger(sulfur_audio_graph *graph, uint32_t input_count,
                                               sulfur_audio_node **node)
{
    sulfur_audio_node *created = NULL;
    sulfur_status status = create_channel_node(graph, &merger_type, input_count, 1U, 0U, &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    graph_node_lock_channels(created, 1U, SULFUR_AUDIO_CHANNELS_EXPLICIT, GRAPH_LOCK_COUNT | GRAPH_LOCK_MODE);
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

sulfur_status sulfur_audio_graph_create_selector(sulfur_audio_graph *graph, uint32_t channel,
                                                 sulfur_audio_node **node)
{
    if (graph != NULL && channel >= graph->channel_capacity) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = create_channel_node(graph, &selector_type, 1U, 1U, sizeof(selector_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    selector_node *state = created->state;
    state->channel = channel;
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

sulfur_status sulfur_audio_node_select_channel(sulfur_audio_node *node, uint32_t channel)
{
    if (node == NULL || node->destroyed || channel >= node->graph->channel_capacity) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (node->type != &selector_type) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    graph_collect(node->graph);
    return graph_post(node->graph, &(graph_command){.type = GRAPH_COMMAND_NODE, .node = node, .index = channel});
}
