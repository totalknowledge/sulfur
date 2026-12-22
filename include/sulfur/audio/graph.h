#ifndef SULFUR_AUDIO_GRAPH_H
#define SULFUR_AUDIO_GRAPH_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_graph sulfur_audio_graph;
typedef struct sulfur_audio_node sulfur_audio_node;
typedef struct sulfur_audio_periodic_wave sulfur_audio_periodic_wave;

enum {
    SULFUR_AUDIO_GRAPH_BLOCK_FRAMES = 128,
    SULFUR_AUDIO_PARAM_EVENT_CAPACITY = 16,
    SULFUR_AUDIO_ANALYSER_MIN_FFT_SIZE = 32,
    SULFUR_AUDIO_ANALYSER_MAX_FFT_SIZE = 32768,
};

typedef enum sulfur_audio_node_kind {
    SULFUR_AUDIO_NODE_OUTPUT = 1,
    SULFUR_AUDIO_NODE_SOUND,
    SULFUR_AUDIO_NODE_CONSTANT,
    SULFUR_AUDIO_NODE_CHANNEL_SPLITTER,
    SULFUR_AUDIO_NODE_CHANNEL_MERGER,
    SULFUR_AUDIO_NODE_CHANNEL_SELECTOR,
    SULFUR_AUDIO_NODE_GAIN,
    SULFUR_AUDIO_NODE_DELAY,
    SULFUR_AUDIO_NODE_OSCILLATOR,
    SULFUR_AUDIO_NODE_BIQUAD,
    SULFUR_AUDIO_NODE_COMPRESSOR,
    SULFUR_AUDIO_NODE_CONVOLVER,
    SULFUR_AUDIO_NODE_ANALYSER,
    SULFUR_AUDIO_NODE_WAVESHAPER,
} sulfur_audio_node_kind;

typedef enum sulfur_audio_biquad_type {
    SULFUR_AUDIO_BIQUAD_LOWPASS = 1,
    SULFUR_AUDIO_BIQUAD_HIGHPASS,
    SULFUR_AUDIO_BIQUAD_BANDPASS,
    SULFUR_AUDIO_BIQUAD_LOWSHELF,
    SULFUR_AUDIO_BIQUAD_HIGHSHELF,
    SULFUR_AUDIO_BIQUAD_PEAKING,
    SULFUR_AUDIO_BIQUAD_NOTCH,
    SULFUR_AUDIO_BIQUAD_ALLPASS,
} sulfur_audio_biquad_type;

typedef enum sulfur_audio_oscillator_type {
    SULFUR_AUDIO_OSCILLATOR_SINE = 1,
    SULFUR_AUDIO_OSCILLATOR_SQUARE,
    SULFUR_AUDIO_OSCILLATOR_SAWTOOTH,
    SULFUR_AUDIO_OSCILLATOR_TRIANGLE,
    SULFUR_AUDIO_OSCILLATOR_CUSTOM,
} sulfur_audio_oscillator_type;

typedef enum sulfur_audio_channel_count_mode {
    SULFUR_AUDIO_CHANNELS_MAX = 1,
    SULFUR_AUDIO_CHANNELS_CLAMPED_MAX,
    SULFUR_AUDIO_CHANNELS_EXPLICIT,
} sulfur_audio_channel_count_mode;

typedef enum sulfur_audio_channel_interpretation {
    SULFUR_AUDIO_INTERPRETATION_SPEAKERS = 1,
    SULFUR_AUDIO_INTERPRETATION_DISCRETE,
} sulfur_audio_channel_interpretation;

typedef struct sulfur_audio_channel_configuration {
    uint32_t channel_count;
    sulfur_audio_channel_count_mode mode;
    sulfur_audio_channel_interpretation interpretation;
} sulfur_audio_channel_configuration;

typedef struct sulfur_audio_analyser_configuration {
    uint32_t fft_size;
    float min_decibels;
    float max_decibels;
    float smoothing;
} sulfur_audio_analyser_configuration;

typedef enum sulfur_audio_param {
    SULFUR_AUDIO_PARAM_OFFSET = 1,
    SULFUR_AUDIO_PARAM_GAIN,
    SULFUR_AUDIO_PARAM_DELAY_TIME,
    SULFUR_AUDIO_PARAM_FREQUENCY,
    SULFUR_AUDIO_PARAM_DETUNE,
    SULFUR_AUDIO_PARAM_Q,
    SULFUR_AUDIO_PARAM_THRESHOLD,
    SULFUR_AUDIO_PARAM_KNEE,
    SULFUR_AUDIO_PARAM_RATIO,
    SULFUR_AUDIO_PARAM_ATTACK,
    SULFUR_AUDIO_PARAM_RELEASE,
} sulfur_audio_param;

