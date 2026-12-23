#include "graph_internal.h"

#include <stdlib.h>
#include <string.h>

static void process_output(sulfur_audio_node *node, uint64_t frame)
{
    (void)node;
    (void)frame;
}

static const graph_node_type output_type = {
    .kind = SULFUR_AUDIO_NODE_OUTPUT,
    .process = process_output,
};

float *graph_channel(const sulfur_audio_graph *graph, const graph_port *port, uint32_t channel)
{
    return port->samples + (size_t)channel * graph->block_frames;
}

void graph_silence(const sulfur_audio_graph *graph, graph_port *port, uint32_t channel_count)
{
    port->channel_count = channel_count;
    memset(port->samples, 0, (size_t)channel_count * graph->block_frames * sizeof(float));
}

sulfur_status graph_node_create(sulfur_audio_graph *graph, const graph_node_type *type, uint32_t input_count,
                                uint32_t output_count, size_t state_size, sulfur_audio_node **node)
{
    *node = NULL;
    graph_collect(graph);
    if (graph->node_count == graph->node_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t port_samples = (size_t)graph->channel_capacity * graph->block_frames;
    size_t port_count = (size_t)input_count + output_count;
    sulfur_audio_node *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->graph = graph;
    created->type = type;
    created->input_count = input_count;
    created->output_count = output_count;
    atomic_init(&created->playback_state, SULFUR_AUDIO_SOUND_STOPPED);
    created->channels = (sulfur_audio_channel_configuration){
        .channel_count = 2U,
        .mode = SULFUR_AUDIO_CHANNELS_MAX,
        .interpretation = SULFUR_AUDIO_INTERPRETATION_SPEAKERS,
    };
    created->control_channels = created->channels;
    created->inputs = port_count > 0U ? calloc(port_count, sizeof(graph_port)) : NULL;
    float *samples = port_count > 0U ? calloc(port_count * port_samples, sizeof(float)) : NULL;
    created->state = state_size > 0U ? calloc(1, state_size) : NULL;
    if ((port_count > 0U && (created->inputs == NULL || samples == NULL)) ||
        (state_size > 0U && created->state == NULL)) {
        free(samples);
        free(created->inputs);
        free(created->state);
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->outputs = created->inputs + input_count;
    for (size_t index = 0U; index < port_count; index++) {
        created->inputs[index].samples = samples + index * port_samples;
        created->inputs[index].channel_count = 1U;
        created->inputs[index].first_edge = GRAPH_NO_EDGE;
    }
    *node = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status graph_node_add_params(sulfur_audio_node *node, const sulfur_audio_param *names,
                                    const sulfur_audio_param_information *infos, uint32_t count)
{
    sulfur_audio_graph *graph = node->graph;
    node->params = calloc(count, sizeof(*node->params));
    float *values = calloc((size_t)count * graph->block_frames, sizeof(float));
    if (node->params == NULL || values == NULL) {
        free(values);
        free(node->params);
        node->params = NULL;
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    node->param_count = count;
    for (uint32_t index = 0U; index < count; index++) {
        graph_param *param = &node->params[index];
        param->name = names[index];
        param->info = infos[index];
        param->first_edge = GRAPH_NO_EDGE;
        param->values = values + (size_t)index * graph->block_frames;
        graph_timeline_reset(&param->control, infos[index].default_value);
        graph_timeline_reset(&param->render, infos[index].default_value);
        uint32_t bits = 0U;
        memcpy(&bits, &infos[index].default_value, sizeof(bits));
        atomic_init(&param->published, bits);
    }
    return SULFUR_STATUS_SUCCESS;
}

graph_param *graph_find_param(const sulfur_audio_node *node, sulfur_audio_param name)
{
    for (uint32_t index = 0U; index < node->param_count; index++) {
        if (node->params[index].name == name) {
            return &node->params[index];
        }
    }
    return NULL;
}

void graph_node_free(sulfur_audio_node *node)
{
    if (node->type->release != NULL) {
        node->type->release(node);
    }
    if (node->inputs != NULL) {
        free(node->inputs[0].samples);
    }
    if (node->params != NULL) {
        free(node->params[0].values);
    }
    free(node->params);
    free(node->inputs);
    free(node->state);
    free(node);
}

size_t graph_command_space(sulfur_audio_graph *graph)
{
    size_t write = atomic_load_explicit(&graph->command_write, memory_order_relaxed);
    size_t read = atomic_load_explicit(&graph->command_read, memory_order_acquire);
    return graph->command_capacity - (write - read);
}

sulfur_status graph_post(sulfur_audio_graph *graph, const graph_command *command)
{
    size_t write = atomic_load_explicit(&graph->command_write, memory_order_relaxed);
    size_t read = atomic_load_explicit(&graph->command_read, memory_order_acquire);
    if (write - read == graph->command_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    graph->commands[write % graph->command_capacity] = *command;
    atomic_store_explicit(&graph->command_write, write + 1U, memory_order_release);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status graph_node_insert(sulfur_audio_node *node)
{
    sulfur_audio_graph *graph = node->graph;
    sulfur_status status = graph_post(graph, &(graph_command){.type = GRAPH_COMMAND_INSERT, .node = node});
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(node);
        return status;
    }
    graph->nodes[graph->node_count++] = node;
    return SULFUR_STATUS_SUCCESS;
}

static void retire(sulfur_audio_graph *graph, graph_retired retired)
{
    size_t write = atomic_load_explicit(&graph->retired_write, memory_order_relaxed);
    graph->retired[write % graph->retired_capacity] = retired;
    atomic_store_explicit(&graph->retired_write, write + 1U, memory_order_release);
}

void graph_retire_swap(sulfur_audio_graph *graph, void *object, graph_release_fn release)
{
    retire(graph, (graph_retired){.object = object, .release = release, .edge = GRAPH_NO_EDGE});
}

bool graph_reserve_swap(sulfur_audio_graph *graph)
{
    graph_collect(graph);
    return graph->pending_swaps < graph->node_capacity;
}

static void release_node(sulfur_audio_graph *graph, sulfur_audio_node *node)
{
    for (size_t index = 0U; index < graph->node_count; index++) {
        if (graph->nodes[index] == node) {
            graph->nodes[index] = graph->nodes[--graph->node_count];
            break;
        }
    }
    graph_node_free(node);
}

void graph_collect(sulfur_audio_graph *graph)
{
    size_t read = atomic_load_explicit(&graph->retired_read, memory_order_relaxed);
    size_t write = atomic_load_explicit(&graph->retired_write, memory_order_acquire);
    for (; read != write; read++) {
        graph_retired retired = graph->retired[read % graph->retired_capacity];
        if (retired.node != NULL) {
            release_node(graph, retired.node);
        } else if (retired.edge == GRAPH_NO_EDGE) {
            if (retired.release != NULL) {
                retired.release(retired.object);
            }
            graph->pending_swaps--;
        } else {
            graph->edges[retired.edge].in_use = false;
        }
    }
    atomic_store_explicit(&graph->retired_read, read, memory_order_release);
}

sulfur_status sulfur_audio_graph_collect(sulfur_audio_graph *graph, size_t *pending_nodes)
{
    if (graph == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    graph_collect(graph);
    if (pending_nodes != NULL) {
        size_t pending = 0U;
        for (size_t index = 0U; index < graph->node_count; index++) {
            pending += graph->nodes[index]->destroyed ? 1U : 0U;
        }
        *pending_nodes = pending;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_graph_create(const sulfur_audio_graph_description *desc, sulfur_audio_graph **graph)
{
    if (graph != NULL) {
        *graph = NULL;
    }
    if (desc == NULL || graph == NULL || desc->node_capacity == 0U || desc->connection_capacity == 0U ||
        desc->connection_capacity >= GRAPH_NO_EDGE ||
        sulfur_audio_format_validate(&desc->format) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t block_frames = desc->block_frames == 0U ? SULFUR_AUDIO_GRAPH_BLOCK_FRAMES : desc->block_frames;
    uint32_t channel_capacity = desc->channel_capacity == 0U ? desc->format.channel_count : desc->channel_capacity;
    if (channel_capacity < 2U) {
        channel_capacity = 2U;
    }
    if (channel_capacity < desc->format.channel_count || channel_capacity > SULFUR_AUDIO_MAX_CHANNELS ||
        block_frames > 65536U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t node_capacity = desc->node_capacity + 1U;
    size_t command_capacity = desc->command_capacity == 0U
                                  ? 4U * (node_capacity + desc->connection_capacity) + 64U
                                  : desc->command_capacity;
    sulfur_audio_graph *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->format = desc->format;
    created->block_frames = block_frames;
    created->channel_capacity = channel_capacity;
    created->node_capacity = node_capacity;
    created->connection_capacity = desc->connection_capacity;
    created->command_capacity = command_capacity;
    created->retired_capacity = 2U * node_capacity + desc->connection_capacity;
    created->nodes = calloc(node_capacity, sizeof(*created->nodes));
    created->search = calloc(node_capacity, sizeof(*created->search));
    created->render_search = calloc(node_capacity, sizeof(*created->render_search));
    created->active = calloc(node_capacity, sizeof(*created->active));
    created->order = calloc(node_capacity, sizeof(*created->order));
    created->edges = calloc(desc->connection_capacity, sizeof(*created->edges));
    created->commands = calloc(command_capacity, sizeof(*created->commands));
    created->retired = calloc(created->retired_capacity, sizeof(*created->retired));
    created->scratch = calloc((size_t)channel_capacity * block_frames, sizeof(float));
    atomic_init(&created->command_write, 0U);
    atomic_init(&created->command_read, 0U);
    atomic_init(&created->retired_write, 0U);
    atomic_init(&created->retired_read, 0U);
    atomic_init(&created->rendered_frame, 0U);
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (created->nodes != NULL && created->search != NULL && created->render_search != NULL &&
        created->active != NULL && created->order != NULL &&
        created->edges != NULL && created->commands != NULL && created->retired != NULL &&
        created->scratch != NULL) {
        status = graph_node_create(created, &output_type, 1U, 0U, 0U, &created->output);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = graph_node_insert(created->output);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        created->output = NULL;
        sulfur_audio_graph_destroy(created);
        return status;
    }
    created->output->inputs[0].channel_count = desc->format.channel_count;
    graph_node_lock_channels(created->output, desc->format.channel_count, SULFUR_AUDIO_CHANNELS_EXPLICIT,
                             GRAPH_LOCK_COUNT | GRAPH_LOCK_MODE);
    created->output_view.format = desc->format;
    created->output_view.format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    created->output_view.format.layout = SULFUR_AUDIO_PLANAR;
    created->output_view.frames = block_frames;
    for (uint32_t channel = 0U; channel < desc->format.channel_count; channel++) {
        created->output_view.planes[channel] = graph_channel(created, &created->output->inputs[0], channel);
    }
    *graph = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_graph_destroy(sulfur_audio_graph *graph)
{
    if (graph == NULL) {
        return;
    }
    if (graph->retired != NULL) {
        graph_collect(graph);
    }
    if (graph->commands != NULL) {
        size_t write = atomic_load_explicit(&graph->command_write, memory_order_acquire);
        for (size_t read = atomic_load_explicit(&graph->command_read, memory_order_relaxed); read != write; read++) {
            const graph_command *command = &graph->commands[read % graph->command_capacity];
            if (command->release != NULL) {
                command->release(command->object);
            }
        }
    }
    if (graph->nodes != NULL) {
        for (size_t index = 0U; index < graph->node_count; index++) {
            graph_node_free(graph->nodes[index]);
        }
    }
    for (size_t index = 0U; index < sizeof(graph->builtin_waves) / sizeof(graph->builtin_waves[0]); index++) {
        sulfur_audio_periodic_wave_destroy(graph->builtin_waves[index]);
    }
    free(graph->scratch);
    free(graph->retired);
    free(graph->commands);
    free(graph->edges);
    free(graph->order);
    free(graph->active);
    free(graph->render_search);
    free(graph->search);
    free(graph->nodes);
    free(graph);
}

sulfur_status sulfur_audio_graph_get_format(const sulfur_audio_graph *graph, sulfur_audio_format *format)
{
    if (graph == NULL || format == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *format = graph->format;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_graph_get_output(sulfur_audio_graph *graph, sulfur_audio_node **output)
{
    if (graph == NULL || output == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *output = graph->output;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_set_bypass(sulfur_audio_node *node, bool bypass)
{
    if (node == NULL || node->destroyed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (node->input_count != 1U || node->output_count != 1U ||
        node->type->kind == SULFUR_AUDIO_NODE_CHANNEL_SELECTOR ||
        node->type->kind == SULFUR_AUDIO_NODE_CHANNEL_SPLITTER ||
        node->type->kind == SULFUR_AUDIO_NODE_CHANNEL_MERGER) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    graph_collect(node->graph);
    return graph_post(node->graph,
        &(graph_command){.type = GRAPH_COMMAND_BYPASS, .node = node, .index = bypass});
}

sulfur_status sulfur_audio_node_get_information(const sulfur_audio_node *node, sulfur_audio_node_information *info)
{
    if (node == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = (sulfur_audio_node_information){
        .kind = node->type->kind,
        .input_count = node->input_count,
        .output_count = node->output_count,
    };
    return SULFUR_STATUS_SUCCESS;
}

static bool closes_cycle_without_delay(sulfur_audio_graph *graph, sulfur_audio_node *from,
                                       const sulfur_audio_node *target)
{
    if (from->type->breaks_cycles || target->type->breaks_cycles) {
        return false;
    }
    uint32_t mark = ++graph->visit_generation;
    size_t depth = 0U;
    graph->search[depth++] = from;
    from->visit_mark = mark;
    while (depth > 0U) {
        sulfur_audio_node *node = graph->search[--depth];
        if (node == target) {
            return true;
        }
        for (size_t index = 0U; index < graph->connection_capacity; index++) {
            const graph_edge *edge = &graph->edges[index];
            if (edge->connected && edge->source == node && edge->destination->visit_mark != mark &&
                !edge->destination->type->breaks_cycles) {
                edge->destination->visit_mark = mark;
                graph->search[depth++] = edge->destination;
            }
        }
    }
    return false;
}

static graph_edge *find_edge(sulfur_audio_graph *graph, const sulfur_audio_node *source, uint32_t output,
                             const sulfur_audio_node *destination, uint32_t input, uint32_t param)
{
    for (size_t index = 0U; index < graph->connection_capacity; index++) {
        graph_edge *edge = &graph->edges[index];
        if (edge->connected && edge->source == source && edge->output == output &&
            edge->destination == destination && edge->input == input && edge->param == param) {
            return edge;
        }
    }
    return NULL;
}

static bool connectable(const sulfur_audio_node *source, uint32_t output, const sulfur_audio_node *destination)
{
    return source != NULL && destination != NULL && source->graph == destination->graph && !source->destroyed &&
           !destination->destroyed && output < source->output_count;
}

static sulfur_status connect_edge(sulfur_audio_node *source, uint32_t output, sulfur_audio_node *destination,
                                  uint32_t input, uint32_t param)
{
    sulfur_audio_graph *graph = source->graph;
    graph_collect(graph);
    if (find_edge(graph, source, output, destination, input, param) != NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (closes_cycle_without_delay(graph, destination, source)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t slot = 0U;
    while (slot < graph->connection_capacity && graph->edges[slot].in_use) {
        slot++;
    }
    if (slot == graph->connection_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    graph->edges[slot] = (graph_edge){
        .source = source,
        .output = output,
        .destination = destination,
        .input = input,
        .param = param,
        .next = GRAPH_NO_EDGE,
    };
    sulfur_status status = graph_post(graph, &(graph_command){.type = GRAPH_COMMAND_LINK, .edge = slot});
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    graph->edges[slot].in_use = true;
    graph->edges[slot].connected = true;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status disconnect_edge(sulfur_audio_node *source, uint32_t output, sulfur_audio_node *destination,
                                     uint32_t input, uint32_t param)
{
    sulfur_audio_graph *graph = source->graph;
    graph_collect(graph);
    graph_edge *edge = find_edge(graph, source, output, destination, input, param);
    if (edge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status =
        graph_post(graph, &(graph_command){.type = GRAPH_COMMAND_UNLINK, .edge = (uint32_t)(edge - graph->edges)});
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    edge->connected = false;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_connect(sulfur_audio_node *source, uint32_t output, sulfur_audio_node *destination,
                                        uint32_t input)
{
    if (!connectable(source, output, destination) || input >= destination->input_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return connect_edge(source, output, destination, input, GRAPH_NO_PARAM);
}

sulfur_status sulfur_audio_node_disconnect(sulfur_audio_node *source, uint32_t output,
                                           sulfur_audio_node *destination, uint32_t input)
{
    if (source == NULL || destination == NULL || source->graph != destination->graph) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return disconnect_edge(source, output, destination, input, GRAPH_NO_PARAM);
}

sulfur_status sulfur_audio_node_connect_param(sulfur_audio_node *source, uint32_t output,
                                              sulfur_audio_node *destination, sulfur_audio_param param)
{
    if (!connectable(source, output, destination)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const graph_param *found = graph_find_param(destination, param);
    if (found == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return connect_edge(source, output, destination, 0U, (uint32_t)(found - destination->params));
}

sulfur_status sulfur_audio_node_disconnect_param(sulfur_audio_node *source, uint32_t output,
                                                 sulfur_audio_node *destination, sulfur_audio_param param)
{
    if (source == NULL || destination == NULL || source->graph != destination->graph) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const graph_param *found = graph_find_param(destination, param);
    if (found == NULL) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return disconnect_edge(source, output, destination, 0U, (uint32_t)(found - destination->params));
}

sulfur_status sulfur_audio_node_destroy(sulfur_audio_node *node)
{
    if (node == NULL || node->destroyed || node == node->graph->output) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_graph *graph = node->graph;
    graph_collect(graph);
    size_t needed = 1U;
    for (size_t index = 0U; index < graph->connection_capacity; index++) {
        const graph_edge *edge = &graph->edges[index];
        needed += edge->connected && (edge->source == node || edge->destination == node) ? 1U : 0U;
    }
    if (graph_command_space(graph) < needed) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (size_t index = 0U; index < graph->connection_capacity; index++) {
        graph_edge *edge = &graph->edges[index];
        if (edge->connected && (edge->source == node || edge->destination == node)) {
            graph_post(graph, &(graph_command){.type = GRAPH_COMMAND_UNLINK, .edge = (uint32_t)index});
            edge->connected = false;
        }
    }
    graph_post(graph, &(graph_command){.type = GRAPH_COMMAND_REMOVE, .node = node});
    node->destroyed = true;
    return SULFUR_STATUS_SUCCESS;
}

static uint32_t *edge_list(const graph_edge *edge)
{
    if (edge->param != GRAPH_NO_PARAM) {
        return &edge->destination->params[edge->param].first_edge;
    }
    return &edge->destination->inputs[edge->input].first_edge;
}

static void link_edge(sulfur_audio_graph *graph, uint32_t index)
{
    graph_edge *edge = &graph->edges[index];
    uint32_t *first = edge_list(edge);
    edge->next = *first;
    edge->linked = true;
    *first = index;
}

static void unlink_edge(sulfur_audio_graph *graph, uint32_t index)
{
    graph_edge *edge = &graph->edges[index];
    uint32_t *link = edge_list(edge);
    while (*link != index) {
        link = &graph->edges[*link].next;
    }
    *link = edge->next;
    edge->linked = false;
    retire(graph, (graph_retired){.edge = index});
}

static void remove_node(sulfur_audio_graph *graph, sulfur_audio_node *node)
{
    size_t index = node->active_index;
    graph->active[index] = graph->active[--graph->active_count];
    graph->active[index]->active_index = index;
    retire(graph, (graph_retired){.node = node, .edge = GRAPH_NO_EDGE});
}

static void apply_commands(sulfur_audio_graph *graph)
{
    size_t read = atomic_load_explicit(&graph->command_read, memory_order_relaxed);
    size_t write = atomic_load_explicit(&graph->command_write, memory_order_acquire);
    for (; read != write; read++) {
        const graph_command *command = &graph->commands[read % graph->command_capacity];
        switch (command->type) {
        case GRAPH_COMMAND_INSERT:
            command->node->active_index = graph->active_count;
            graph->active[graph->active_count++] = command->node;
            graph->topology_changed = true;
            break;
        case GRAPH_COMMAND_REMOVE:
            remove_node(graph, command->node);
            graph->topology_changed = true;
            break;
        case GRAPH_COMMAND_LINK:
            link_edge(graph, command->edge);
            graph->topology_changed = true;
            break;
        case GRAPH_COMMAND_UNLINK:
            unlink_edge(graph, command->edge);
            graph->topology_changed = true;
            break;
        case GRAPH_COMMAND_PARAM_EVENT:
        case GRAPH_COMMAND_PARAM_SET:
        case GRAPH_COMMAND_PARAM_CANCEL:
            graph_param_apply(&command->node->params[command->index], command);
            break;
        case GRAPH_COMMAND_START:
        case GRAPH_COMMAND_STOP:
            graph_schedule_apply(command->node, command);
            break;
        case GRAPH_COMMAND_CHANNELS:
            command->node->channels = command->channels;
            break;
        case GRAPH_COMMAND_NODE:
            command->node->type->apply(command->node, command);
            break;
        case GRAPH_COMMAND_BYPASS:
            command->node->bypass = command->index != 0U;
            break;
        }
    }
    atomic_store_explicit(&graph->command_read, read, memory_order_release);
}

static bool feeds_itself(sulfur_audio_graph *graph, sulfur_audio_node *start)
{
    uint32_t mark = ++graph->render_generation;
    size_t depth = 0U;
    graph->render_search[depth++] = start;
    while (depth > 0U) {
        const sulfur_audio_node *node = graph->render_search[--depth];
        for (size_t index = 0U; index < graph->connection_capacity; index++) {
            const graph_edge *edge = &graph->edges[index];
            if (!edge->linked || edge->source != node) {
                continue;
            }
            if (edge->destination == start) {
                return true;
            }
            if (edge->destination->render_mark != mark) {
                edge->destination->render_mark = mark;
                graph->render_search[depth++] = edge->destination;
            }
        }
    }
    return false;
}

static bool orders_after_source(const graph_edge *edge)
{
    return edge->linked && !edge->destination->feedback;
}

static void order_nodes(sulfur_audio_graph *graph)
{
    for (size_t index = 0U; index < graph->active_count; index++) {
        sulfur_audio_node *node = graph->active[index];
        node->pending_sources = 0U;
        node->feedback = node->type->breaks_cycles && feeds_itself(graph, node);
    }
    for (size_t index = 0U; index < graph->connection_capacity; index++) {
        if (orders_after_source(&graph->edges[index])) {
            graph->edges[index].destination->pending_sources++;
        }
    }
    graph->order_count = 0U;
    for (size_t index = 0U; index < graph->active_count; index++) {
        if (graph->active[index]->pending_sources == 0U) {
            graph->order[graph->order_count++] = graph->active[index];
        }
    }
    for (size_t position = 0U; position < graph->order_count; position++) {
        const sulfur_audio_node *node = graph->order[position];
        for (size_t index = 0U; index < graph->connection_capacity; index++) {
            graph_edge *edge = &graph->edges[index];
            if (orders_after_source(edge) && edge->source == node && --edge->destination->pending_sources == 0U) {
                graph->order[graph->order_count++] = edge->destination;
            }
        }
    }
    graph->topology_changed = false;
}

static void render_block(sulfur_audio_graph *graph, uint64_t frame)
{
    for (size_t position = 0U; position < graph->order_count; position++) {
        sulfur_audio_node *node = graph->order[position];
        for (uint32_t input = 0U; input < node->input_count && !node->feedback; input++) {
            graph_gather_input(node, &node->inputs[input]);
        }
        for (uint32_t param = 0U; param < node->param_count; param++) {
            graph_param_render(graph, &node->params[param], frame);
        }
        node->type->process(node, frame);
        if (node->bypass && !node->feedback) {
            node->outputs[0].channel_count = node->inputs[0].channel_count;
            memcpy(node->outputs[0].samples, node->inputs[0].samples,
                   (size_t)node->inputs[0].channel_count * graph->block_frames * sizeof(float));
        }
    }
    for (size_t position = 0U; position < graph->order_count; position++) {
        sulfur_audio_node *node = graph->order[position];
        if (node->feedback) {
            graph_gather_input(node, &node->inputs[0]);
            node->type->write(node);
        }
    }
}

static bool same_timeline(const sulfur_audio_format *first, const sulfur_audio_format *second)
{
    return first->sample_rate == second->sample_rate && first->channel_count == second->channel_count &&
           memcmp(first->channels, second->channels, first->channel_count * sizeof(first->channels[0])) == 0;
}

sulfur_status sulfur_audio_graph_render_accelerated(sulfur_audio_graph *graph, const sulfur_math_executor *executor,
                                                    uint64_t frame, const sulfur_audio_buffer_view *destination)
{
    if (graph == NULL || destination == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_buffer_view_validate(destination);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (!same_timeline(&destination->format, &graph->format)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (destination->frames > UINT64_MAX - frame - graph->block_frames) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    if (!graph->rendering || frame != graph->next_frame) {
        graph->rendering = true;
        graph->block_frame = frame;
        graph->block_offset = graph->block_frames;
        graph->next_frame = frame;
    }
    apply_commands(graph);
    if (graph->topology_changed) {
        order_nodes(graph);
    }
    for (size_t done = 0U; done < destination->frames;) {
        if (graph->block_offset == graph->block_frames) {
            graph->render_executor = executor;
            render_block(graph, graph->block_frame);
            graph->render_executor = NULL;
            atomic_store_explicit(&graph->rendered_frame, graph->block_frame, memory_order_release);
            graph->block_frame += graph->block_frames;
            graph->block_offset = 0U;
        }
        size_t available = graph->block_frames - graph->block_offset;
        size_t frames = destination->frames - done < available ? destination->frames - done : available;
        sulfur_audio_buffer_view block;
        sulfur_audio_buffer_view part;
        sulfur_audio_buffer_view_slice(&graph->output_view, graph->block_offset, frames, &block);
        sulfur_audio_buffer_view_slice(destination, done, frames, &part);
        sulfur_audio_buffer_view_convert(&block, &part);
        graph->block_offset += frames;
        done += frames;
    }
    graph->next_frame = frame + destination->frames;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_graph_render(sulfur_audio_graph *graph, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination)
{
    return sulfur_audio_graph_render_accelerated(graph, NULL, frame, destination);
}

sulfur_status sulfur_audio_graph_generate(void *graph, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                          size_t *frames_generated)
{
    if (frames_generated != NULL) {
        *frames_generated = 0U;
    }
    if (frames_generated == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_graph_render(graph, frame, destination);
    if (status == SULFUR_STATUS_SUCCESS) {
        *frames_generated = destination->frames;
    }
    return status;
}
