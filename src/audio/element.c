#include "audio_internal.h"

#include <sulfur/audio/ambisonics.h>

#include <math.h>
#include <stdlib.h>

struct sulfur_audio_element {
    sulfur_audio_element_kind kind;
    sulfur_audio_sound *sound;
    float gain;
    sulfur_audio_polar position;
    sulfur_audio_object_position_function position_provider;
    void *position_user;
    bool follows_sound, spatial_channels;
    uint32_t ambisonic_order;
    sulfur_audio_ambisonics_normalization normalization;
    sulfur_quatd orientation;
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
    created->normalization = SULFUR_AUDIO_AMBISONICS_SN3D;
    created->orientation = sulfur_quatd_identity();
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

sulfur_status sulfur_audio_element_create_spatial_channels(sulfur_audio_sound *sound, sulfur_audio_element **element)
{
    const sulfur_status status = sulfur_audio_element_create_channel_based(sound, element);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*element)->spatial_channels = true;
        (*element)->follows_sound = true;
    }
    return status;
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

sulfur_status sulfur_audio_element_set_position_provider(sulfur_audio_element *element,
    sulfur_audio_object_position_function provider, void *user)
{
    if (element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_OBJECT_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    element->position_provider = provider;
    element->position_user = user;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_audio_object_position_function sulfur_audio_element_position_provider(const sulfur_audio_element *element,
                                                                       void **user)
{
    *user = element->position_user;
    return element->position_provider;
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
    if (element->kind != SULFUR_AUDIO_ELEMENT_OBJECT_BASED && !element->spatial_channels) {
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

sulfur_status sulfur_audio_element_create_scene_based(sulfur_audio_sound *sound,
                                                      sulfur_audio_ambisonics_normalization normalization,
                                                      sulfur_audio_element **element)
{
    if (element != NULL) {
        *element = NULL;
    }
    if (sound == NULL || element == NULL ||
        (normalization != SULFUR_AUDIO_AMBISONICS_SN3D && normalization != SULFUR_AUDIO_AMBISONICS_N3D)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_format format;
    uint32_t order = 0U;
    sulfur_audio_sound_get_format(sound, &format);
    if (sulfur_audio_ambisonics_order_from_channels(format.channel_count, &order) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    sulfur_status status = create_element(SULFUR_AUDIO_ELEMENT_SCENE_BASED, sound, element);
    if (status == SULFUR_STATUS_SUCCESS) {
        (*element)->ambisonic_order = order;
        (*element)->normalization = normalization;
    }
    return status;
}

sulfur_status sulfur_audio_element_get_ambisonics(const sulfur_audio_element *element, uint32_t *order,
                                                  sulfur_audio_ambisonics_normalization *normalization)
{
    if (element == NULL || order == NULL || normalization == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_SCENE_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *order = element->ambisonic_order;
    *normalization = element->normalization;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_set_orientation(sulfur_audio_element *element, sulfur_quatd orientation)
{
    sulfur_quatd unit;
    if (element == NULL || !isfinite(orientation.x) || !isfinite(orientation.y) || !isfinite(orientation.z) ||
        !isfinite(orientation.w) || sulfur_quatd_normalize(orientation, &unit) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_SCENE_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    element->orientation = unit;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_audio_element_get_orientation(const sulfur_audio_element *element, sulfur_quatd *orientation)
{
    if (element == NULL || orientation == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (element->kind != SULFUR_AUDIO_ELEMENT_SCENE_BASED) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    *orientation = element->orientation;
    return SULFUR_STATUS_SUCCESS;
}
