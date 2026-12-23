#include "graph_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct delay_node {
    float *history;
    uint32_t length;
    uint32_t write_position;
    uint32_t channel_count;
    double max_delay_frames;
} delay_node;

static float *history_channel(const delay_node *delay, uint32_t channel)
{
    return delay->history + (size_t)channel * delay->length;
}

static void write_block(sulfur_audio_node *node)
{
    delay_node *delay = node->state;
    const graph_port *input = &node->inputs[0];
    uint32_t block_frames = node->graph->block_frames;
    for (uint32_t channel = delay->channel_count; channel < input->channel_count; channel++) {
        memset(history_channel(delay, channel), 0, delay->length * sizeof(float));
    }
    delay->channel_count = input->channel_count;
    for (uint32_t channel = 0U; channel < input->channel_count; channel++) {
        const float *from = graph_channel(node->graph, input, channel);
        float *history = history_channel(delay, channel);
        uint32_t first = block_frames < delay->length - delay->write_position ? block_frames
                                                                               : delay->length - delay->write_position;
        memcpy(history + delay->write_position, from, first * sizeof(float));
        memcpy(history, from + first, (block_frames - first) * sizeof(float));
    }
    delay->write_position = (delay->write_position + block_frames) % delay->length;
}

static void read_block(sulfur_audio_node *node, uint32_t block_start)
{
    delay_node *delay = node->state;
    graph_port *output = &node->outputs[0];
    const float *seconds = node->params[0].values;
    double rate = node->graph->format.sample_rate;
    double minimum = node->feedback ? node->graph->block_frames : 0.0;
    output->channel_count = delay->channel_count;
    for (uint32_t index = 0U; index < node->graph->block_frames; index++) {
        double frames = seconds[index] * rate;
        frames = frames < minimum ? minimum : frames;
        frames = frames > delay->max_delay_frames ? delay->max_delay_frames : frames;
        double position = (double)block_start + index - frames + delay->length;
        double whole = floor(position);
        float fraction = (float)(position - whole);
        uint32_t earlier = (uint32_t)fmod(whole, delay->length);
        uint32_t later = earlier + 1U == delay->length ? 0U : earlier + 1U;
        for (uint32_t channel = 0U; channel < delay->channel_count; channel++) {
            const float *history = history_channel(delay, channel);
            graph_channel(node->graph, output, channel)[index] =
                history[earlier] + (history[later] - history[earlier]) * fraction;
        }
    }
}

static void process_delay(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    delay_node *delay = node->state;
    uint32_t block_start = delay->write_position;
    if (!node->feedback) {
        write_block(node);
    }
    read_block(node, block_start);
}

static void release_delay(sulfur_audio_node *node)
{
    delay_node *delay = node->state;
    if (delay != NULL) {
        free(delay->history);
    }
}

static const graph_node_type delay_type = {
    .kind = SULFUR_AUDIO_NODE_DELAY,
    .process = process_delay,
    .release = release_delay,
    .write = write_block,
    .breaks_cycles = true,
};

sulfur_status sulfur_audio_graph_create_delay(sulfur_audio_graph *graph, double max_delay_seconds,
                                              sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL || !(max_delay_seconds > 0.0) || max_delay_seconds > 180.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    double max_delay_frames = ceil(max_delay_seconds * graph->format.sample_rate);
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &delay_type, 1U, 1U, sizeof(delay_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    delay_node *delay = created->state;
    delay->max_delay_frames = max_delay_frames;
    delay->length = (uint32_t)max_delay_frames + graph->block_frames + 2U;
    delay->channel_count = 1U;
    delay->history = calloc((size_t)graph->channel_capacity * delay->length, sizeof(float));
    sulfur_audio_param name = SULFUR_AUDIO_PARAM_DELAY_TIME;
    sulfur_audio_param_information info = {
        .default_value = 0.0f,
        .minimum = 0.0f,
        .maximum = (float)max_delay_seconds,
        .audio_rate = true,
    };
    status = delay->history == NULL ? SULFUR_STATUS_ALLOCATION_FAILED : graph_node_add_params(created, &name, &info, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}
