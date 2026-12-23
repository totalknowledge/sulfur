#include <sulfur/format/audio/opus.h>
#include <sulfur/format/audio/webm.h>

#include <stdlib.h>

struct sulfur_webm_audio_stream {
    sulfur_webm_reader *reader;
    sulfur_audio_opus_packet_decoder *decoder;
    uint64_t track, codec_delay, minimum_sample, next_packet_sample, tolerance;
    bool started, failed;
};

static uint64_t timestamp_sample(uint64_t timestamp)
{
    return timestamp / 1000000000ULL * SULFUR_AUDIO_OPUS_SAMPLE_RATE +
        (timestamp % 1000000000ULL * SULFUR_AUDIO_OPUS_SAMPLE_RATE + 500000000ULL) / 1000000000ULL;
}

sulfur_status sulfur_webm_audio_stream_create(sulfur_webm_reader *reader, uint64_t track, sulfur_webm_audio_stream **stream)
{
    const sulfur_webm_information *info = sulfur_webm_reader_information(reader);
    if (!info || !stream) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *stream = NULL;
    const sulfur_webm_track *selected = NULL;
    for (size_t i = 0; i < info->track_count; ++i) {
        const sulfur_webm_track *candidate = sulfur_webm_reader_track(reader, i);
        if (candidate->codec == SULFUR_WEBM_OPUS && (!track || candidate->number == track)) {
            selected = candidate;
            break;
        }
    }
    if (!selected) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_webm_audio_stream *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->reader = reader;
    created->track = selected->number;
    created->codec_delay = timestamp_sample(selected->codec_delay_ns);
    created->tolerance = timestamp_sample(info->timestamp_scale_ns);
    sulfur_status status = sulfur_audio_opus_packet_decoder_create(selected->codec_private, selected->codec_private_size,
        &created->decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_webm_reader_select(reader, selected->number);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_webm_audio_stream_destroy(created);
        return status;
    }
    *stream = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_webm_audio_stream_destroy(sulfur_webm_audio_stream *stream)
{
    if (stream) {
        sulfur_audio_opus_packet_decoder_destroy(stream->decoder);
        free(stream);
    }
}

sulfur_status sulfur_webm_audio_stream_seek(sulfur_webm_audio_stream *stream, uint64_t timestamp_ns)
{
    if (!stream) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t actual;
    sulfur_status status = sulfur_webm_reader_seek(stream->reader, stream->track, timestamp_ns, &actual);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_opus_packet_decoder_reset(stream->decoder, actual == 0);
        stream->failed = status != SULFUR_STATUS_SUCCESS;
        stream->started = false;
        stream->minimum_sample = timestamp_sample(timestamp_ns);
    }
    return status;
}

sulfur_status sulfur_webm_audio_stream_read(sulfur_webm_audio_stream *stream, size_t packet_budget,
    sulfur_audio_buffer_view *view, uint64_t *first_sample, bool *eof)
{
    if (!stream || !packet_budget || !view || !first_sample || !eof) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *view = (sulfur_audio_buffer_view){0};
    *first_sample = 0;
    *eof = false;
    if (stream->failed) {
        return SULFUR_STATUS_INVALID_PROGRAM;
    }
    while (packet_budget--) {
        sulfur_webm_packet packet;
        sulfur_status status = sulfur_webm_reader_next(stream->reader, &packet, eof);
        if (status != SULFUR_STATUS_SUCCESS || *eof) {
            stream->failed = status != SULFUR_STATUS_SUCCESS;
            return status;
        }
        if (packet.track != stream->track || packet.discard_padding_ns < 0 || packet.discard_padding_ns > 120000000) {
            stream->failed = true;
            return SULFUR_STATUS_UNSUPPORTED;
        }
        uint64_t packet_sample = timestamp_sample(packet.timestamp_ns);
        const uint64_t delta = packet_sample >= stream->next_packet_sample ?
            packet_sample - stream->next_packet_sample : stream->next_packet_sample - packet_sample;
        if (stream->started && (packet.lace_index || delta <= stream->tolerance)) {
            packet_sample = stream->next_packet_sample;
        }
        const uint32_t end_trim = (uint32_t)timestamp_sample((uint64_t)packet.discard_padding_ns);
        sulfur_audio_buffer_view samples;
        uint32_t decoded, pre_skipped;
        status = sulfur_audio_opus_packet_decoder_read(stream->decoder, packet.data, packet.size, end_trim,
            &samples, &decoded, &pre_skipped);
        if (status != SULFUR_STATUS_SUCCESS) {
            stream->failed = true;
            return status;
        }
        stream->started = true;
        stream->next_packet_sample = packet_sample + decoded;
        const uint64_t encoded_start = packet_sample + pre_skipped;
        const uint64_t minimum = stream->minimum_sample + stream->codec_delay;
        const uint64_t first = encoded_start < minimum ? minimum : encoded_start;
        const uint64_t trim = first - encoded_start;
        if (trim < samples.frames) {
            status = sulfur_audio_buffer_view_slice(&samples, (size_t)trim, samples.frames - (size_t)trim, view);
            if (status == SULFUR_STATUS_SUCCESS) {
                *first_sample = first - stream->codec_delay;
            }
            return status;
        }
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}
