#ifndef SULFUR_FORMAT_WEBM_H
#define SULFUR_FORMAT_WEBM_H

#include <sulfur/format/asset.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_webm_reader sulfur_webm_reader;
typedef struct sulfur_webm_writer sulfur_webm_writer;

typedef enum sulfur_webm_codec {
    SULFUR_WEBM_OTHER,
    SULFUR_WEBM_AV1,
    SULFUR_WEBM_OPUS,
} sulfur_webm_codec;

typedef struct sulfur_webm_limits {
    size_t max_source_bytes, max_header_bytes, max_packet_bytes, max_tracks, max_blocks;
    size_t max_queued_audio_packets, max_queued_audio_bytes;
} sulfur_webm_limits;

typedef struct sulfur_webm_track {
    uint64_t number, uid;
    sulfur_webm_codec codec;
    uint32_t width, height, sample_rate, channels;
    uint64_t default_duration_ns, codec_delay_ns, seek_preroll_ns;
    const char *name, *language;
    const void *codec_private;
    size_t codec_private_size;
} sulfur_webm_track;

typedef struct sulfur_webm_information {
    uint64_t duration_ns, timestamp_scale_ns;
    size_t track_count;
    const char *title, *writing_app;
} sulfur_webm_information;

typedef struct sulfur_webm_packet {
    const void *data;
    size_t size;
    uint64_t track, timestamp_ns, duration_ns;
    int64_t discard_padding_ns;
    bool keyframe, invisible;
    uint16_t lace_index, lace_count;
} sulfur_webm_packet;

void sulfur_webm_limits_default(sulfur_webm_limits *limits);
sulfur_status sulfur_webm_reader_open(const char *location, const sulfur_webm_limits *limits,
    sulfur_webm_reader **reader);
sulfur_status sulfur_webm_reader_open_file(const char *path, const sulfur_webm_limits *limits,
    sulfur_webm_reader **reader);
sulfur_status sulfur_webm_reader_open_memory(const void *data, size_t size, const sulfur_webm_limits *limits,
    sulfur_webm_reader **reader);
sulfur_status sulfur_webm_reader_resolve(const sulfur_asset_resolver *resolver, sulfur_asset_transfer_budget *budget,
    sulfur_asset_transfer_scope *scope, const char *source, const char *reference, const sulfur_webm_limits *limits,
    sulfur_asset_diagnostic *diagnostic, sulfur_webm_reader **reader);
void sulfur_webm_reader_destroy(sulfur_webm_reader *reader);
const sulfur_webm_information *sulfur_webm_reader_information(const sulfur_webm_reader *reader);
const sulfur_webm_track *sulfur_webm_reader_track(const sulfur_webm_reader *reader, size_t index);
sulfur_status sulfur_webm_reader_select(sulfur_webm_reader *reader, uint64_t track);
sulfur_status sulfur_webm_reader_next(sulfur_webm_reader *reader, sulfur_webm_packet *packet, bool *eof);
sulfur_status sulfur_webm_reader_seek(sulfur_webm_reader *reader, uint64_t track,
    uint64_t timestamp_nanoseconds, uint64_t *actual_nanoseconds);

sulfur_status sulfur_webm_writer_open_file(const char *path, const sulfur_webm_track *tracks, size_t count,
    const sulfur_webm_limits *limits, sulfur_webm_writer **writer);
sulfur_status sulfur_webm_writer_submit(sulfur_webm_writer *writer, const sulfur_webm_packet *packet);
sulfur_status sulfur_webm_writer_finalize(sulfur_webm_writer *writer);
void sulfur_webm_writer_destroy(sulfur_webm_writer *writer);

#ifdef __cplusplus
}
#endif

#endif
