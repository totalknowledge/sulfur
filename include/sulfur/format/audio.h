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

#ifdef __cplusplus
}
#endif

#endif
