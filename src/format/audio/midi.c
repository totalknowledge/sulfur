#include "codec_internal.h"

#include <sulfur/format/audio/midi.h>

#include <stdlib.h>
#include <string.h>

enum {
    MIDI_HEADER_SIZE = 14,
    MIDI_CHUNK_HEADER_SIZE = 8,
    MIDI_DEFAULT_TEMPO_US = 500000,
    META_END_OF_TRACK = 0x2F,
    META_SET_TEMPO = 0x51,
    MIDI_SAMPLE_RATE = 48000,
    MIDI_VOICES = 64,
    MIDI_QUEUED_EVENTS = 512,
    MIDI_DECODE_FRAMES = 1024,
    MIDI_RELEASE_TAIL_FRAMES = 48000,
};

#define NANOSECONDS_PER_SECOND 1000000000ULL

typedef struct parsed_event {
    sulfur_audio_midi_event event;
    size_t order;
} parsed_event;

struct sulfur_audio_midi_sequence {
    sulfur_audio_midi_information info;
    parsed_event *events;
    size_t capacity;
};

typedef struct track_reader {
    const unsigned char *bytes;
    size_t size;
    size_t offset;
} track_reader;

static uint32_t read_be16(const unsigned char *bytes)
{
    return (uint32_t)bytes[0] << 8U | bytes[1];
}

static uint32_t read_be32(const unsigned char *bytes)
{
    return read_be16(bytes) << 16U | read_be16(bytes + 2);
}

static uint64_t scale(uint64_t value, uint64_t numerator, uint64_t denominator)
{
    return value / denominator * numerator + value % denominator * numerator / denominator;
}

static bool read_byte(track_reader *reader, uint8_t *value)
{
    if (reader->offset >= reader->size) {
        return false;
    }
    *value = reader->bytes[reader->offset++];
    return true;
}

static bool read_variable_length(track_reader *reader, uint32_t *value)
{
    *value = 0U;
    for (int count = 0; count < 4; count++) {
        uint8_t byte = 0U;
        if (!read_byte(reader, &byte)) {
            return false;
        }
        *value = *value << 7U | (byte & 0x7FU);
        if ((byte & 0x80U) == 0U) {
            return true;
        }
    }
    return false;
}

