#include "graph_internal.h"
#include "../dsp_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct convolver_engine {
    uint32_t response_channels;
    partitioned_convolution *convolution;
} convolver_engine;

typedef struct convolver_node {
    convolver_engine *engine;
} convolver_node;

typedef struct convolver_path {
    uint32_t input;
    uint32_t response;
} convolver_path;

enum {
    CONVOLVER_INPUTS = 2,
};

static const double gain_calibration = 0.00125;
static const double gain_calibration_rate = 44100.0;
static const double minimum_power = 0.000125;

static void release_engine(void *object)
{
    convolver_engine *engine = object;
    if (engine == NULL) {
        return;
    }
    partitioned_convolution_destroy(engine->convolution);
    free(engine);
}

static uint32_t output_paths(const convolver_engine *engine, uint32_t output, convolver_path *paths)
{
    switch (engine->response_channels) {
    case 1U:
        paths[0] = (convolver_path){output, 0U};
        return 1U;
    case 2U:
        paths[0] = (convolver_path){output, output};
        return 1U;
    default:
        paths[0] = (convolver_path){0U, output};
        paths[1] = (convolver_path){1U, output + 2U};
        return 2U;
    }
}

static void process_convolver(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    convolver_engine *engine = ((convolver_node *)node->state)->engine;
    sulfur_audio_graph *graph = node->graph;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    if (engine == NULL) {
        graph_silence(graph, output, 1U);
        output->channel_count = 1U;
        return;
    }
    partitioned_convolution *convolution = engine->convolution;
    partitioned_convolution_advance(convolution);
    for (uint32_t channel = 0U; channel < CONVOLVER_INPUTS; channel++) {
        partitioned_convolution_push(convolution, channel,
                                     graph_channel(graph, input, channel < input->channel_count ? channel : 0U));
    }
    partitioned_convolution_transform(convolution, graph->render_executor);
    uint32_t outputs = engine->response_channels == 1U ? input->channel_count : 2U;
    for (uint32_t channel = 0U; channel < outputs; channel++) {
        partitioned_convolution_begin_output(convolution);
        convolver_path paths[2];
        uint32_t path_count = output_paths(engine, channel, paths);
        for (uint32_t path = 0U; path < path_count; path++) {
            partitioned_convolution_accumulate(convolution, paths[path].input, paths[path].response);
        }
        partitioned_convolution_finish_output(convolution, graph_channel(graph, output, channel));
    }
    output->channel_count = outputs;
}

static void apply_convolver(sulfur_audio_node *node, const graph_command *command)
{
    convolver_node *convolver = node->state;
    graph_retire_swap(node->graph, convolver->engine, release_engine);
    convolver->engine = command->object;
}

static void release_convolver(sulfur_audio_node *node)
{
    convolver_node *convolver = node->state;
    if (convolver != NULL) {
        release_engine(convolver->engine);
    }
}

static const graph_node_type convolver_type = {
    .kind = SULFUR_AUDIO_NODE_CONVOLVER,
    .process = process_convolver,
    .apply = apply_convolver,
    .release = release_convolver,
};

sulfur_status sulfur_audio_graph_create_convolver(sulfur_audio_graph *graph, sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &convolver_type, 1U, 1U, sizeof(convolver_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    graph_node_lock_channels(created, 2U, SULFUR_AUDIO_CHANNELS_CLAMPED_MAX, GRAPH_LOCK_STEREO);
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

static float normalization_scale(const float *samples, size_t count, uint32_t channels, uint32_t sample_rate)
{
    double energy = 0.0;
    for (size_t index = 0U; index < count; index++) {
        energy += (double)samples[index] * samples[index];
    }
    double power = sqrt(energy / (double)count);
    if (!isfinite(power) || power < minimum_power) {
        power = minimum_power;
    }
    double scale = gain_calibration / power * gain_calibration_rate / sample_rate;
    return (float)(channels == 4U ? 0.5 * scale : scale);
}

static sulfur_status read_impulse(const sulfur_audio_resource *impulse, uint32_t sample_rate, float **samples,
                                  sulfur_audio_buffer_view *planar)
{
    sulfur_audio_buffer_view view;
    sulfur_status status = sulfur_audio_resource_get_view(impulse, &view);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t channels = view.format.channel_count;
    if ((channels != 1U && channels != 2U && channels != 4U) || view.format.sample_rate != sample_rate) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (view.frames > SIZE_MAX / channels / sizeof(float)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *samples = calloc(view.frames * channels, sizeof(float));
    if (*samples == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *planar = (sulfur_audio_buffer_view){.format = view.format, .frames = view.frames};
    planar->format.sample_type = SULFUR_AUDIO_SAMPLE_F32;
    planar->format.layout = SULFUR_AUDIO_PLANAR;
    for (uint32_t channel = 0U; channel < channels; channel++) {
        planar->planes[channel] = *samples + (size_t)channel * view.frames;
    }
    status = sulfur_audio_buffer_view_convert(&view, planar);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(*samples);
        *samples = NULL;
    }
    return status;
}

static sulfur_status build_engine(const sulfur_audio_graph *graph, const sulfur_audio_resource *impulse,
                                  bool normalize, convolver_engine **engine)
{
    float *samples = NULL;
    sulfur_audio_buffer_view planar;
    sulfur_status status = read_impulse(impulse, graph->format.sample_rate, &samples, &planar);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    uint32_t channels = planar.format.channel_count;
    size_t frames = planar.frames;
    convolver_engine *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        free(samples);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->response_channels = channels;
    status = partitioned_convolution_create(graph->block_frames, frames, CONVOLVER_INPUTS, channels,
                                            &created->convolution);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(created);
        free(samples);
        return status;
    }
    float scale = normalize ? normalization_scale(samples, frames * channels, channels, graph->format.sample_rate)
                            : 1.0f;
    for (uint32_t channel = 0U; channel < channels; channel++) {
        partitioned_convolution_set_response(created->convolution, channel, samples + (size_t)channel * frames,
                                             frames, scale);
    }
    free(samples);
    *engine = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_node_set_convolver(sulfur_audio_node *node, const sulfur_audio_resource *impulse,
                                              bool normalize)
{
    if (node == NULL || node->destroyed) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (node->type != &convolver_type) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_audio_graph *graph = node->graph;
    if (!graph_reserve_swap(graph)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    convolver_engine *engine = NULL;
    if (impulse != NULL) {
        sulfur_status status = build_engine(graph, impulse, normalize, &engine);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    sulfur_status status = graph_post(graph, &(graph_command){
                                                 .type = GRAPH_COMMAND_NODE,
                                                 .node = node,
                                                 .object = engine,
                                                 .release = release_engine,
                                             });
    if (status != SULFUR_STATUS_SUCCESS) {
        release_engine(engine);
        return status;
    }
    graph->pending_swaps++;
    return SULFUR_STATUS_SUCCESS;
}
