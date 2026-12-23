#ifndef SULFUR_FORMAT_AUDIO_WEBM_H
#define SULFUR_FORMAT_AUDIO_WEBM_H

#include <sulfur/audio.h>
#include <sulfur/format/webm.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_webm_audio_stream sulfur_webm_audio_stream;

sulfur_status sulfur_webm_audio_stream_create(sulfur_webm_reader *reader, uint64_t track, sulfur_webm_audio_stream **stream);
void sulfur_webm_audio_stream_destroy(sulfur_webm_audio_stream *stream);
sulfur_status sulfur_webm_audio_stream_seek(sulfur_webm_audio_stream *stream, uint64_t timestamp_nanoseconds);
sulfur_status sulfur_webm_audio_stream_read(sulfur_webm_audio_stream *stream, size_t packet_budget,
    sulfur_audio_buffer_view *view, uint64_t *first_sample, bool *eof);

#ifdef __cplusplus
}
#endif

#endif
