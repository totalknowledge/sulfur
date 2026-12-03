#ifndef SULFUR_FORMAT_AUDIO_H
#define SULFUR_FORMAT_AUDIO_H

#include <sulfur/format/audio/codec.h>
#include <sulfur/format/audio/wav.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Every codec Sulfur Format provides, for sulfur_audio_decoder_open. */
const sulfur_audio_codec *const *sulfur_format_audio_codecs(size_t *count);

#ifdef __cplusplus
}
#endif

#endif