typedef enum sulfur_audio_param_ramp {
    SULFUR_AUDIO_PARAM_LINEAR = 1,
    SULFUR_AUDIO_PARAM_EXPONENTIAL,
} sulfur_audio_param_ramp;

typedef struct sulfur_audio_param_information {
    float default_value;
    float minimum;
    float maximum;
    bool audio_rate;
} sulfur_audio_param_information;

typedef struct sulfur_audio_graph_description {
    sulfur_audio_format format;
    uint32_t block_frames;
    uint32_t channel_capacity;
    size_t node_capacity;
    size_t connection_capacity;
    size_t command_capacity;
} sulfur_audio_graph_description;

typedef struct sulfur_audio_node_information {
    sulfur_audio_node_kind kind;
    uint32_t input_count;
    uint32_t output_count;
} sulfur_audio_node_information;

sulfur_status sulfur_audio_graph_create(const sulfur_audio_graph_description *desc, sulfur_audio_graph **graph);
void sulfur_audio_graph_destroy(sulfur_audio_graph *graph);
sulfur_status sulfur_audio_graph_get_format(const sulfur_audio_graph *graph, sulfur_audio_format *format);
sulfur_status sulfur_audio_graph_get_output(sulfur_audio_graph *graph, sulfur_audio_node **output);
sulfur_status sulfur_audio_graph_collect(sulfur_audio_graph *graph, size_t *pending_nodes);
sulfur_status sulfur_audio_graph_render(sulfur_audio_graph *graph, uint64_t frame,
                                        const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_graph_render_accelerated(sulfur_audio_graph *graph, const sulfur_math_executor *executor,
                                                    uint64_t frame, const sulfur_audio_buffer_view *destination);
sulfur_status sulfur_audio_graph_generate(void *graph, uint64_t frame, const sulfur_audio_buffer_view *destination,
                                          size_t *frames_generated);

sulfur_status sulfur_audio_graph_create_sound(sulfur_audio_graph *graph, sulfur_audio_sound *sound,
                                              sulfur_audio_node **node);

sulfur_status sulfur_audio_graph_create_constant(sulfur_audio_graph *graph, sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_gain(sulfur_audio_graph *graph, sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_delay(sulfur_audio_graph *graph, double max_delay_seconds,
                                              sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_oscillator(sulfur_audio_graph *graph, sulfur_audio_oscillator_type type,
                                                   sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_biquad(sulfur_audio_graph *graph, sulfur_audio_biquad_type type,
                                               sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_compressor(sulfur_audio_graph *graph, sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_convolver(sulfur_audio_graph *graph, sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_waveshaper(sulfur_audio_graph *graph, sulfur_audio_node **node);
sulfur_status sulfur_audio_node_set_waveshaper_curve(sulfur_audio_node *node, const float *curve, size_t count);
sulfur_status sulfur_audio_node_set_waveshaper_oversample(sulfur_audio_node *node, uint32_t factor);
sulfur_status sulfur_audio_graph_create_analyser(sulfur_audio_graph *graph, sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_splitter(sulfur_audio_graph *graph, uint32_t output_count,
                                                 sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_merger(sulfur_audio_graph *graph, uint32_t input_count,
                                               sulfur_audio_node **node);
sulfur_status sulfur_audio_graph_create_selector(sulfur_audio_graph *graph, uint32_t channel,
                                                 sulfur_audio_node **node);

sulfur_status sulfur_audio_node_destroy(sulfur_audio_node *node);
sulfur_status sulfur_audio_node_set_bypass(sulfur_audio_node *node, bool bypass);
sulfur_status sulfur_audio_node_get_information(const sulfur_audio_node *node, sulfur_audio_node_information *info);
sulfur_status sulfur_audio_periodic_wave_create(const float *real, const float *imaginary, size_t count,
                                                bool normalize, sulfur_audio_periodic_wave **wave);
sulfur_status sulfur_audio_periodic_wave_retain(const sulfur_audio_periodic_wave *wave,
                                                sulfur_audio_periodic_wave **reference);
void sulfur_audio_periodic_wave_destroy(sulfur_audio_periodic_wave *wave);
sulfur_status sulfur_audio_node_set_oscillator(sulfur_audio_node *node, sulfur_audio_oscillator_type type);
sulfur_status sulfur_audio_node_set_periodic_wave(sulfur_audio_node *node, const sulfur_audio_periodic_wave *wave);

sulfur_status sulfur_audio_node_set_biquad(sulfur_audio_node *node, sulfur_audio_biquad_type type);
sulfur_status sulfur_audio_node_biquad_response(const sulfur_audio_node *node, const float *frequencies,
                                                size_t count, float *magnitudes, float *phases);

sulfur_status sulfur_audio_node_compressor_reduction(const sulfur_audio_node *node, float *decibels);

sulfur_status sulfur_audio_node_set_convolver(sulfur_audio_node *node, const sulfur_audio_resource *impulse,
                                              bool normalize);

bool sulfur_audio_analyser_configuration_valid(const sulfur_audio_analyser_configuration *config);
sulfur_status sulfur_audio_node_set_analyser(sulfur_audio_node *node, const sulfur_audio_analyser_configuration *config);
sulfur_status sulfur_audio_node_get_analyser(const sulfur_audio_node *node, sulfur_audio_analyser_configuration *config);
sulfur_status sulfur_audio_node_analyser_time_data(sulfur_audio_node *node, float *samples, size_t count);
sulfur_status sulfur_audio_node_analyser_time_bytes(sulfur_audio_node *node, uint8_t *samples, size_t count);
sulfur_status sulfur_audio_node_analyser_frequency_data(sulfur_audio_node *node, float *decibels, size_t count);
sulfur_status sulfur_audio_node_analyser_frequency_bytes(sulfur_audio_node *node, uint8_t *levels, size_t count);

sulfur_status sulfur_audio_node_set_channel_configuration(sulfur_audio_node *node, const sulfur_audio_channel_configuration *config);
sulfur_status sulfur_audio_node_get_channel_configuration(const sulfur_audio_node *node, sulfur_audio_channel_configuration *config);
sulfur_status sulfur_audio_node_select_channel(sulfur_audio_node *node, uint32_t channel);
sulfur_status sulfur_audio_node_connect(sulfur_audio_node *source, uint32_t output, sulfur_audio_node *destination,
                                        uint32_t input);
sulfur_status sulfur_audio_node_disconnect(sulfur_audio_node *source, uint32_t output,
                                           sulfur_audio_node *destination, uint32_t input);
sulfur_status sulfur_audio_node_connect_param(sulfur_audio_node *source, uint32_t output,
                                              sulfur_audio_node *destination, sulfur_audio_param param);
sulfur_status sulfur_audio_node_disconnect_param(sulfur_audio_node *source, uint32_t output,
                                                 sulfur_audio_node *destination, sulfur_audio_param param);

sulfur_status sulfur_audio_node_start(sulfur_audio_node *node, uint64_t frame);
sulfur_status sulfur_audio_node_stop(sulfur_audio_node *node, uint64_t frame);
sulfur_status sulfur_audio_node_get_state(const sulfur_audio_node *node, sulfur_audio_sound_state *state);

sulfur_status sulfur_audio_node_get_param_information(const sulfur_audio_node *node, sulfur_audio_param param,
                                               sulfur_audio_param_information *info);
sulfur_status sulfur_audio_node_get_param(const sulfur_audio_node *node, sulfur_audio_param param, float *value);
sulfur_status sulfur_audio_node_set_param(sulfur_audio_node *node, sulfur_audio_param param, float value);
sulfur_status sulfur_audio_node_set_param_at(sulfur_audio_node *node, sulfur_audio_param param, float value,
                                             uint64_t frame);
sulfur_status sulfur_audio_node_ramp_param(sulfur_audio_node *node, sulfur_audio_param param, float value,
                                           uint64_t frame, sulfur_audio_param_ramp ramp);
sulfur_status sulfur_audio_node_approach_param(sulfur_audio_node *node, sulfur_audio_param param, float target,
                                               uint64_t frame, double time_constant_frames);
sulfur_status sulfur_audio_node_cancel_param(sulfur_audio_node *node, sulfur_audio_param param, uint64_t frame);

#ifdef __cplusplus
}
#endif

#endif
