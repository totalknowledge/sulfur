#include "graph_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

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
    static const sulfur_audio_param_information infos[] = {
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


typedef struct waveshaper_curve {
    size_t count;
    float values[];
} waveshaper_curve;

typedef struct waveshaper_resampling {
    sulfur_audio_resampler *up, *down;
    sulfur_audio_buffer *buffer;
    sulfur_audio_buffer_view high_rate;
    sulfur_audio_format base_rate;
} waveshaper_resampling;

typedef struct waveshaper_node {
    waveshaper_curve *curve;
    waveshaper_resampling *resampling;
} waveshaper_node;

static void shape_samples(const waveshaper_curve *curve,const float *from,float *to,size_t frames)
{
    if (curve == NULL) {
        if (from != to) memcpy(to,from,frames*sizeof(float));
        return;
    }
    for (size_t i = 0; i < frames; ++i) {
        const double sample = fmin(1.0,fmax(-1.0,from[i]));
        const double position = (sample+1.0)*(double)(curve->count-1U)*0.5;
        const size_t first = (size_t)position;
        const size_t second = first+1U < curve->count ? first+1U : first;
        to[i] = (float)((double)curve->values[first]+
            (position-(double)first)*((double)curve->values[second]-curve->values[first]));
    }
}

static void process_waveshaper(sulfur_audio_node *node,uint64_t frame)
{
    (void)frame;
    waveshaper_node *state = node->state;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    output->channel_count = input->channel_count;
    const uint32_t frames = node->graph->block_frames;
    if (state->resampling == NULL) {
        for (uint32_t channel = 0; channel < input->channel_count; ++channel) {
            shape_samples(state->curve,graph_channel(node->graph,input,channel),
                graph_channel(node->graph,output,channel),frames);
        }
        return;
    }
    waveshaper_resampling *resampling = state->resampling;
    sulfur_audio_buffer_view from = {.format = resampling->base_rate,.frames = frames};
    sulfur_audio_buffer_view to = from;
    for (uint32_t channel = 0; channel < from.format.channel_count; ++channel) {
        from.planes[channel] = graph_channel(node->graph,input,channel);
        to.planes[channel] = graph_channel(node->graph,output,channel);
        if (channel >= input->channel_count) memset(from.planes[channel],0,frames*sizeof(float));
    }
    sulfur_audio_buffer_view high = resampling->high_rate;
    size_t consumed, produced;
    sulfur_status status = sulfur_audio_resampler_process(resampling->up,&from,&consumed,&high,&produced);
    if (status != SULFUR_STATUS_SUCCESS || consumed != from.frames) {
        graph_silence(node->graph,output,input->channel_count);
        return;
    }
    high.frames = produced;
    for (uint32_t channel = 0; channel < high.format.channel_count; ++channel)
        shape_samples(state->curve,high.planes[channel],high.planes[channel],high.frames);
    status = sulfur_audio_resampler_process(resampling->down,high.frames != 0 ? &high : NULL,&consumed,&to,&produced);
    if (status != SULFUR_STATUS_SUCCESS || consumed != high.frames) {
        graph_silence(node->graph,output,input->channel_count);
        return;
    }
    if (produced < frames) {
        const size_t missing = frames-produced;
        for (uint32_t channel = 0; channel < input->channel_count; ++channel) {
            float *samples = to.planes[channel];
            memmove(samples+missing,samples,produced*sizeof(float));
            memset(samples,0,missing*sizeof(float));
        }
    }
}

static void release_waveshaper_resampling(void *object)
{
    waveshaper_resampling *state = object;
    if (state == NULL) return;
    sulfur_audio_resampler_destroy(state->up);
    sulfur_audio_resampler_destroy(state->down);
    sulfur_audio_buffer_destroy(state->buffer);
    free(state);
}

static void apply_waveshaper(sulfur_audio_node *node,const graph_command *command)
{
    waveshaper_node *state = node->state;
    if (command->index == 0) {
        graph_retire_swap(node->graph,state->curve,free);
        state->curve = command->object;
    } else {
        graph_retire_swap(node->graph,state->resampling,release_waveshaper_resampling);
        state->resampling = command->object;
    }
}

static void release_waveshaper(sulfur_audio_node *node)
{
    waveshaper_node *state = node->state;
    if (state != NULL) {
        free(state->curve);
        release_waveshaper_resampling(state->resampling);
    }
}

static const graph_node_type waveshaper_type = {
    .kind = SULFUR_AUDIO_NODE_WAVESHAPER,.process = process_waveshaper,
    .apply = apply_waveshaper,.release = release_waveshaper,
};

sulfur_status sulfur_audio_graph_create_waveshaper(sulfur_audio_graph *graph,sulfur_audio_node **node)
{
    if (node == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *node = NULL;
    if (graph == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_audio_node *created;
    sulfur_status status = graph_node_create(graph,&waveshaper_type,1,1,sizeof(waveshaper_node),&created);
    if (status == SULFUR_STATUS_SUCCESS) status = graph_node_insert(created);
    if (status == SULFUR_STATUS_SUCCESS) *node = created;
    return status;
}

sulfur_status sulfur_audio_node_set_waveshaper_curve(sulfur_audio_node *node,const float *values,size_t count)
{
    if (node == NULL || node->destroyed || (count != 0 && (values == NULL || count < 2)) ||
        count > (SIZE_MAX-sizeof(waveshaper_curve))/sizeof(float)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (node->type != &waveshaper_type) return SULFUR_STATUS_UNSUPPORTED;
    if (!graph_reserve_swap(node->graph)) return SULFUR_STATUS_RESOURCE_BUSY;
    for (size_t i = 0; i < count; ++i) {
        if (!isfinite(values[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    waveshaper_curve *curve = NULL;
    if (count != 0) {
        curve = malloc(sizeof(*curve)+count*sizeof(float));
        if (curve == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        curve->count = count;
        memcpy(curve->values,values,count*sizeof(float));
    }
    const sulfur_status status = graph_post(node->graph,
        &(graph_command){.type = GRAPH_COMMAND_NODE,.node = node,.object = curve,.release = free});
    if (status == SULFUR_STATUS_SUCCESS) ++node->graph->pending_swaps;
    else free(curve);
    return status;
}


sulfur_status sulfur_audio_node_set_waveshaper_oversample(sulfur_audio_node *node,uint32_t factor)
{
    if (node == NULL || node->destroyed || (factor != 1 && factor != 2 && factor != 4))
        return SULFUR_STATUS_INVALID_ARGUMENT;
    if (node->type != &waveshaper_type) return SULFUR_STATUS_UNSUPPORTED;
    sulfur_audio_graph *graph = node->graph;
    if (!graph_reserve_swap(graph)) return SULFUR_STATUS_RESOURCE_BUSY;
    waveshaper_resampling *state = NULL;
    if (factor > 1) {
        if (graph->format.sample_rate > UINT32_MAX/factor) return SULFUR_STATUS_INVALID_RANGE;
        state = calloc(1,sizeof(*state));
        if (state == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        state->base_rate = (sulfur_audio_format){.sample_type = SULFUR_AUDIO_SAMPLE_F32,
            .layout = SULFUR_AUDIO_PLANAR,.sample_rate = graph->format.sample_rate,
            .channel_count = graph->channel_capacity};
        sulfur_audio_format high = state->base_rate;
        high.sample_rate *= factor;
        sulfur_status status = sulfur_audio_resampler_create(&state->base_rate,high.sample_rate,&state->up);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_resampler_create(&high,state->base_rate.sample_rate,&state->down);
        if (status == SULFUR_STATUS_SUCCESS)
            status = sulfur_audio_buffer_create(&high,(size_t)graph->block_frames*factor,&state->buffer);
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_audio_buffer_get_view(state->buffer,&state->high_rate);
        if (status != SULFUR_STATUS_SUCCESS) {
            release_waveshaper_resampling(state);
            return status;
        }
    }
    const sulfur_status status = graph_post(graph,&(graph_command){.type = GRAPH_COMMAND_NODE,.node = node,.index = 1,
        .object = state,.release = release_waveshaper_resampling});
    if (status == SULFUR_STATUS_SUCCESS) ++graph->pending_swaps;
    else release_waveshaper_resampling(state);
    return status;
}
