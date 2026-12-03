#include <sulfur/audio.h>

#include <math.h>
#include <stdlib.h>

struct sulfur_audio_element {
    sulfur_audio_element_kind kind;
    sulfur_audio_sound *sound;
    float gain;
    sulfur_audio_polar position;
    bool follows_sound;
};

static const sulfur_audio_polar front_at_loudspeaker_distance = {.distance = 1.0};

static sulfur_status create_element(sulfur_audio_element_kind kind, sulfur_audio_sound *sound,
                                    sulfur_audio_element **element)
{
    sulfur_audio_element *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->kind = kind;
    created->sound = sound;
    created->gain = 1.0f;
    created->position = front_at_loudspeaker_distance;
    *element = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_create_channel_based(sulfur_audio_sound *sound, sulfur_audio_element **element)
{
    if (element != NULL) {
        *element = NULL;
    }
    if (sound == NULL || element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return create_element(SULFUR_AUDIO_ELEMENT_CHANNEL_BASED, sound, element);
}

sulfur_status sulfur_audio_element_create_object_based(sulfur_audio_sound *sound, sulfur_audio_element **element)
{
    if (element != NULL) {
        *element = NULL;
    }
    if (sound == NULL || element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    sulfur_audio_sound_get_format(sound, &format);
    if (format.channel_count != 1U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    return create_element(SULFUR_AUDIO_ELEMENT_OBJECT_BASED, sound, element);
}

void sulfur_audio_element_destroy(sulfur_audio_element *element)
{
    free(element);
}

sulfur_status sulfur_audio_element_get_kind(const sulfur_audio_element *element, sulfur_audio_element_kind *kind)
{
    if (element == NULL || kind == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *kind = element->kind;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_get_sound(const sulfur_audio_element *element, sulfur_audio_sound **sound)
{
    if (element == NULL || sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *sound = element->sound;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_set_gain(sulfur_audio_element *element, float gain)
{
    if (element == NULL || !isfinite(gain) || gain < 0.0f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    element->gain = gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_get_gain(const sulfur_audio_element *element, float *gain)
{
    if (element == NULL || gain == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *gain = element->gain;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_set_position(sulfur_audio_element *element, const sulfur_audio_polar *position)
{
    if (element == NULL || position == NULL || !isfinite(position->azimuth_degrees) ||
        !isfinite(position->elevation_degrees) || !isfinite(position->distance) || position->distance < 0.0 ||
        position->elevation_degrees < -90.0 || position->elevation_degrees > 90.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_OBJECT_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    element->position = *position;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_get_position(const sulfur_audio_element *element, sulfur_audio_polar *position)
{
    if (element == NULL || position == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_OBJECT_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *position = element->position;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_set_follows_sound(sulfur_audio_element *element, bool follows_sound)
{
    if (element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_OBJECT_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    element->follows_sound = follows_sound;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_get_follows_sound(const sulfur_audio_element *element, bool *follows_sound)
{
    if (element == NULL || follows_sound == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *follows_sound = element->follows_sound;
    return SULFUR_STATUS_SUCCESS;
}
