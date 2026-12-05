#include <sulfur/format/video/recording.h>

#include <stdlib.h>
#include <string.h>

typedef struct packet_queue {
    sulfur_webm_packet *packets;
    size_t start, count;
} packet_queue;

struct sulfur_video_recording {
    sulfur_video_encoder *video;
    sulfur_audio_opus_packet_encoder *audio;
    sulfur_webm_writer *writer;
    packet_queue pending_video, pending_audio;
    size_t capacity, max_packet_bytes;
    sulfur_status failure;
    bool finalizing, finalized;
};

void sulfur_video_recording_config_default(sulfur_video_recording_config *config)
{
    if (config) {
        *config = (sulfur_video_recording_config){.queue_packets = 32, .allow_fallback = true};
        sulfur_video_codec_config_default(&config->video);
        sulfur_webm_limits_default(&config->limits);
    }
}

static sulfur_status queue_packet(sulfur_video_recording *recording, packet_queue *queue, sulfur_webm_packet packet)
{
    if (queue->count == recording->capacity || packet.size > recording->max_packet_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    void *data = malloc(packet.size);
    if (!data) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(data, packet.data, packet.size);
    packet.data = data;
    queue->packets[(queue->start + queue->count) % recording->capacity] = packet;
    ++queue->count;
    return SULFUR_STATUS_SUCCESS;
}

static void pop_packet(sulfur_video_recording *recording, packet_queue *queue)
{
    free((void *)queue->packets[queue->start].data);
    queue->start = (queue->start + 1) % recording->capacity;
    --queue->count;
}

static sulfur_status multiplex(sulfur_video_recording *recording)
{
    packet_queue *video = &recording->pending_video;
    packet_queue *audio = &recording->pending_audio;
    while ((video->count && audio->count) || ((!recording->audio || recording->finalizing) && (video->count || audio->count))) {
        packet_queue *next = video;
        if (audio->count && (!video->count ||
            audio->packets[audio->start].timestamp_ns <= video->packets[video->start].timestamp_ns)) {
            next = audio;
        }
        sulfur_status status = sulfur_webm_writer_submit(recording->writer, &next->packets[next->start]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        pop_packet(recording, next);
    }
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t sample_time(uint64_t sample)
{
    return sample / SULFUR_AUDIO_OPUS_SAMPLE_RATE * 1000000000ULL +
        sample % SULFUR_AUDIO_OPUS_SAMPLE_RATE * 1000000000ULL / SULFUR_AUDIO_OPUS_SAMPLE_RATE;
}

static sulfur_status write_audio_packet(const sulfur_audio_opus_packet *packet, void *user)
{
    sulfur_video_recording *recording = user;
    if (packet->first_sample / SULFUR_AUDIO_OPUS_SAMPLE_RATE >= INT64_MAX / 1000000000ULL) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint64_t timestamp = sample_time(packet->first_sample);
    return queue_packet(recording, &recording->pending_audio, (sulfur_webm_packet){
        .data = packet->data, .size = packet->size, .track = 2, .keyframe = true,
        .timestamp_ns = timestamp, .duration_ns = sample_time(packet->first_sample + packet->samples) - timestamp,
        .discard_padding_ns = (int64_t)sample_time(packet->end_trim),
    });
}

sulfur_status sulfur_video_recording_open(const sulfur_video_context *context,
    const sulfur_video_recording_config *config, const char *path, sulfur_video_recording **recording)
{
    if (!context || !config || !path || !recording || config->queue_packets < 4 ||
        config->queue_packets > SIZE_MAX / sizeof(sulfur_webm_packet) ||
        (config->audio.channel_count && config->audio.sample_rate != SULFUR_AUDIO_OPUS_SAMPLE_RATE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *recording = NULL;
    sulfur_video_recording *created = calloc(1, sizeof(*created));
    if (!created) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->capacity = config->queue_packets;
    created->max_packet_bytes = config->limits.max_packet_bytes;
    created->pending_video.packets = calloc(created->capacity, sizeof(sulfur_webm_packet));
    if (config->audio.channel_count) {
        created->pending_audio.packets = calloc(created->capacity, sizeof(sulfur_webm_packet));
    }
    sulfur_status status = SULFUR_STATUS_ALLOCATION_FAILED;
    if (!created->pending_video.packets || (config->audio.channel_count && !created->pending_audio.packets)) {
        goto fail;
    }
    status = sulfur_video_encoder_create(context, &config->video,
        config->preferred_backend, config->allow_fallback, &created->video);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto fail;
    }
    size_t private_size;
    status = sulfur_video_encoder_configuration(created->video, NULL, 0, &private_size);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto fail;
    }
    if (!private_size || private_size > config->limits.max_header_bytes) {
        status = SULFUR_STATUS_INVALID_RANGE;
        goto fail;
    }
    void *av1_private = malloc(private_size);
    if (!av1_private) {
        status = SULFUR_STATUS_ALLOCATION_FAILED;
        goto fail;
    }
    status = sulfur_video_encoder_configuration(created->video, av1_private, private_size, &private_size);
    sulfur_webm_track tracks[2] = {{
        .number = 1, .codec = SULFUR_WEBM_AV1, .width = config->video.frame.width, .height = config->video.frame.height,
        .codec_private = av1_private, .codec_private_size = private_size,
    }};
    if (status == SULFUR_STATUS_SUCCESS && config->audio.channel_count) {
        status = sulfur_audio_opus_packet_encoder_create(&config->audio, &config->audio_options,
            write_audio_packet, created, &created->audio);
        if (status == SULFUR_STATUS_SUCCESS) {
            size_t size;
            uint32_t pre_skip;
            const void *header = sulfur_audio_opus_packet_encoder_header(created->audio, &size, &pre_skip);
            tracks[1] = (sulfur_webm_track){.number = 2, .codec = SULFUR_WEBM_OPUS, .channels = config->audio.channel_count,
                .sample_rate = SULFUR_AUDIO_OPUS_SAMPLE_RATE, .codec_private = header, .codec_private_size = size,
                .codec_delay_ns = sample_time(pre_skip), .seek_preroll_ns = 80000000};
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_webm_writer_open_file(path, tracks, created->audio ? 2 : 1, &config->limits, &created->writer);
    }
    free(av1_private);
    if (status != SULFUR_STATUS_SUCCESS) {
        goto fail;
    }
    *recording = created;
    return SULFUR_STATUS_SUCCESS;
fail:
    sulfur_video_recording_destroy(created);
    return status;
}

static sulfur_status receive_video(sulfur_video_recording *recording)
{
    sulfur_video_packet packet;
    sulfur_status status;
    while ((status = sulfur_video_encoder_receive(recording->video, &packet)) == SULFUR_STATUS_SUCCESS) {
        status = queue_packet(recording, &recording->pending_video, (sulfur_webm_packet){
            .data = packet.data, .size = packet.size, .track = 1,
            .timestamp_ns = packet.timestamp_ns, .duration_ns = packet.duration_ns, .keyframe = packet.keyframe,
        });
        if (status == SULFUR_STATUS_SUCCESS) {
            status = multiplex(recording);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return status == SULFUR_STATUS_RESOURCE_BUSY ? SULFUR_STATUS_SUCCESS : status;
}

sulfur_status sulfur_video_recording_submit_frame(sulfur_video_recording *recording, const sulfur_video_frame *frame)
{
    if (!recording || !frame || recording->finalizing) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (recording->failure != SULFUR_STATUS_SUCCESS) {
        return recording->failure;
    }
    if (recording->pending_video.count == recording->capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_video_encoder_submit(recording->video, frame);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    recording->failure = receive_video(recording);
    return recording->failure;
}

sulfur_status sulfur_video_recording_submit_audio(sulfur_video_recording *recording, const sulfur_audio_buffer_view *audio)
{
    if (!recording || !recording->audio || !audio || recording->finalizing || audio->frames > 960) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (recording->failure != SULFUR_STATUS_SUCCESS) {
        return recording->failure;
    }
    if (recording->pending_audio.count >= recording->capacity - 2) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_audio_opus_packet_encoder_write(recording->audio, audio);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = multiplex(recording);
    }
    recording->failure = status;
    return status;
}

sulfur_status sulfur_video_recording_finalize(sulfur_video_recording *recording)
{
    if (!recording) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (recording->finalized || recording->failure != SULFUR_STATUS_SUCCESS) {
        return recording->failure;
    }
    sulfur_status status = sulfur_video_encoder_drain(recording->video);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = receive_video(recording);
    }
    if (status == SULFUR_STATUS_SUCCESS && recording->audio) {
        status = sulfur_audio_opus_packet_encoder_drain(recording->audio);
    }
    recording->finalizing = true;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = multiplex(recording);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_webm_writer_finalize(recording->writer);
    }
    recording->finalized = status == SULFUR_STATUS_SUCCESS;
    recording->failure = status;
    return status;
}

void sulfur_video_recording_destroy(sulfur_video_recording *recording)
{
    if (recording) {
        sulfur_video_encoder_destroy(recording->video);
        sulfur_audio_opus_packet_encoder_destroy(recording->audio);
        sulfur_webm_writer_destroy(recording->writer);
        while (recording->pending_video.count) {
            pop_packet(recording, &recording->pending_video);
        }
        while (recording->pending_audio.count) {
            pop_packet(recording, &recording->pending_audio);
        }
        free(recording->pending_video.packets);
        free(recording->pending_audio.packets);
        free(recording);
    }
}
