#include "graph_internal.h"

#include <sulfur/math/fft.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct convolver_engine {
    uint32_t response_channels;
    uint32_t partitions;
    uint32_t fft_frames;
    uint32_t newest;
    sulfur_complexf *responses;
    sulfur_complexf *input_spectra;
    float *history;
    sulfur_complexf *work;
    sulfur_complexf *sum;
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
    free(engine->sum);
    free(engine->work);
    free(engine->history);
    free(engine->input_spectra);
    free(engine->responses);
    free(engine);
}

static sulfur_complexf *spectrum(const convolver_engine *engine, sulfur_complexf *spectra, uint32_t channel,
                                 uint32_t partition)
{
    return spectra + ((size_t)channel * engine->partitions + partition) * engine->fft_frames;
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

static void accumulate(convolver_engine *engine, convolver_path path)
{
    uint32_t bins = engine->fft_frames / 2U + 1U;
    for (uint32_t partition = 0U; partition < engine->partitions; partition++) {
        uint32_t slot = (engine->newest + engine->partitions - partition) % engine->partitions;
        const sulfur_complexf *input = spectrum(engine, engine->input_spectra, path.input, slot);
        const sulfur_complexf *response = spectrum(engine, engine->responses, path.response, partition);
        for (uint32_t bin = 0U; bin < bins; bin++) {
            engine->sum[bin].re += input[bin].re * response[bin].re - input[bin].im * response[bin].im;
            engine->sum[bin].im += input[bin].re * response[bin].im + input[bin].im * response[bin].re;
        }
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
    uint32_t block = graph->block_frames;
    uint32_t size = engine->fft_frames;
    engine->newest = (engine->newest + 1U) % engine->partitions;
    for (uint32_t channel = 0U; channel < CONVOLVER_INPUTS; channel++) {
        float *history = engine->history + (size_t)channel * size;
        memmove(history, history + block, (size_t)(size - block) * sizeof(float));
        memcpy(history + size - block, graph_channel(graph, input, channel < input->channel_count ? channel : 0U),
               (size_t)block * sizeof(float));
        for (uint32_t index = 0U; index < size; index++) {
            engine->work[index] = (sulfur_complexf){history[index], 0.0f};
        }
        sulfur_fft_1d_native_f32(engine->work, spectrum(engine, engine->input_spectra, channel, engine->newest), size,
                                 SULFUR_FFT_FORWARD);
    }
    uint32_t outputs = engine->response_channels == 1U ? input->channel_count : 2U;
    for (uint32_t channel = 0U; channel < outputs; channel++) {
        memset(engine->sum, 0, (size_t)size * sizeof(*engine->sum));
        convolver_path paths[2];
        uint32_t path_count = output_paths(engine, channel, paths);
        for (uint32_t path = 0U; path < path_count; path++) {
            accumulate(engine, paths[path]);
        }
        for (uint32_t bin = size / 2U + 1U; bin < size; bin++) {
            engine->sum[bin] = (sulfur_complexf){engine->sum[size - bin].re, -engine->sum[size - bin].im};
        }
        sulfur_fft_1d_native_f32(engine->sum, engine->sum, size, SULFUR_FFT_INVERSE);
        float *samples = graph_channel(graph, output, channel);
        for (uint32_t index = 0U; index < block; index++) {
            samples[index] = engine->sum[size - block + index].re;
        }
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

static sulfur_status allocate_engine(uint32_t channels, size_t frames, uint32_t block, convolver_engine **engine)
{
    uint32_t size = 1U;
    while (size < 2U * block) {
        size <<= 1U;
    }
    size_t partitions = frames / block + (frames % block != 0U ? 1U : 0U);
    if (partitions > UINT32_MAX || partitions > SIZE_MAX / sizeof(sulfur_complexf) / size / 4U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t spectrum_count = partitions * size;
    convolver_engine *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->response_channels = channels;
    created->partitions = (uint32_t)partitions;
    created->fft_frames = size;
    created->responses = calloc(spectrum_count * channels, sizeof(sulfur_complexf));
    created->input_spectra = calloc(spectrum_count * CONVOLVER_INPUTS, sizeof(sulfur_complexf));
    created->history = calloc((size_t)size * CONVOLVER_INPUTS, sizeof(float));
    created->work = calloc(size, sizeof(sulfur_complexf));
    created->sum = calloc(size, sizeof(sulfur_complexf));
    if (created->responses == NULL || created->input_spectra == NULL || created->history == NULL ||
        created->work == NULL || created->sum == NULL) {
        release_engine(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *engine = created;
    return SULFUR_STATUS_SUCCESS;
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
    status = allocate_engine(channels, frames, graph->block_frames, engine);
    if (status != SULFUR_STATUS_SUCCESS) {
        free(samples);
        return status;
    }
    convolver_engine *created = *engine;
    float scale = normalize ? normalization_scale(samples, frames * channels, channels, graph->format.sample_rate)
                            : 1.0f;
    uint32_t block = graph->block_frames;
    for (uint32_t channel = 0U; channel < channels; channel++) {
        const float *response = samples + (size_t)channel * frames;
        for (uint32_t partition = 0U; partition < created->partitions; partition++) {
            memset(created->work, 0, (size_t)created->fft_frames * sizeof(*created->work));
            size_t first = (size_t)partition * block;
            size_t count = frames - first < block ? frames - first : block;
            for (size_t index = 0U; index < count; index++) {
                created->work[index].re = response[first + index] * scale;
            }
            sulfur_fft_1d_native_f32(created->work, spectrum(created, created->responses, channel, partition),
                                     created->fft_frames, SULFUR_FFT_FORWARD);
        }
    }
    free(samples);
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