static sulfur_status append_event(sulfur_audio_midi_sequence *sequence, const sulfur_audio_midi_event *event)
{
    if (sequence->info.event_count == sequence->capacity) {
        size_t capacity = sequence->capacity == 0U ? 256U : sequence->capacity * 2U;
        if (capacity > SIZE_MAX / sizeof(*sequence->events)) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        parsed_event *events = realloc(sequence->events, capacity * sizeof(*events));
        if (events == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        sequence->events = events;
        sequence->capacity = capacity;
    }
    size_t order = sequence->info.event_count++;
    sequence->events[order] = (parsed_event){.event = *event, .order = order};
    return SULFUR_STATUS_SUCCESS;
}

static size_t channel_data_bytes(uint8_t status)
{
    uint8_t kind = status & 0xF0U;
    return kind == 0xC0U || kind == 0xD0U ? 1U : 2U;
}

static sulfur_status parse_track(sulfur_audio_midi_sequence *sequence, track_reader *reader, uint16_t track)
{
    uint64_t tick = 0U;
    uint8_t running_status = 0U;
    while (reader->offset < reader->size) {
        uint32_t delta = 0U;
        uint8_t status = 0U;
        if (!read_variable_length(reader, &delta) || !read_byte(reader, &status)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        tick += delta;
        sulfur_audio_midi_event event = {.tick = tick, .track = track};
        if (status == 0xFFU) {
            uint8_t type = 0U;
            uint32_t length = 0U;
            if (!read_byte(reader, &type) || type >= 0x80U || !read_variable_length(reader, &length) ||
                length > reader->size - reader->offset) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            event.kind = SULFUR_AUDIO_MIDI_EVENT_META;
            event.status = type;
            event.payload = reader->bytes + reader->offset;
            event.payload_size = length;
            reader->offset += length;
            running_status = 0U;
        } else if (status == 0xF0U || status == 0xF7U) {
            uint32_t length = 0U;
            if (!read_variable_length(reader, &length) || length > reader->size - reader->offset) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            event.kind = SULFUR_AUDIO_MIDI_EVENT_SYSTEM_EXCLUSIVE;
            event.status = status;
            event.payload = reader->bytes + reader->offset;
            event.payload_size = length;
            reader->offset += length;
            running_status = 0U;
        } else {
            if (status < 0x80U) {
                if (running_status == 0U) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                reader->offset--;
                status = running_status;
            } else if (status > 0xEFU) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            running_status = status;
            event.kind = SULFUR_AUDIO_MIDI_EVENT_CHANNEL;
            event.status = status;
            if (!read_byte(reader, &event.data1) || event.data1 >= 0x80U) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (channel_data_bytes(status) == 2U && (!read_byte(reader, &event.data2) || event.data2 >= 0x80U)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        sulfur_status result = append_event(sequence, &event);
        if (result != SULFUR_STATUS_SUCCESS) {
            return result;
        }
        if (event.kind == SULFUR_AUDIO_MIDI_EVENT_META && event.status == META_END_OF_TRACK) {
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

static int compare_events(const void *first, const void *second)
{
    const parsed_event *left = first;
    const parsed_event *right = second;
    if (left->event.tick != right->event.tick) {
        return left->event.tick < right->event.tick ? -1 : 1;
    }
    return left->order < right->order ? -1 : left->order > right->order ? 1 : 0;
}

static void assign_times(sulfur_audio_midi_sequence *sequence)
{
    uint16_t division = sequence->info.division;
    uint64_t base_tick = 0U;
    uint64_t base_ns = 0U;
    uint64_t tempo_ns = (uint64_t)MIDI_DEFAULT_TEMPO_US * 1000U;
    for (size_t index = 0U; index < sequence->info.event_count; index++) {
        sulfur_audio_midi_event *event = &sequence->events[index].event;
        if ((division & 0x8000U) != 0U) {
            uint64_t frames_per_second = (uint64_t)(-(int8_t)(division >> 8U));
            uint64_t ticks_per_frame = division & 0xFFU;
            event->time_ns = frames_per_second == 29U
                                 ? scale(event->tick, NANOSECONDS_PER_SECOND * 1001U, 30000U * ticks_per_frame)
                                 : scale(event->tick, NANOSECONDS_PER_SECOND, frames_per_second * ticks_per_frame);
            continue;
        }
        event->time_ns = base_ns + scale(event->tick - base_tick, tempo_ns, division);
        if (event->kind == SULFUR_AUDIO_MIDI_EVENT_META && event->status == META_SET_TEMPO &&
            event->payload_size == 3U) {
            base_tick = event->tick;
            base_ns = event->time_ns;
            tempo_ns = (uint64_t)(event->payload[0] << 16U | event->payload[1] << 8U | event->payload[2]) * 1000U;
        }
    }
    sequence->info.duration_ns =
        sequence->info.event_count == 0U ? 0U : sequence->events[sequence->info.event_count - 1U].event.time_ns;
}

static sulfur_status validate_division(uint16_t division)
{
    if ((division & 0x8000U) == 0U) {
        return division == 0U ? SULFUR_STATUS_INVALID_ARGUMENT : SULFUR_STATUS_SUCCESS;
    }
    int frames_per_second = -(int8_t)(division >> 8U);
    bool known_rate = frames_per_second == 24 || frames_per_second == 25 || frames_per_second == 29 ||
                      frames_per_second == 30;
    return known_rate && (division & 0xFFU) != 0U ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
}

static sulfur_status parse_sequence(sulfur_audio_midi_sequence *sequence, const unsigned char *bytes, size_t size)
{
    if (size < MIDI_HEADER_SIZE || memcmp(bytes, "MThd", 4) != 0 || read_be32(bytes + 4) < 6U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint32_t header_size = read_be32(bytes + 4);
    sequence->info.format = (uint16_t)read_be16(bytes + 8);
    sequence->info.track_count = (uint16_t)read_be16(bytes + 10);
    sequence->info.division = (uint16_t)read_be16(bytes + 12);
    if (sequence->info.format > 2U || sequence->info.track_count == 0U ||
        (sequence->info.format == 0U && sequence->info.track_count != 1U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = validate_division(sequence->info.division);
    if (status != SULFUR_STATUS_SUCCESS || header_size > size - MIDI_CHUNK_HEADER_SIZE) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t offset = MIDI_CHUNK_HEADER_SIZE + header_size;
    uint16_t track = 0U;
    while (track < sequence->info.track_count) {
        if (size - offset < MIDI_CHUNK_HEADER_SIZE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        uint32_t chunk_size = read_be32(bytes + offset + 4);
        if (chunk_size > size - offset - MIDI_CHUNK_HEADER_SIZE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (memcmp(bytes + offset, "MTrk", 4) == 0) {
            track_reader reader = {.bytes = bytes + offset + MIDI_CHUNK_HEADER_SIZE, .size = chunk_size};
            status = parse_track(sequence, &reader, track++);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
        }
        offset += MIDI_CHUNK_HEADER_SIZE + chunk_size;
    }
    qsort(sequence->events, sequence->info.event_count, sizeof(*sequence->events), compare_events);
    assign_times(sequence);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_midi_sequence_create(const void *data, size_t size,
                                                sulfur_audio_midi_sequence **sequence)
{
    if (sequence != NULL) {
        *sequence = NULL;
    }
    if (data == NULL || sequence == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_midi_sequence *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = parse_sequence(created, data, size);
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_audio_midi_sequence_destroy(created);
        return status;
    }
    *sequence = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_audio_midi_sequence_destroy(sulfur_audio_midi_sequence *sequence)
{
    if (sequence == NULL) {
        return;
    }
    free(sequence->events);
    free(sequence);
}

sulfur_status sulfur_audio_midi_sequence_get_information(const sulfur_audio_midi_sequence *sequence,
                                                  sulfur_audio_midi_information *info)
{
    if (sequence == NULL || info == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *info = sequence->info;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_midi_sequence_get_event(const sulfur_audio_midi_sequence *sequence, size_t index,
                                                   sulfur_audio_midi_event *event)
{
    if (sequence == NULL || event == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (index >= sequence->info.event_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    *event = sequence->events[index].event;
    return SULFUR_STATUS_SUCCESS;
}

typedef struct midi_decoder {
    sulfur_audio_midi_sequence *sequence;
    sulfur_audio_synth *synth;
    sulfur_audio_buffer *block;
    sulfur_audio_buffer_view block_view;
    uint64_t frame_count;
    uint64_t position;
    size_t next_event;
} midi_decoder;

static const sulfur_audio_format midi_output_format = {
    .sample_type = SULFUR_AUDIO_SAMPLE_F32,
    .layout = SULFUR_AUDIO_INTERLEAVED,
    .sample_rate = MIDI_SAMPLE_RATE,
    .channel_count = 2U,
    .channels = {SULFUR_AUDIO_CHANNEL_FRONT_LEFT, SULFUR_AUDIO_CHANNEL_FRONT_RIGHT},
};

static uint64_t event_frame(const sulfur_audio_midi_event *event)
{
    return scale(event->time_ns, MIDI_SAMPLE_RATE, NANOSECONDS_PER_SECOND);
}

static bool midi_recognize(const unsigned char *data, size_t size)
{
    return size >= 4U && memcmp(data, "MThd", 4) == 0;
}

static void midi_close(void *state)
{
    midi_decoder *decoder = state;
    sulfur_audio_buffer_destroy(decoder->block);
    sulfur_audio_synth_destroy(decoder->synth);
    sulfur_audio_midi_sequence_destroy(decoder->sequence);
    free(decoder);
}

static sulfur_status midi_open(const unsigned char *data, size_t size, sulfur_audio_format *format,
                               uint64_t *frame_count, void **state)
{
    midi_decoder *decoder = calloc(1, sizeof(*decoder));
    if (decoder == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_audio_midi_sequence_create(data, size, &decoder->sequence);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_synth_create(&midi_output_format, MIDI_VOICES, MIDI_QUEUED_EVENTS, &decoder->synth);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_buffer_create(&midi_output_format, MIDI_DECODE_FRAMES, &decoder->block);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        midi_close(decoder);
        return status;
    }
    sulfur_audio_buffer_get_view(decoder->block, &decoder->block_view);
    decoder->frame_count =
        scale(decoder->sequence->info.duration_ns, MIDI_SAMPLE_RATE, NANOSECONDS_PER_SECOND) + MIDI_RELEASE_TAIL_FRAMES;
    *format = midi_output_format;
    *frame_count = decoder->frame_count;
    *state = decoder;
    return SULFUR_STATUS_SUCCESS;
}

static uint64_t queue_events_before(midi_decoder *decoder, uint64_t end)
{
    const sulfur_audio_midi_sequence *sequence = decoder->sequence;
    while (decoder->next_event < sequence->info.event_count) {
        const sulfur_audio_midi_event *event = &sequence->events[decoder->next_event].event;
        uint64_t frame = event_frame(event);
        if (frame >= end) {
            break;
        }
        if (event->kind == SULFUR_AUDIO_MIDI_EVENT_CHANNEL) {
            sulfur_status status =
                sulfur_audio_synth_send(decoder->synth, frame, event->status, event->data1, event->data2);
            if (status == SULFUR_STATUS_RESOURCE_BUSY) {
                return frame;
            }
        }
        decoder->next_event++;
    }
    return end;
}

static sulfur_status midi_decode(void *state, size_t frames, sulfur_audio_buffer_view *decoded)
{
    midi_decoder *decoder = state;
    uint64_t remaining = decoder->frame_count - decoder->position;
    size_t count = frames < MIDI_DECODE_FRAMES ? frames : MIDI_DECODE_FRAMES;
    if (remaining < count) {
        count = (size_t)remaining;
    }
    uint64_t queued_until = queue_events_before(decoder, decoder->position + count);
    if (queued_until < decoder->position + count) {
        count = queued_until > decoder->position ? (size_t)(queued_until - decoder->position) : 1U;
    }
    sulfur_audio_buffer_view block;
    sulfur_audio_buffer_view_slice(&decoder->block_view, 0U, count, &block);
    sulfur_status status = count == 0U ? SULFUR_STATUS_SUCCESS
                                       : sulfur_audio_synth_render(decoder->synth, decoder->position, &block);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    decoder->position += count;
    *decoded = block;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status midi_seek(void *state, uint64_t frame)
{
    midi_decoder *decoder = state;
    if (frame > decoder->frame_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_audio_synth_reset(decoder->synth);
    decoder->next_event = 0U;
    uint64_t reached = 0U;
    while (reached < frame) {
        uint64_t queued_until = queue_events_before(decoder, frame);
        uint64_t target = queued_until > reached ? queued_until : reached + 1U;
        sulfur_audio_synth_advance(decoder->synth, target);
        reached = target;
    }
    decoder->position = frame;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_audio_codec midi_codec = {
    .recognize = midi_recognize,
    .open = midi_open,
    .decode = midi_decode,
    .seek = midi_seek,
    .close = midi_close,
};

const sulfur_audio_codec *sulfur_audio_midi_codec(void)
{
    return &midi_codec;
}
