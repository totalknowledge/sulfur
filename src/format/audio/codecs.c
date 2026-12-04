#include <sulfur/format/audio.h>

const sulfur_audio_codec *const *sulfur_format_audio_codecs(size_t *count)
{
    static const sulfur_audio_codec *codecs[8];
    codecs[0] = sulfur_audio_wav_codec();
    codecs[1] = sulfur_audio_midi_codec();
    codecs[2] = sulfur_audio_vorbis_codec();
    codecs[3] = sulfur_audio_opus_codec();
    codecs[4] = sulfur_audio_flac_codec();
    codecs[5] = sulfur_audio_aac_codec();
    codecs[6] = sulfur_audio_mp3_codec();
    codecs[7] = sulfur_audio_iamf_codec();
    if (count != NULL) {
        *count = sizeof(codecs) / sizeof(codecs[0]);
    }
    return codecs;
}
