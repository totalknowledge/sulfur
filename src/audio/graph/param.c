#include "graph_internal.h"

#include <math.h>
#include <string.h>

void graph_timeline_reset(graph_timeline *timeline, float value)
{
    *timeline = (graph_timeline){.value = value};
}

static double held_value(const graph_timeline *timeline, uint64_t frame)
{
    if (!timeline->approaching) {
        return timeline->value;
    }
    double elapsed = (double)(frame - timeline->frame);
    return timeline->target + (timeline->value - timeline->target) * exp(-elapsed / timeline->time_constant);
}

static void fold_event(graph_timeline *timeline, const graph_event *event)
{
    if (event->type == GRAPH_EVENT_TARGET) {
        double start = event->frame >= timeline->frame ? held_value(timeline, event->frame) : timeline->value;
        timeline->frame = event->frame;
        timeline->value = event->time_constant > 0.0 ? start : event->value;
        timeline->approaching = event->time_constant > 0.0;
        timeline->target = event->value;
        timeline->time_constant = event->time_constant;
        return;
    }
    timeline->frame = event->frame;
    timeline->value = event->value;
    timeline->approaching = false;
}

void graph_timeline_advance(graph_timeline *timeline, uint64_t frame)
{
    size_t folded = 0U;
    while (folded < timeline->count && timeline->events[folded].frame <= frame) {
        fold_event(timeline, &timeline->events[folded]);
        folded++;
    }
    if (folded > 0U) {
        timeline->count -= folded;
        memmove(timeline->events, &timeline->events[folded], timeline->count * sizeof(timeline->events[0]));
    }
    if (timeline->approaching && frame > timeline->frame) {
        timeline->value = held_value(timeline, frame);
        timeline->frame = frame;
    }
}

bool graph_timeline_insert(graph_timeline *timeline, const graph_event *event)
{
    if (timeline->count == SULFUR_AUDIO_PARAM_EVENT_CAPACITY) {
        return false;
    }
    size_t position = timeline->count;
    while (position > 0U && timeline->events[position - 1U].frame > event->frame) {
        position--;
    }
    memmove(&timeline->events[position + 1U], &timeline->events[position],
            (timeline->count - position) * sizeof(timeline->events[0]));
    timeline->events[position] = *event;
    timeline->count++;
    return true;
}

void graph_timeline_cancel(graph_timeline *timeline, uint64_t frame)
{
    while (timeline->count > 0U && timeline->events[timeline->count - 1U].frame >= frame) {
        timeline->count--;
    }
}

static double ramp_value(const graph_timeline *state, const graph_event *event, uint64_t frame)
{
    double progress = (double)(frame - state->frame) / (double)(event->frame - state->frame);
    if (event->type == GRAPH_EVENT_LINEAR) {
        return state->value + (event->value - state->value) * progress;
    }
    if (state->value == 0.0 || (state->value > 0.0) != (event->value > 0.0)) {
        return state->value;
    }
    return state->value * pow(event->value / state->value, progress);
}

static double timeline_value(const graph_timeline *timeline, uint64_t frame)
{
    graph_timeline state = *timeline;
    for (size_t index = 0U; index < timeline->count; index++) {
        const graph_event *event = &timeline->events[index];
        if (event->frame > frame) {
            bool ramp = event->type == GRAPH_EVENT_LINEAR || event->type == GRAPH_EVENT_EXPONENTIAL;
            if (ramp && frame >= state.frame && event->frame > state.frame) {
                return ramp_value(&state, event, frame);
            }
            return frame >= state.frame ? held_value(&state, frame) : state.value;
        }
        fold_event(&state, event);
    }
    return frame >= state.frame ? held_value(&state, frame) : state.value;
}

static float clamp_value(const graph_param *param, double value)
{
    if (!(value >= param->info.minimum)) {
        return param->info.minimum;
    }
    if (value > param->info.maximum) {
        return param->info.maximum;
    }
    return (float)value;
}

void graph_param_apply(graph_param *param, const graph_command *command)
{
    switch (command->type) {
    case GRAPH_COMMAND_PARAM_EVENT:
        graph_timeline_insert(&param->render, &command->event);
        break;
    case GRAPH_COMMAND_PARAM_SET:
        graph_timeline_reset(&param->render, command->event.value);
        break;
    case GRAPH_COMMAND_PARAM_CANCEL:
        graph_timeline_cancel(&param->render, command->event.frame);
        break;
    default:
        break;
    }
}

