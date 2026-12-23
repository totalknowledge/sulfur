#ifndef SULFUR_AUDIO_RENDERER_INTERNAL_H
#define SULFUR_AUDIO_RENDERER_INTERNAL_H

#include <sulfur/audio.h>
#include <sulfur/audio/hrtf.h>

enum { RENDER_CHUNK_FRAMES = 256 };

sulfur_status renderer_group_fetch(sulfur_audio_renderer_group *group, const sulfur_audio_element *element,
                                   uint64_t frame, size_t frames, sulfur_audio_buffer_view *input);

typedef struct motion_line {
    float *history;
    size_t mask;
    uint64_t written;
    double delay_frames;
    bool primed;
} motion_line;

sulfur_status motion_line_create(size_t max_delay_frames, motion_line *line);
void motion_line_destroy(motion_line *line);
void motion_line_reset(motion_line *line);
void motion_line_process(motion_line *line, const float *input, float *output, size_t frames,
                         double target_delay_frames);

void design_direction(uint32_t point, uint32_t point_count, double *azimuth_degrees, double *elevation_degrees);
double ambisonics_max_energy_weight(uint32_t band, uint32_t order);
sulfur_status ambisonics_decoder_accumulate(const sulfur_audio_layout *layout, uint32_t order, float *panning);
void ambisonics_decoder_from_panning(const sulfur_audio_layout *layout, const float *panning,
                                     uint32_t panning_order, uint32_t order, float *matrix);

enum {
    TRUE_PEAK_PHASES = 4,
    TRUE_PEAK_TAPS = 12,
    TRUE_PEAK_DELAY_FRAMES = 6,
};

typedef struct true_peak_filter {
    float taps[TRUE_PEAK_PHASES - 1][TRUE_PEAK_TAPS];
} true_peak_filter;

typedef struct true_peak_history {
    float samples[TRUE_PEAK_TAPS];
} true_peak_history;

void true_peak_filter_init(true_peak_filter *filter);
float true_peak_push(const true_peak_filter *filter, true_peak_history *history, float sample);

typedef struct sulfur_audio_limiter sulfur_audio_limiter;
typedef struct sulfur_audio_limiter_description sulfur_audio_limiter_description;

bool limiter_desc_valid(const sulfur_audio_limiter_description *desc);
sulfur_status limiter_process_planes(sulfur_audio_limiter *limiter, float *const *planes, size_t frames);

typedef struct binaural_engine binaural_engine;

sulfur_status binaural_engine_create(const sulfur_audio_hrtf *hrtf, uint32_t order, binaural_engine **engine);
void binaural_engine_destroy(binaural_engine *engine);
void binaural_engine_process(binaural_engine *engine, const sulfur_math_executor *executor, float *const *field,
                             const float *bypass, size_t frames, float *left, float *right);

#endif
