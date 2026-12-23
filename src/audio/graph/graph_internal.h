#ifndef SULFUR_AUDIO_GRAPH_INTERNAL_H
#define SULFUR_AUDIO_GRAPH_INTERNAL_H

#include <sulfur/audio/graph.h>

#include <stdatomic.h>

#define GRAPH_NO_EDGE UINT32_MAX
#define GRAPH_NO_PARAM UINT32_MAX

enum {
    GRAPH_LOCK_COUNT = 1U,
    GRAPH_LOCK_MODE = 2U,
    GRAPH_LOCK_INTERPRETATION = 4U,
    GRAPH_LOCK_STEREO = 8U,
};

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
    uint32_t param;
    bool in_use;
    bool connected;
    bool linked;
    uint32_t next;
} graph_edge;

typedef enum graph_event_type {
    GRAPH_EVENT_SET = 1,
    GRAPH_EVENT_LINEAR,
    GRAPH_EVENT_EXPONENTIAL,
    GRAPH_EVENT_TARGET,
} graph_event_type;

typedef struct graph_event {
    graph_event_type type;
    uint64_t frame;
    float value;
    double time_constant;
} graph_event;

typedef struct graph_timeline {
    graph_event events[SULFUR_AUDIO_PARAM_EVENT_CAPACITY];
    size_t count;
    uint64_t frame;
    double value;
    bool approaching;
    float target;
    double time_constant;
} graph_timeline;

typedef struct graph_param {
    sulfur_audio_param name;
    sulfur_audio_param_information info;
    graph_timeline control;
    graph_timeline render;
    uint32_t first_edge;
    float *values;
    bool constant;
    atomic_uint_least32_t published;
} graph_param;

typedef struct graph_schedule {
    bool started;
    bool stopping;
    uint64_t start;
    uint64_t stop;
} graph_schedule;

typedef void (*graph_release_fn)(void *object);

typedef enum graph_command_type {
    GRAPH_COMMAND_INSERT = 1,
    GRAPH_COMMAND_REMOVE,
    GRAPH_COMMAND_LINK,
    GRAPH_COMMAND_UNLINK,
    GRAPH_COMMAND_PARAM_EVENT,
    GRAPH_COMMAND_PARAM_SET,
    GRAPH_COMMAND_PARAM_CANCEL,
    GRAPH_COMMAND_START,
    GRAPH_COMMAND_STOP,
    GRAPH_COMMAND_CHANNELS,
    GRAPH_COMMAND_NODE,
    GRAPH_COMMAND_BYPASS,
} graph_command_type;

typedef struct graph_command {
    graph_command_type type;
    sulfur_audio_node *node;
    uint32_t edge;
    uint32_t index;
    graph_event event;
    sulfur_audio_channel_configuration channels;
    double values[4];
    void *object;
    graph_release_fn release;
} graph_command;

typedef struct graph_retired {
    sulfur_audio_node *node;
    void *object;
    graph_release_fn release;
    uint32_t edge;
} graph_retired;

typedef struct graph_node_type {
    sulfur_audio_node_kind kind;
    void (*process)(sulfur_audio_node *node, uint64_t frame);
    void (*apply)(sulfur_audio_node *node, const graph_command *command);
    void (*release)(sulfur_audio_node *node);
    void (*write)(sulfur_audio_node *node);
    bool breaks_cycles;
} graph_node_type;

struct sulfur_audio_node {
    sulfur_audio_graph *graph;
    const graph_node_type *type;
    uint32_t input_count;
    uint32_t output_count;
    graph_port *inputs;
    graph_port *outputs;
    graph_param *params;
    uint32_t param_count;
    sulfur_audio_channel_configuration control_channels;
    sulfur_audio_channel_configuration channels;
    uint32_t channel_locks;
    bool scheduled;
    graph_schedule control_schedule;
    graph_schedule schedule;
    atomic_int playback_state;
    void *state;
    bool destroyed;
    size_t active_index;
    uint32_t visit_mark;
    uint32_t render_mark;
    uint32_t pending_sources;
    bool feedback;
    bool bypass;
};

struct sulfur_audio_graph {
    sulfur_audio_format format;
    const sulfur_math_executor *render_executor;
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
    atomic_uint_least64_t rendered_frame;
    size_t pending_swaps;
    sulfur_audio_periodic_wave *builtin_waves[3];

    sulfur_audio_node **render_search;
    uint32_t render_generation;
    sulfur_audio_node **active;
    size_t active_count;
    sulfur_audio_node **order;
    size_t order_count;
    bool topology_changed;

    sulfur_audio_node *output;
    sulfur_audio_buffer_view output_view;
    float *scratch;
    bool rendering;
    uint64_t next_frame;
    uint64_t block_frame;
    size_t block_offset;
};

sulfur_status graph_node_create(sulfur_audio_graph *graph, const graph_node_type *type, uint32_t input_count,
                                uint32_t output_count, size_t state_size, sulfur_audio_node **node);
sulfur_status graph_node_add_params(sulfur_audio_node *node, const sulfur_audio_param *names,
                                    const sulfur_audio_param_information *infos, uint32_t count);
void graph_node_free(sulfur_audio_node *node);
sulfur_status graph_node_insert(sulfur_audio_node *node);
sulfur_status graph_post(sulfur_audio_graph *graph, const graph_command *command);
size_t graph_command_space(sulfur_audio_graph *graph);
void graph_collect(sulfur_audio_graph *graph);
float *graph_channel(const sulfur_audio_graph *graph, const graph_port *port, uint32_t channel);
void graph_silence(const sulfur_audio_graph *graph, graph_port *port, uint32_t channel_count);
graph_param *graph_find_param(const sulfur_audio_node *node, sulfur_audio_param name);
void graph_mix_to_mono(const sulfur_audio_graph *graph, const graph_port *source, float *destination);
void graph_mix_add(const sulfur_audio_graph *graph, const graph_port *source, graph_port *destination,
                   sulfur_audio_channel_interpretation interpretation);
void graph_gather_input(sulfur_audio_node *node, graph_port *port);
void graph_node_lock_channels(sulfur_audio_node *node, uint32_t channel_count, sulfur_audio_channel_count_mode mode,
                              uint32_t locks);

void graph_timeline_reset(graph_timeline *timeline, float value);
void graph_timeline_advance(graph_timeline *timeline, uint64_t frame);
bool graph_timeline_insert(graph_timeline *timeline, const graph_event *event);
void graph_timeline_cancel(graph_timeline *timeline, uint64_t frame);
void graph_param_apply(graph_param *param, const graph_command *command);
void graph_param_render(sulfur_audio_graph *graph, graph_param *param, uint64_t frame);

bool graph_reserve_swap(sulfur_audio_graph *graph);
void graph_retire_swap(sulfur_audio_graph *graph, void *object, graph_release_fn release);
void graph_release_wave(void *wave);
float graph_wave_sample(const sulfur_audio_periodic_wave *wave, double phase, double cycles_per_frame);
sulfur_status graph_wave_builtin(sulfur_audio_oscillator_type type, sulfur_audio_periodic_wave **wave);

void graph_schedule_apply(sulfur_audio_node *node, const graph_command *command);
bool graph_schedule_span(sulfur_audio_node *node, uint64_t frame, uint32_t *first, uint32_t *end);

#endif
