#ifndef SULFUR_FORMAT_AUDIO_WAV_H
#define SULFUR_FORMAT_AUDIO_WAV_H

#include <sulfur/format/audio/codec.h>

#ifdef __cplusplus
extern "C" {
#endif

/* RIFF WAVE with PCM (U8, S16, S24, S32) or IEEE float (F32, F64) samples,
 * plain or WAVE_FORMAT_EXTENSIBLE with a speaker mask. Encodes interleaved
 * formats whose positioned channels follow the speaker mask order. */
const sulfur_audio_codec *sulfur_audio_wav_codec(void);

#ifdef __cplusplus
}
#endif

#endif
