#include <sulfur/math/transform.h>
#include <sulfur/scene_audio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct attached_emitter {
    sulfur_audio_element *element;
    uint32_t occurrence;
    sulfur_scene_audio_emitter emitter;
} attached_emitter;

struct sulfur_scene_audio {
    const sulfur_scene_instance *instance;
    sulfur_audio_renderer *renderer;
    attached_emitter *emitters;
    size_t emitter_count;
    size_t emitter_capacity;
    double loudspeaker_meters;
    const sulfur_scene_acoustic_geometry *acoustics;
    sulfur_scene_acoustic_occlusion_desc occlusion;
    const sulfur_scene_acoustic_zones *zones;
};

sulfur_scene_audio_emitter sulfur_scene_audio_emitter_default(void)
{
    return (sulfur_scene_audio_emitter){
        .direction = {0.0, 0.0, 1.0},
        .min_front = 1.0,
        .min_back = 1.0,
        .max_front = 10.0,
        .max_back = 10.0,
        .gain = 1.0f,
        .spatialize = true,
    };
}

static bool finite_vector(sulfur_vec3d vector)
{
    return isfinite(vector.x) && isfinite(vector.y) && isfinite(vector.z);
}

static bool emitter_valid(const sulfur_scene_audio_emitter *emitter)
{
    return emitter != NULL && finite_vector(emitter->location) && finite_vector(emitter->direction) &&
           sulfur_vec3d_length_sq(emitter->direction) > 0.0 && isfinite(emitter->min_front) &&
           isfinite(emitter->min_back) && isfinite(emitter->max_front) && isfinite(emitter->max_back) &&
           emitter->min_front >= 0.0 && emitter->min_back >= 0.0 && emitter->max_front >= emitter->min_front &&
           emitter->max_back >= emitter->min_back && isfinite(emitter->gain) && emitter->gain >= 0.0f &&
           sulfur_audio_spatial_profile_valid(&emitter->profile);
}

