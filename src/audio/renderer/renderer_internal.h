#ifndef SULFUR_AUDIO_RENDERER_INTERNAL_H
#define SULFUR_AUDIO_RENDERER_INTERNAL_H

#include <sulfur/audio.h>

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

#endif
