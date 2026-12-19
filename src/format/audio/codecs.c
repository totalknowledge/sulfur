#include "platform/platform_internal.h"
#ifndef _WIN32
#include <pthread.h>
#endif
#include <sulfur/format/audio.h>
#include <sulfur/format/asset.h>
#include "../asset_io_internal.h"
#include "codec_internal.h"

#include <stdlib.h>
#include <string.h>

static const sulfur_audio_codec *codecs[8];
static pthread_once_t codecs_once = PTHREAD_ONCE_INIT;

static void initialize_codecs(void)
{
    codecs[0] = sulfur_audio_wav_codec();
    codecs[1] = sulfur_audio_midi_codec();
    codecs[2] = sulfur_audio_vorbis_codec();
    codecs[3] = sulfur_audio_opus_codec();
    codecs[4] = sulfur_audio_flac_codec();
    codecs[5] = sulfur_audio_aac_codec();
    codecs[6] = sulfur_audio_mp3_codec();
    codecs[7] = sulfur_audio_iamf_codec();
}

const sulfur_audio_codec *const *sulfur_format_audio_codecs(size_t *count)
{
    pthread_once(&codecs_once, initialize_codecs);
    if (count != NULL) {
        *count = sizeof(codecs) / sizeof(codecs[0]);
    }
    return codecs;
}


sulfur_status sulfur_audio_decoder_load_memory(const void *data, size_t size, sulfur_audio_decoder **decoder)
{
    size_t count;
    const sulfur_audio_codec *const *available = sulfur_format_audio_codecs(&count);
    return sulfur_audio_decoder_open(available, count, data, size, decoder);
}

sulfur_status sulfur_audio_decoder_load(const char *location, size_t max_source_bytes, sulfur_audio_decoder **decoder)
{
    if (decoder == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *decoder = NULL;
    sulfur_asset_resource resource;
    sulfur_status status = sulfur_asset_load(location, max_source_bytes, &resource);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_decoder_load_memory(resource.data, resource.size, decoder);
        if (status == SULFUR_STATUS_SUCCESS) {
            audio_decoder_own_source(*decoder, resource.data, resource.release, resource.user);
            resource = (sulfur_asset_resource){0};
        }
    }
    sulfur_asset_resource_release(&resource);
    return status;
}


sulfur_status sulfur_audio_load(const char *location, sulfur_audio_decoder **decoder)
{
    return sulfur_audio_decoder_load(location, 64U << 20U, decoder);
}

sulfur_status sulfur_audio_load_memory(const void *data, size_t size, sulfur_audio_decoder **decoder)
{
    if (decoder == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *decoder = NULL;
    if (data == NULL || size == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    void *copy = malloc(size);
    if (copy == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(copy, data, size);
    const sulfur_status status = sulfur_audio_decoder_load_memory(copy, size, decoder);
    if (status == SULFUR_STATUS_SUCCESS) {
        audio_decoder_own_source(*decoder, copy, asset_release_buffer, NULL);
    } else {
        free(copy);
    }
    return status;
}
