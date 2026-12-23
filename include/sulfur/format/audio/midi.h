#ifndef SULFUR_FORMAT_AUDIO_MIDI_H
#define SULFUR_FORMAT_AUDIO_MIDI_H

#include <sulfur/format/audio/codec.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct sulfur_audio_midi_sequence sulfur_audio_midi_sequence;

typedef enum sulfur_audio_midi_event_kind {
    SULFUR_AUDIO_MIDI_EVENT_CHANNEL = 1,
    SULFUR_AUDIO_MIDI_EVENT_META,
    SULFUR_AUDIO_MIDI_EVENT_SYSTEM_EXCLUSIVE,
} sulfur_audio_midi_event_kind;

typedef struct sulfur_audio_midi_event {
    sulfur_audio_midi_event_kind kind;
    uint64_t tick;
    uint64_t time_ns;
    uint16_t track;
    uint8_t status;
    uint8_t data1;
    uint8_t data2;
    const unsigned char *payload;
    size_t payload_size;
} sulfur_audio_midi_event;

typedef struct sulfur_audio_midi_information {
    uint16_t format;
    uint16_t track_count;
    uint16_t division;
    size_t event_count;
    uint64_t duration_ns;
} sulfur_audio_midi_information;

sulfur_status sulfur_audio_midi_sequence_create(const void *data, size_t size,
                                                sulfur_audio_midi_sequence **sequence);
void sulfur_audio_midi_sequence_destroy(sulfur_audio_midi_sequence *sequence);
sulfur_status sulfur_audio_midi_sequence_get_information(const sulfur_audio_midi_sequence *sequence,
                                                  sulfur_audio_midi_information *info);
sulfur_status sulfur_audio_midi_sequence_get_event(const sulfur_audio_midi_sequence *sequence, size_t index,
                                                   sulfur_audio_midi_event *event);

const sulfur_audio_codec *sulfur_audio_midi_codec(void);

#ifdef __cplusplus
}
#endif

#endif
