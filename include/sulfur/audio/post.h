#ifndef SULFUR_AUDIO_POST_H
#define SULFUR_AUDIO_POST_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_loudness_meter sulfur_audio_loudness_meter;

typedef struct sulfur_audio_loudness {
    double momentary_lufs;
    double short_term_lufs;
    double integrated_lufs;
    double sample_peak_dbfs;
    double true_peak_dbtp;
    uint64_t frames;
} sulfur_audio_loudness;

sulfur_status sulfur_audio_loudness_meter_create(const sulfur_audio_layout *layout, uint32_t sample_rate,
                                                 sulfur_audio_loudness_meter **meter);
void sulfur_audio_loudness_meter_destroy(sulfur_audio_loudness_meter *meter);
sulfur_status sulfur_audio_loudness_meter_reset(sulfur_audio_loudness_meter *meter);
sulfur_status sulfur_audio_loudness_meter_process(sulfur_audio_loudness_meter *meter,
                                                  const sulfur_audio_buffer_view *samples);
sulfur_status sulfur_audio_loudness_meter_get(const sulfur_audio_loudness_meter *meter,
                                              sulfur_audio_loudness *loudness);
sulfur_status sulfur_audio_loudness_normalization_gain(double program_lufs, double target_lufs,
                                                       double max_gain_db, float *gain);

typedef struct sulfur_audio_limiter_description {
    double threshold_dbtp;
    double release_seconds;
    double lookahead_seconds;
} sulfur_audio_limiter_description;

typedef struct sulfur_audio_limiter sulfur_audio_limiter;

sulfur_audio_limiter_description sulfur_audio_limiter_description_default(void);
sulfur_status sulfur_audio_limiter_create(const sulfur_audio_limiter_description *desc, uint32_t channel_count,
                                          uint32_t sample_rate, sulfur_audio_limiter **limiter);
void sulfur_audio_limiter_destroy(sulfur_audio_limiter *limiter);
sulfur_status sulfur_audio_limiter_latency(const sulfur_audio_limiter *limiter, size_t *frames);
sulfur_status sulfur_audio_limiter_process(sulfur_audio_limiter *limiter, const sulfur_audio_buffer_view *samples);
sulfur_status sulfur_audio_limiter_gain_reduction(const sulfur_audio_limiter *limiter, double *decibels);

typedef struct sulfur_audio_post_processing {
    double output_gain_db;
    bool normalize_loudness;
    double program_loudness_lufs;
    double target_loudness_lufs;
    double max_normalization_gain_db;
    bool limit;
    sulfur_audio_limiter_description limiter;
} sulfur_audio_post_processing;

sulfur_audio_post_processing sulfur_audio_post_processing_default(void);
sulfur_status sulfur_audio_renderer_set_post_processing(sulfur_audio_renderer *renderer,
                                                        const sulfur_audio_post_processing *post);
sulfur_status sulfur_audio_renderer_get_post_processing(const sulfur_audio_renderer *renderer,
                                                        sulfur_audio_post_processing *post);
sulfur_status sulfur_audio_renderer_get_latency(const sulfur_audio_renderer *renderer, size_t *frames);

#ifdef __cplusplus
}
#endif

#endif
