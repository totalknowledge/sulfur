#ifndef SULFUR_AUDIO_GRAPH_H
#define SULFUR_AUDIO_GRAPH_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_graph sulfur_audio_graph;
typedef struct sulfur_audio_node sulfur_audio_node;

enum {
    SULFUR_AUDIO_GRAPH_BLOCK_FRAMES = 128,
};

typedef enum sulfur_audio_node_kind {
    SULFUR_AUDIO_NODE_OUTPUT = 1,
    SULFUR_AUDIO_NODE_SOUND,
} sulfur_audio_node_kind;

typedef struct sulfur_audio_graph_desc {
    sulfur_audio_format format;
    uint32_t block_frames;
    uint32_t channel_capacity;
    size_t node_capacity;
    size_t connection_capacity;
    size_t command_capacity;
} sulfur_audio_graph_desc;

typedef struct sulfur_audio_node_info {
    sulfur_audio_node_kind kind;
    uint32_t input_count;
    uint32_t output_count;
} sulfur_audio_node_info;

sulfur_status sulfur_audio_graph_create(const sulfur_audio_graph_desc *desc, sulfur_audio_graph **graph);
void sulfur_audio_graph_destroy(sulfur_audio_graph *graph);
sulfur_status sulfur_audio_graph_get_format(const sulfur_audio_graph *graph, sulfur_audio_format *format);
sulfur_status sulfur_audio_graph_get_output(sulfur_audio_graph *graph, sulfur_audio_node **output);
sulfur_status sulfur_audio_graph_render(sulfur_audio_graph *graph, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_graph_generate(void *graph, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                          size_t *frames_generated);

sulfur_status sulfur_audio_graph_create_sound(sulfur_audio_graph *graph, sulfur_audio_sound *sound,
                                              sulfur_audio_node **node);

sulfur_status sulfur_audio_node_get_info(const sulfur_audio_node *node, sulfur_audio_node_info *info);
sulfur_status sulfur_audio_node_connect(sulfur_audio_node *source, uint32_t output, sulfur_audio_node *destination,
                                        uint32_t input);
sulfur_status sulfur_audio_node_disconnect(sulfur_audio_node *source, uint32_t output,
                                           sulfur_audio_node *destination, uint32_t input);

#ifdef __cplusplus
}
#endif

#endif
