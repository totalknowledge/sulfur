#ifndef SULFUR_AUDIO_PIPEWIRE_H
#define SULFUR_AUDIO_PIPEWIRE_H

#include <sulfur/audio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Linux backend that connects to the PipeWire daemon of the current session
 * when it is initialized in an Audio context. */
const sulfur_audio_backend *sulfur_audio_pipewire_backend(void);

#ifdef __cplusplus
}
#endif

#endif
