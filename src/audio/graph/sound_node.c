#include "graph_internal.h"

typedef struct sound_node {
    sulfur_audio_sound *sound;
    sulfur_audio_buffer_view view;
} sound_node;

static void process_sound(sulfur_audio_node *node, uint64_t frame)
{
    sound_node *state = node->state;
    graph_port *output = &node->outputs[0];
    output->channel_count = state->view.format.channel_count;
    if (sulfur_audio_sound_render(state->sound, frame, &state->view) != SULFUR_STATUS_SUCCESS) {
        graph_silence(node->graph, output, output->channel_count);
    }
}

static const graph_node_type sound_type = {
    .kind = SULFUR_AUDIO_NODE_SOUND,
    .process = process_sound,
};

sulfur_status sulfur_audio_graph_create_sound(sulfur_audio_graph *graph, sulfur_audio_sound *sound,
                                              sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || sound == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    sulfur_audio_sound_get_format(sound, &format);
    if (format.sample_rate != graph->format.sample_rate || format.channel_count > graph->channel_capacity) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &sound_type, 0U, 1U, sizeof(sound_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sound_node *state = created->state;
    state->sound = sound;
    state->view.format = format;
    state->view.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    state->view.format.layout = SULFUR_AUDIO_PLANAR;
    state->view.frames = graph->block_frames;
    for (uint32_t channel = 0U; channel < format.channel_count; channel++) {
        state->view.planes[channel] = graph_channel(graph, &created->outputs[0], channel);
    }
    created->outputs[0].channel_count = format.channel_count;
    status = graph_node_insert(created);
    if (status == SULFUR_STATUS_SUCCESS) {
        *node = created;
    }
    return status;
}
