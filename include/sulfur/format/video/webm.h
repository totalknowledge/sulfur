#ifndef SULFUR_FORMAT_VIDEO_WEBM_H
#define SULFUR_FORMAT_VIDEO_WEBM_H

#include <sulfur/format/webm.h>
#include <sulfur/video.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_webm_video_stream sulfur_webm_video_stream;

sulfur_status sulfur_webm_video_stream_create(sulfur_webm_reader *reader, uint64_t track,
    const sulfur_video_context *context, const sulfur_video_codec_configuration *config,
    const char *preferred_backend, bool allow_fallback, sulfur_webm_video_stream **stream);
void sulfur_webm_video_stream_destroy(sulfur_webm_video_stream *stream);
const char *sulfur_webm_video_stream_backend(const sulfur_webm_video_stream *stream);
sulfur_status sulfur_webm_video_stream_seek(sulfur_webm_video_stream *stream, uint64_t timestamp_nanoseconds);
sulfur_status sulfur_webm_video_stream_read(sulfur_webm_video_stream *stream, size_t packet_budget,
    sulfur_video_frame **frame, bool *eof);

#ifdef __cplusplus
}
#endif

#endif
