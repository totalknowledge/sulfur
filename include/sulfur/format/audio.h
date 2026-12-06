#ifndef SULFUR_FORMAT_AUDIO_H
#define SULFUR_FORMAT_AUDIO_H

#include <sulfur/format/audio/aac.h>
#include <sulfur/format/audio/codec.h>
#include <sulfur/format/audio/flac.h>
#include <sulfur/format/audio/iamf.h>
#include <sulfur/format/audio/midi.h>
#include <sulfur/format/audio/mp3.h>
#include <sulfur/format/audio/opus.h>
#include <sulfur/format/audio/vorbis.h>
#include <sulfur/format/audio/wav.h>

#ifdef __cplusplus
extern "C" {
#endif

const sulfur_audio_codec *const *sulfur_format_audio_codecs(size_t *count);
sulfur_status sulfur_audio_load(const char *location, sulfur_audio_decoder **decoder);
sulfur_status sulfur_audio_load_memory(const void *data, size_t size, sulfur_audio_decoder **decoder);
sulfur_status sulfur_audio_decoder_load(const char *location, size_t max_source_bytes, sulfur_audio_decoder **decoder);
sulfur_status sulfur_audio_decoder_load_memory(const void *data, size_t size, sulfur_audio_decoder **decoder);

#ifdef __cplusplus
}
#endif

#endif
