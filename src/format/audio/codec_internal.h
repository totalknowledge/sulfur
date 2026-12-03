#ifndef SULFUR_FORMAT_AUDIO_CODEC_INTERNAL_H
#define SULFUR_FORMAT_AUDIO_CODEC_INTERNAL_H

#include <sulfur/format/audio/codec.h>

typedef struct audio_codec_output {
    unsigned char *bytes;
    size_t size;
    size_t capacity;
} audio_codec_output;

/* NULL bytes reserves size uninitialized bytes. */
sulfur_status audio_codec_output_append(audio_codec_output *output, const void *bytes, size_t size);

/* recognize inspects the leading bytes only. open validates the source and
 * reports its format and frame count. decode returns a view of up to frames
 * decoded frames in the source format, borrowed until the next call, and
 * fewer frames at the end. Decoding hooks are all present or all absent, as
 * are encoding hooks. begin_encode validates format and writes any header,
 * encode appends frames in that format and finish_encode completes output. */
struct sulfur_audio_codec {
    bool (*recognize)(const unsigned char *data, size_t size);
    sulfur_status (*open)(const unsigned char *data, size_t size, sulfur_audio_format *format,
                          uint64_t *frame_count, void **state);
    sulfur_status (*decode)(void *state, size_t frames, sulfur_audio_buffer_view *decoded);
    sulfur_status (*seek)(void *state, uint64_t frame);
    void (*close)(void *state);
    sulfur_status (*begin_encode)(const sulfur_audio_format *format, audio_codec_output *output, void **state);
    sulfur_status (*encode)(void *state, const sulfur_audio_buffer_view *source, audio_codec_output *output);
    sulfur_status (*finish_encode)(void *state, audio_codec_output *output);
    void (*end_encode)(void *state);
};

#endif