sulfur_status sulfur_scene_audio_create(const sulfur_scene_instance *instance, sulfur_audio_renderer *renderer,
                                        size_t emitter_capacity, sulfur_scene_audio **bridge)
{
    if (bridge != NULL) {
        *bridge = NULL;
    }
    if (instance == NULL || renderer == NULL || emitter_capacity == 0U || bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (emitter_capacity > SIZE_MAX / sizeof(attached_emitter)) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_scene_audio *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->emitters = calloc(emitter_capacity, sizeof(*created->emitters));
    if (created->emitters == NULL) {
        free(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->instance = instance;
    created->renderer = renderer;
    created->emitter_capacity = emitter_capacity;
    created->loudspeaker_meters = 1.0;
    *bridge = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_audio_destroy(sulfur_scene_audio *bridge)
{
    if (bridge == NULL) {
        return;
    }
    for (size_t index = 0U; index < bridge->emitter_count; index++) {
        sulfur_audio_renderer_remove(bridge->renderer, bridge->emitters[index].element);
    }
    free(bridge->emitters);
    free(bridge);
}

static attached_emitter *find_emitter(sulfur_scene_audio *bridge, const sulfur_audio_element *element)
{
    for (size_t index = 0U; index < bridge->emitter_count; index++) {
        if (bridge->emitters[index].element == element) {
            return &bridge->emitters[index];
        }
    }
    return NULL;
}

sulfur_status sulfur_scene_audio_attach(sulfur_scene_audio *bridge, uint32_t occurrence, sulfur_audio_element *element,
                                        const sulfur_scene_audio_emitter *emitter)
{
    if (bridge == NULL || element == NULL || !emitter_valid(emitter) || find_emitter(bridge, element) != NULL ||
        !sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(bridge->instance), occurrence)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bridge->emitter_count == bridge->emitter_capacity) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_status status = sulfur_audio_element_set_follows_sound(element, true);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_renderer_add(bridge->renderer, element);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    bridge->emitters[bridge->emitter_count++] =
        (attached_emitter){.element = element, .occurrence = occurrence, .emitter = *emitter};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_detach(sulfur_scene_audio *bridge, sulfur_audio_element *element)
{
    if (bridge == NULL || element == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    attached_emitter *attached = find_emitter(bridge, element);
    if (attached == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_renderer_remove(bridge->renderer, element);
    size_t index = (size_t)(attached - bridge->emitters);
    memmove(attached, attached + 1, (bridge->emitter_count - index - 1U) * sizeof(*attached));
    bridge->emitter_count--;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_set_emitter(sulfur_scene_audio *bridge, sulfur_audio_element *element,
                                             const sulfur_scene_audio_emitter *emitter)
{
    if (bridge == NULL || element == NULL || !emitter_valid(emitter)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    attached_emitter *attached = find_emitter(bridge, element);
    if (attached == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    attached->emitter = *emitter;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_emitter_count(const sulfur_scene_audio *bridge, size_t *count)
{
    if (bridge == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = bridge->emitter_count;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status shape_emitter(const sulfur_scene_audio *bridge, const attached_emitter *attached,
                                   sulfur_vec3d location, const sulfur_audio_listener *listener)
{
    sulfur_scene_acoustic_occlusion occlusion = {.gains = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f}};
    if (bridge->acoustics != NULL && listener != NULL) {
        sulfur_status status = sulfur_scene_acoustic_geometry_occlusion(bridge->acoustics, location,
                                                                        listener->position, &bridge->occlusion,
                                                                        &occlusion);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (bridge->zones != NULL && listener != NULL) {
        float crossing[SULFUR_AUDIO_ACOUSTIC_BANDS];
        sulfur_status status =
            sulfur_scene_acoustic_zones_transmission(bridge->zones, location, listener->position, crossing);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            occlusion.gains[band] *= crossing[band];
        }
    }
    return sulfur_audio_renderer_set_element_bands(bridge->renderer, attached->element, occlusion.gains);
}

static sulfur_status place_emitter(const sulfur_scene_audio *bridge, const attached_emitter *attached,
                                   const sulfur_audio_listener *listener)
{
    sulfur_mat4d world;
    bool visible = false;
    sulfur_status status = sulfur_scene_instance_get_world_f64(bridge->instance, attached->occurrence, &world, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_get_visible(bridge->instance, attached->occurrence, &visible);
    }
    sulfur_vec3d location;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_point_f64(world, attached->emitter.location, &location);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_scene_audio_emitter *emitter = &attached->emitter;
    sulfur_vec3d facing = emitter->direction;
    sulfur_vec3d_normalize(emitter->direction, &facing);
    sulfur_vec3d stretched = sulfur_transform_direction_f64(world, facing);
    double stretch = sulfur_vec3d_length(stretched);
    sulfur_vec3d direction = facing;
    if (!isfinite(stretch) || sulfur_vec3d_normalize(stretched, &direction) != SULFUR_STATUS_SUCCESS) {
        stretch = 0.0;
    }
    sulfur_audio_sound_spatial spatial = {
        .position = {location.x, location.y, location.z},
        .direction = {direction.x, direction.y, direction.z},
        .min_front = emitter->min_front * stretch,
        .min_back = emitter->min_back * stretch,
        .max_front = emitter->max_front * stretch,
        .max_back = emitter->max_back * stretch,
        .spatialize = emitter->spatialize,
        .profile = emitter->profile,
    };
    sulfur_audio_sound *sound = NULL;
    sulfur_audio_element_get_sound(attached->element, &sound);
    status = sulfur_audio_sound_set_spatial(sound, &spatial);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_element_set_gain(attached->element, visible ? emitter->gain : 0.0f);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = shape_emitter(bridge, attached, location, listener);
    }
    return status;
}

sulfur_status sulfur_scene_audio_update(sulfur_scene_audio *bridge, const sulfur_audio_listener *listener)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_audio_renderer_set_listener(bridge->renderer, listener);
    for (size_t index = 0U; index < bridge->emitter_count && status == SULFUR_STATUS_SUCCESS; index++) {
        status = place_emitter(bridge, &bridge->emitters[index], listener);
    }
    return status;
}

sulfur_status sulfur_scene_audio_set_acoustics(sulfur_scene_audio *bridge,
                                               const sulfur_scene_acoustic_geometry *geometry,
                                               const sulfur_scene_acoustic_occlusion_desc *desc)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bridge->acoustics = geometry;
    bridge->occlusion = desc != NULL ? *desc : sulfur_scene_acoustic_occlusion_desc_default();
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_set_zones(sulfur_scene_audio *bridge, const sulfur_scene_acoustic_zones *zones)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bridge->zones = zones;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_set_loudspeaker_distance(sulfur_scene_audio *bridge, double meters)
{
    if (bridge == NULL || !isfinite(meters) || meters <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bridge->loudspeaker_meters = meters;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_listener(const sulfur_scene_audio *bridge, const sulfur_scene_camera_pose *pose,
                                          sulfur_audio_listener *listener)
{
    if (bridge == NULL || pose == NULL || listener == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(bridge->instance);
    double unit_meters = asset != NULL && isfinite(asset->unit_meters) && asset->unit_meters > 0.0 ? asset->unit_meters
                                                                                                    : 1.0;
    sulfur_audio_listener located = {
        .position = pose->origin,
        .orientation = pose->orientation,
        .loudspeaker_distance = bridge->loudspeaker_meters / unit_meters,
    };
    sulfur_status status = sulfur_audio_listener_validate(&located);
    if (status == SULFUR_STATUS_SUCCESS) {
        *listener = located;
    }
    return status;
}
