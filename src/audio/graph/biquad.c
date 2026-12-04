#include "graph_internal.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct biquad_coefficients {
    double b0;
    double b1;
    double b2;
    double a1;
    double a2;
} biquad_coefficients;

typedef struct biquad_history {
    double input1;
    double input2;
    double output1;
    double output2;
} biquad_history;

typedef struct biquad_node {
    sulfur_audio_biquad_type type;
    sulfur_audio_biquad_type control_type;
    uint32_t channel_count;
    biquad_history *history;
} biquad_node;

static const double pi = 3.14159265358979323846264338327950288;

static biquad_coefficients compute(sulfur_audio_biquad_type type, double sample_rate, double frequency,
                                   double detune, double quality, double gain)
{
    double hertz = frequency * exp2(detune / 1200.0);
    double angle = 2.0 * pi * hertz / sample_rate;
    angle = angle < 1e-6 ? 1e-6 : (angle > pi - 1e-6 ? pi - 1e-6 : angle);
    double cosine = cos(angle);
    double sine = sin(angle);
    double amplitude = pow(10.0, gain / 40.0);
    double alpha = sine / (2.0 * (quality == 0.0 ? 1e-6 : quality));
    double alpha_db = sine / (2.0 * pow(10.0, quality / 20.0));
    double shelf = sine / 2.0 * sqrt(2.0);
    double root = 2.0 * shelf * sqrt(amplitude);
    double b0 = 1.0;
    double b1 = 0.0;
    double b2 = 0.0;
    double a0 = 1.0;
    double a1 = 0.0;
    double a2 = 0.0;
    switch (type) {
    case SULFUR_AUDIO_BIQUAD_LOWPASS:
        b0 = (1.0 - cosine) / 2.0;
        b1 = 1.0 - cosine;
        b2 = b0;
        a0 = 1.0 + alpha_db;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha_db;
        break;
    case SULFUR_AUDIO_BIQUAD_HIGHPASS:
        b0 = (1.0 + cosine) / 2.0;
        b1 = -(1.0 + cosine);
        b2 = b0;
        a0 = 1.0 + alpha_db;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha_db;
        break;
    case SULFUR_AUDIO_BIQUAD_BANDPASS:
        b0 = alpha;
        b2 = -alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha;
        break;
    case SULFUR_AUDIO_BIQUAD_NOTCH:
        b1 = -2.0 * cosine;
        b2 = 1.0;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha;
        break;
    case SULFUR_AUDIO_BIQUAD_ALLPASS:
        b0 = 1.0 - alpha;
        b1 = -2.0 * cosine;
        b2 = 1.0 + alpha;
        a0 = 1.0 + alpha;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha;
        break;
    case SULFUR_AUDIO_BIQUAD_PEAKING:
        b0 = 1.0 + alpha * amplitude;
        b1 = -2.0 * cosine;
        b2 = 1.0 - alpha * amplitude;
        a0 = 1.0 + alpha / amplitude;
        a1 = -2.0 * cosine;
        a2 = 1.0 - alpha / amplitude;
        break;
    case SULFUR_AUDIO_BIQUAD_LOWSHELF:
        b0 = amplitude * ((amplitude + 1.0) - (amplitude - 1.0) * cosine + root);
        b1 = 2.0 * amplitude * ((amplitude - 1.0) - (amplitude + 1.0) * cosine);
        b2 = amplitude * ((amplitude + 1.0) - (amplitude - 1.0) * cosine - root);
        a0 = (amplitude + 1.0) + (amplitude - 1.0) * cosine + root;
        a1 = -2.0 * ((amplitude - 1.0) + (amplitude + 1.0) * cosine);
        a2 = (amplitude + 1.0) + (amplitude - 1.0) * cosine - root;
        break;
    case SULFUR_AUDIO_BIQUAD_HIGHSHELF:
        b0 = amplitude * ((amplitude + 1.0) + (amplitude - 1.0) * cosine + root);
        b1 = -2.0 * amplitude * ((amplitude - 1.0) + (amplitude + 1.0) * cosine);
        b2 = amplitude * ((amplitude + 1.0) + (amplitude - 1.0) * cosine - root);
        a0 = (amplitude + 1.0) - (amplitude - 1.0) * cosine + root;
        a1 = 2.0 * ((amplitude - 1.0) - (amplitude + 1.0) * cosine);
        a2 = (amplitude + 1.0) - (amplitude - 1.0) * cosine - root;
        break;
    }
    return (biquad_coefficients){b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

static biquad_coefficients coefficients_at(const sulfur_audio_node *node, sulfur_audio_biquad_type type,
                                           uint32_t index)
{
    return compute(type, node->graph->format.sample_rate, node->params[0].values[index],
                   node->params[1].values[index], node->params[2].values[index], node->params[3].values[index]);
}

static void process_biquad(sulfur_audio_node *node, uint64_t frame)
{
    (void)frame;
    biquad_node *biquad = node->state;
    const graph_port *input = &node->inputs[0];
    graph_port *output = &node->outputs[0];
    if (input->channel_count > biquad->channel_count) {
        memset(&biquad->history[biquad->channel_count], 0,
               (input->channel_count - biquad->channel_count) * sizeof(biquad->history[0]));
    }
    biquad->channel_count = input->channel_count;
    output->channel_count = input->channel_count;
    bool constant = true;
    for (uint32_t param = 0U; param < node->param_count; param++) {
        constant = constant && node->params[param].constant;
    }
    biquad_coefficients coefficients = coefficients_at(node, biquad->type, 0U);
    for (uint32_t index = 0U; index < node->graph->block_frames; index++) {
        if (!constant && index > 0U) {
            coefficients = coefficients_at(node, biquad->type, index);
        }
        for (uint32_t channel = 0U; channel < input->channel_count; channel++) {
            biquad_history *history = &biquad->history[channel];
            double sample = graph_channel(node->graph, input, channel)[index];
            double result = coefficients.b0 * sample + coefficients.b1 * history->input1 +
                            coefficients.b2 * history->input2 - coefficients.a1 * history->output1 -
                            coefficients.a2 * history->output2;
            if (!isfinite(result) || fabs(result) < 1e-30) {
                result = 0.0;
            }
            history->input2 = history->input1;
            history->input1 = sample;
            history->output2 = history->output1;
            history->output1 = result;
            graph_channel(node->graph, output, channel)[index] = (float)result;
        }
    }
}

static void apply_biquad(sulfur_audio_node *node, const graph_command *command)
{
    biquad_node *biquad = node->state;
    biquad->type = (sulfur_audio_biquad_type)command->index;
}

static void release_biquad(sulfur_audio_node *node)
{
    biquad_node *biquad = node->state;
    if (biquad != NULL) {
        free(biquad->history);
    }
}

static const graph_node_type biquad_type = {
    .kind = SULFUR_AUDIO_NODE_BIQUAD,
    .process = process_biquad,
    .apply = apply_biquad,
    .release = release_biquad,
};

static bool valid_type(sulfur_audio_biquad_type type)
{
    return type >= SULFUR_AUDIO_BIQUAD_LOWPASS && type <= SULFUR_AUDIO_BIQUAD_ALLPASS;
}

sulfur_status sulfur_audio_graph_create_biquad(sulfur_audio_graph *graph, sulfur_audio_biquad_type type,
                                               sulfur_audio_node **node)
{
    if (node != NULL) {
        *node = NULL;
    }
    if (graph == NULL || node == NULL || !valid_type(type)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_node *created = NULL;
    sulfur_status status = graph_node_create(graph, &biquad_type, 1U, 1U, sizeof(biquad_node), &created);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    biquad_node *biquad = created->state;
    biquad->type = type;
    biquad->control_type = type;
    biquad->history = calloc(graph->channel_capacity, sizeof(*biquad->history));
    float nyquist = 0.5f * (float)graph->format.sample_rate;
    float detune_limit = 1200.0f * log2f(FLT_MAX);
    const sulfur_audio_param names[] = {SULFUR_AUDIO_PARAM_FREQUENCY, SULFUR_AUDIO_PARAM_DETUNE, SULFUR_AUDIO_PARAM_Q,
                                        SULFUR_AUDIO_PARAM_GAIN};
    const sulfur_audio_param_info infos[] = {
        {.default_value = 350.0f, .minimum = 0.0f, .maximum = nyquist, .audio_rate = true},
        {.default_value = 0.0f, .minimum = -detune_limit, .maximum = detune_limit, .audio_rate = true},
        {.default_value = 1.0f, .minimum = -FLT_MAX, .maximum = FLT_MAX, .audio_rate = true},
        {.default_value = 0.0f, .minimum = -FLT_MAX, .maximum = 40.0f * log10f(FLT_MAX), .audio_rate = true},
    };
    status = biquad->history == NULL ? SULFUR_STATUS_ALLOCATION_FAILED
                                     : graph_node_add_params(created, names, infos, 4U);
    if (status != SULFUR_STATUS_SUCCESS) {
        graph_node_free(created);
        return status;
    }
    status = graph_node_insert(created);
    *node = status == SULFUR_STATUS_SUCCESS ? created : NULL;
    return status;
}

sulfur_status sulfur_audio_node_set_biquad(sulfur_audio_node *node, sulfur_audio_biquad_type type)
{
    if (node == NULL || node->destroyed || !valid_type(type)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (node->type != &biquad_type) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    graph_collect(node->graph);
    sulfur_status status =
        graph_post(node->graph, &(graph_command){.type = GRAPH_COMMAND_NODE, .node = node, .index = (uint32_t)type});
    if (status == SULFUR_STATUS_SUCCESS) {
        ((biquad_node *)node->state)->control_type = type;
    }
    return status;
}

sulfur_status sulfur_audio_node_biquad_response(const sulfur_audio_node *node, const float *frequencies,
                                                size_t count, float *magnitudes, float *phases)
{
    if (node == NULL || frequencies == NULL || magnitudes == NULL || phases == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (node->type != &biquad_type) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    float values[4];
    for (uint32_t param = 0U; param < 4U; param++) {
        sulfur_audio_node_get_param(node, node->params[param].name, &values[param]);
    }
    double rate = node->graph->format.sample_rate;
    biquad_coefficients coefficients =
        compute(((const biquad_node *)node->state)->control_type, rate, values[0], values[1], values[2], values[3]);
    for (size_t index = 0U; index < count; index++) {
        if (!(frequencies[index] >= 0.0f) || frequencies[index] > 0.5 * rate) {
            magnitudes[index] = NAN;
            phases[index] = NAN;
            continue;
        }
        double angle = 2.0 * pi * frequencies[index] / rate;
        double cos1 = cos(angle);
        double sin1 = sin(angle);
        double cos2 = cos(2.0 * angle);
        double sin2 = sin(2.0 * angle);
        double numerator_real = coefficients.b0 + coefficients.b1 * cos1 + coefficients.b2 * cos2;
        double numerator_imaginary = -coefficients.b1 * sin1 - coefficients.b2 * sin2;
        double denominator_real = 1.0 + coefficients.a1 * cos1 + coefficients.a2 * cos2;
        double denominator_imaginary = -coefficients.a1 * sin1 - coefficients.a2 * sin2;
        double denominator = denominator_real * denominator_real + denominator_imaginary * denominator_imaginary;
        double real = (numerator_real * denominator_real + numerator_imaginary * denominator_imaginary) / denominator;
        double imaginary =
            (numerator_imaginary * denominator_real - numerator_real * denominator_imaginary) / denominator;
        magnitudes[index] = (float)hypot(real, imaginary);
        phases[index] = (float)atan2(imaginary, real);
    }
    return SULFUR_STATUS_SUCCESS;
}
