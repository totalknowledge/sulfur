#include "graph_internal.h"

#include <float.h>

static void process_gain(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    const float *gain = node->params[0].values;
    output->channel_count = input->channel_count;
    for (uint32_t channel = 0U; channel < input->channel_count; channel++) {
        const float *from = graph_channel(node->graph, input, channel);
        float *to = graph_channel(node->graph, output, channel);
        for (uint32_t index = 0U; index < node->graph->block_frames; index++) {
            to[index] = from[index] * gain[index];
        }
    }
}

static const graph_node_type gain_type = {
    .kind = SULFUR_AUDIO_NODE_GAIN,
    .process = process_gain,
};

sulfur_status sulfur_audio_graph_create_gain(sulfur_audio_graph *graph, sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &gain_type, 1U, 1U, 0U, &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    static const sulfur_audio_param names[] = {SULFUR_AUDIO_PARAM_GAIN};
    static const sulfur_audio_param_info infos[] = {
        {.default_value = 1.0f, .minimum = -FLT_MAX, .maximum = FLT_MAX, .audio_rate = true},
    };
    status = graph_node_add_params(created, names, infos, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}
