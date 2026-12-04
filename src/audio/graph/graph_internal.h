#ifndef SULFUR_AUDIO_GRAPH_INTERNAL_H
#define SULFUR_AUDIO_GRAPH_INTERNAL_H

#include <sulfur/audio/graph.h>

#include <stdatomic.h>

#define GRAPH_NO_EDGE UINT32_MAX

typedef struct graph_port {
    float *samples;
    uint32_t channel_count;
    uint32_t first_edge;
} graph_port;

typedef struct graph_edge {
    sulfur_audio_node *source;
    uint32_t output;
    sulfur_audio_node *destination;
    uint32_t input;
    bool in_use;
    bool connected;
    bool linked;
    uint32_t next;
} graph_edge;

typedef enum graph_command_type {
    GRAPH_COMMAND_INSERT = 1,
    GRAPH_COMMAND_LINK,
    GRAPH_COMMAND_UNLINK,
} graph_command_type;

typedef struct graph_command {
    graph_command_type type;
    sulfur_audio_node *node;
    uint32_t edge;
} graph_command;

typedef struct graph_retired {
    uint32_t edge;
} graph_retired;

typedef struct graph_node_type {
    sulfur_audio_node_kind kind;
    void (*process)(sulfur_audio_node *node, uint64_t frame);
    void (*release)(sulfur_audio_node *node);
} graph_node_type;

struct sulfur_audio_node {
    sulfur_audio_graph *graph;
    const graph_node_type *type;
    uint32_t input_count;
    uint32_t output_count;
    graph_port *inputs;
    graph_port *outputs;
    void *state;
    uint32_t visit_mark;
    uint32_t pending_sources;
};

struct sulfur_audio_graph {
    sulfur_audio_format format;
    uint32_t block_frames;
    uint32_t channel_capacity;
    size_t node_capacity;
    size_t connection_capacity;
    size_t command_capacity;
    size_t retired_capacity;

    sulfur_audio_node **nodes;
    size_t node_count;
    sulfur_audio_node **search;
    uint32_t visit_generation;
    graph_edge *edges;

    graph_command *commands;
    atomic_size_t command_write;
    atomic_size_t command_read;
    graph_retired *retired;
    atomic_size_t retired_write;
    atomic_size_t retired_read;

    sulfur_audio_node **active;
    size_t active_count;
    sulfur_audio_node **order;
    size_t order_count;
    bool topology_changed;

    sulfur_audio_node *output;
    sulfur_audio_buffer_view output_view;
    bool rendering;
    uint64_t next_frame;
    uint64_t block_frame;
    size_t block_offset;
};

sulfur_status graph_node_create(sulfur_audio_graph *graph, const graph_node_type *type, uint32_t input_count,
                                uint32_t output_count, size_t state_size, sulfur_audio_node **node);
void graph_node_free(sulfur_audio_node *node);
sulfur_status graph_node_insert(sulfur_audio_node *node);
sulfur_status graph_post(sulfur_audio_graph *graph, const graph_command *command);
void graph_collect(sulfur_audio_graph *graph);
float *graph_channel(const sulfur_audio_graph *graph, const graph_port *port, uint32_t channel);
void graph_silence(const sulfur_audio_graph *graph, graph_port *port, uint32_t channel_count);

#endif
