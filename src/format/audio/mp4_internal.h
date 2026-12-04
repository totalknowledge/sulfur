#ifndef SULFUR_FORMAT_AUDIO_MP4_INTERNAL_H
#define SULFUR_FORMAT_AUDIO_MP4_INTERNAL_H

#include <sulfur/status.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct mp4_sample {
    uint64_t offset;
    uint32_t size;
    uint32_t duration;
} mp4_sample;

typedef struct mp4_track {
    const unsigned char *entry;
    size_t entry_size;
    uint32_t timescale;
    uint64_t media_start;
    uint64_t media_duration;
    bool edited;
    mp4_sample *samples;
    size_t sample_count;
} mp4_track;

typedef struct mp4_box {
    const unsigned char *payload;
    size_t size;
} mp4_box;

bool mp4_recognize(const unsigned char *data, size_t size, const char *sample_entry);
sulfur_status mp4_find_track(const unsigned char *data, size_t size, const char *sample_entry, mp4_track *track);
void mp4_track_release(mp4_track *track);
bool mp4_child(const unsigned char *data, size_t size, const char *type, mp4_box *box);
size_t mp4_audio_entry_header(const unsigned char *entry, size_t size);

#endif
