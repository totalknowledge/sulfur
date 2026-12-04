#ifndef SULFUR_AUDIO_RENDERER_INTERNAL_H
#define SULFUR_AUDIO_RENDERER_INTERNAL_H

#include <sulfur/audio.h>
#include <sulfur/audio/hrtf.h>

enum { RENDER_CHUNK_FRAMES = 256 };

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

typedef struct binaural_engine binaural_engine;

sulfur_status binaural_engine_create(const sulfur_audio_hrtf *hrtf, uint32_t order, binaural_engine **engine);
void binaural_engine_destroy(binaural_engine *engine);
void binaural_engine_process(binaural_engine *engine, float *const *field, const float *bypass, size_t frames,
                             float *left, float *right);

#endif