void graph_param_render(sulfur_audio_graph *graph, graph_param *param, uint64_t frame)
{
    graph_timeline *timeline = &param->render;
    graph_timeline_advance(timeline, frame);
    float *values = param->values;
    if (timeline->count == 0U && !timeline->approaching) {
        float value = clamp_value(param, timeline->value);
        for (uint32_t index = 0U; index < graph->block_frames; index++) {
            values[index] = value;
        }
    } else {
        for (uint32_t index = 0U; index < graph->block_frames; index++) {
            values[index] = clamp_value(param, timeline_value(timeline, frame + index));
        }
    }
    if (param->first_edge != GRAPH_NO_EDGE) {
        for (uint32_t index = param->first_edge; index != GRAPH_NO_EDGE; index = graph->edges[index].next) {
            const graph_edge *edge = &graph->edges[index];
            graph_mix_to_mono(graph, &edge->source->outputs[edge->output], graph->scratch);
            for (uint32_t sample = 0U; sample < graph->block_frames; sample++) {
                values[sample] += graph->scratch[sample];
            }
        }
        for (uint32_t sample = 0U; sample < graph->block_frames; sample++) {
            values[sample] = clamp_value(param, values[sample]);
        }
    }
    param->constant = true;
    for (uint32_t index = 1U; index < graph->block_frames && param->constant; index++) {
        param->constant = values[index] == values[0];
    }
    uint32_t bits = 0U;
    memcpy(&bits, &values[graph->block_frames - 1U], sizeof(bits));
    atomic_store_explicit(&param->published, bits, memory_order_relaxed);
}

static sulfur_status control_param(sulfur_audio_node *node, sulfur_audio_param name, graph_param **param)
{
    if (node == NULL || node->destroyed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *param = graph_find_param(node, name);
    if (*param == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    graph_collect(node->graph);
    graph_timeline_advance(&(*param)->control,
                           atomic_load_explicit(&node->graph->rendered_frame, memory_order_acquire));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status schedule_event(sulfur_audio_node *node, sulfur_audio_param name, const graph_event *event)
{
    graph_param *param = NULL;
    sulfur_status status = control_param(node, name, &param);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (param->control.count == SULFUR_AUDIO_PARAM_EVENT_CAPACITY) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    status = graph_post(node->graph, &(graph_command){
                                         .type = GRAPH_COMMAND_PARAM_EVENT,
                                         .node = node,
                                         .index = (uint32_t)(param - node->params),
                                         .event = *event,
                                     });
    if (status == SULFUR_STATUS_SUCCESS) {
        graph_timeline_insert(&param->control, event);
    }
    return status;
}

sulfur_status sulfur_audio_node_get_param_information(const sulfur_audio_node *node, sulfur_audio_param param,
                                               sulfur_audio_param_information *info)
{
    if (node == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const graph_param *found = graph_find_param(node, param);
    if (found == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *info = found->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_get_param(const sulfur_audio_node *node, sulfur_audio_param param, float *value)
{
    if (node == NULL || value == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    graph_param *found = graph_find_param(node, param);
    if (found == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    uint32_t bits = atomic_load_explicit(&found->published, memory_order_relaxed);
    memcpy(value, &bits, sizeof(*value));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_set_param(sulfur_audio_node *node, sulfur_audio_param param, float value)
{
    if (!isfinite(value)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    graph_param *found = NULL;
    sulfur_status status = control_param(node, param, &found);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = graph_post(node->graph, &(graph_command){
                                         .type = GRAPH_COMMAND_PARAM_SET,
                                         .node = node,
                                         .index = (uint32_t)(found - node->params),
                                         .event = {.type = GRAPH_EVENT_SET, .value = value},
                                     });
    if (status == SULFUR_STATUS_SUCCESS) {
        graph_timeline_reset(&found->control, value);
    }
    return status;
}

sulfur_status sulfur_audio_node_set_param_at(sulfur_audio_node *node, sulfur_audio_param param, float value,
                                             uint64_t frame)
{
    if (!isfinite(value)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return schedule_event(node, param, &(graph_event){.type = GRAPH_EVENT_SET, .frame = frame, .value = value});
}

sulfur_status sulfur_audio_node_ramp_param(sulfur_audio_node *node, sulfur_audio_param param, float value,
                                           uint64_t frame, sulfur_audio_param_ramp ramp)
{
    if (!isfinite(value) || (ramp != SULFUR_AUDIO_PARAM_LINEAR && ramp != SULFUR_AUDIO_PARAM_EXPONENTIAL) ||
        (ramp == SULFUR_AUDIO_PARAM_EXPONENTIAL && value == 0.0f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    graph_event_type type = ramp == SULFUR_AUDIO_PARAM_LINEAR ? GRAPH_EVENT_LINEAR : GRAPH_EVENT_EXPONENTIAL;
    return schedule_event(node, param, &(graph_event){.type = type, .frame = frame, .value = value});
}

sulfur_status sulfur_audio_node_approach_param(sulfur_audio_node *node, sulfur_audio_param param, float target,
                                               uint64_t frame, double time_constant_frames)
{
    if (!isfinite(target) || !isfinite(time_constant_frames) || time_constant_frames < 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return schedule_event(node, param,
                          &(graph_event){
                              .type = GRAPH_EVENT_TARGET,
                              .frame = frame,
                              .value = target,
                              .time_constant = time_constant_frames,
                          });
}

sulfur_status sulfur_audio_node_cancel_param(sulfur_audio_node *node, sulfur_audio_param param, uint64_t frame)
{
    graph_param *found = NULL;
    sulfur_status status = control_param(node, param, &found);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = graph_post(node->graph, &(graph_command){
                                         .type = GRAPH_COMMAND_PARAM_CANCEL,
                                         .node = node,
                                         .index = (uint32_t)(found - node->params),
                                         .event = {.frame = frame},
                                     });
    if (status == SULFUR_STATUS_SUCCESS) {
        graph_timeline_cancel(&found->control, frame);
    }
    return status;
}
