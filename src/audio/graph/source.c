#include "graph_internal.h"

#include <float.h>
#include <string.h>

void graph_schedule_apply(sulfur_audio_node *node, const graph_command *command)
{
    if (command->type == GRAPH_COMMAND_START) {
        node->schedule = (graph_schedule){.started = true, .start = command->event.frame};
    } else {
        node->schedule.stopping = true;
        node->schedule.stop = command->event.frame;
    }
}

bool graph_schedule_span(sulfur_audio_node *node, uint64_t frame, uint32_t *first, uint32_t *end)
{
    const graph_schedule *schedule = &node->schedule;
    uint64_t block_end = frame + node->graph->block_frames;
    *first = 0U;
    *end = 0U;
    if (!schedule->started) {
        atomic_store_explicit(&node->playback_state, SULFUR_AUDIO_SOUND_STOPPED, memory_order_relaxed);
        return false;
    }
    uint64_t start = schedule->start;
    uint64_t stop = schedule->stopping ? schedule->stop : UINT64_MAX;
    sulfur_audio_sound_state state = SULFUR_AUDIO_SOUND_PLAYING;
    if (stop <= start || block_end >= stop) {
        state = SULFUR_AUDIO_SOUND_STOPPED;
    } else if (block_end <= start) {
        state = SULFUR_AUDIO_SOUND_SCHEDULED;
    }
    atomic_store_explicit(&node->playback_state, state, memory_order_relaxed);
    if (stop <= start || start >= block_end || stop <= frame) {
        return false;
    }
    *first = start > frame ? (uint32_t)(start - frame) : 0U;
    *end = stop < block_end ? (uint32_t)(stop - frame) : node->graph->block_frames;
    return true;
}

static sulfur_status post_schedule(sulfur_audio_node *node, graph_command_type type, uint64_t frame)
{
    if (node == NULL || node->destroyed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!node->scheduled) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (type == GRAPH_COMMAND_STOP && !node->control_schedule.started) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    graph_collect(node->graph);
    sulfur_status status =
        graph_post(node->graph, &(graph_command){.type = type, .node = node, .event = {.frame = frame}});
    if (status == SULFUR_STATUS_SUCCESS) {
        node->control_schedule.started = true;
    }
    return status;
}

sulfur_status sulfur_audio_node_start(sulfur_audio_node *node, uint64_t frame)
{
    return post_schedule(node, GRAPH_COMMAND_START, frame);
}

sulfur_status sulfur_audio_node_stop(sulfur_audio_node *node, uint64_t frame)
{
    return post_schedule(node, GRAPH_COMMAND_STOP, frame);
}

sulfur_status sulfur_audio_node_get_state(const sulfur_audio_node *node, sulfur_audio_sound_state *state)
{
    if (node == NULL || state == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!node->scheduled) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *state = (sulfur_audio_sound_state)atomic_load_explicit(&node->playback_state, memory_order_relaxed);
    return SULFUR_STATUS_SUCCESS;
}

static void process_constant(sulfur_audio_node *node, uint64_t frame)
{
    graph_port *output = &node->outputs[0];
    graph_silence(node->graph, output, 1U);
    uint32_t first = 0U;
    uint32_t end = 0U;
    if (graph_schedule_span(node, frame, &first, &end)) {
        memcpy(output->samples + first, node->params[0].values + first, (end - first) * sizeof(float));
    }
}

static const graph_node_type constant_type = {
    .kind = SULFUR_AUDIO_NODE_CONSTANT,
    .process = process_constant,
};

sulfur_status sulfur_audio_graph_create_constant(sulfur_audio_graph *graph, sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &constant_type, 0U, 1U, 0U, &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    static const sulfur_audio_param names[] = {SULFUR_AUDIO_PARAM_OFFSET};
    static const sulfur_audio_param_information infos[] = {
        {.default_value = 1.0f, .minimum = -FLT_MAX, .maximum = FLT_MAX, .audio_rate = true},
    };
    status = graph_node_add_params(created, names, infos, 1U);
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    created->scheduled = true;
    status = graph_node_insert(created);
    if (status == SULFUR_STATUS_SUCCESS) {
        *node = created;
    }
    return status;
}
