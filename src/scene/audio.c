#include <sulfur/math/transform.h>
#include <sulfur/scene_audio.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct attached_emitter {
    sulfur_audio_element *element;
    uint32_t occurrence;
    sulfur_scene_audio_emitter emitter;
    sulfur_vec3d reflection_source, reflection_listener;
    uint64_t reflection_revision;
    bool reflection_valid;
} attached_emitter;

struct sulfur_scene_audio {
    const sulfur_scene_instance *instance;
    sulfur_audio_renderer *renderer;
    attached_emitter *emitters;
    size_t emitter_count;
    size_t emitter_capacity;
    double loudspeaker_meters;
    const sulfur_scene_acoustic_geometry *acoustics;
    sulfur_scene_acoustic_occlusion_description occlusion;
    bool reflections;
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

sulfur_status sulfur_scene_audio_emitter_spatial(const sulfur_scene_audio *bridge, uint32_t occurrence,
                                                 const sulfur_scene_audio_emitter *emitter,
                                                 sulfur_audio_sound_spatial *spatial, bool *visible)
{
    if (bridge == NULL || emitter == NULL || spatial == NULL || visible == NULL)
        return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_mat4d world;
    sulfur_status status = sulfur_scene_instance_get_world_f64(bridge->instance, occurrence, &world, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_scene_instance_get_visible(bridge->instance, occurrence, visible);
    }
    sulfur_vec3d location;
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_transform_point_f64(world, emitter->location, &location);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_vec3d facing = emitter->direction;
    sulfur_vec3d_normalize(emitter->direction, &facing);
    sulfur_vec3d stretched = sulfur_transform_direction_f64(world, facing);
    double stretch = sulfur_vec3d_length(stretched);
    sulfur_vec3d direction = facing;
    if (!isfinite(stretch) || sulfur_vec3d_normalize(stretched, &direction) != SULFUR_STATUS_SUCCESS) {
        stretch = 0.0;
    }
    *spatial = (sulfur_audio_sound_spatial){
        .position = {location.x, location.y, location.z},
        .direction = {direction.x, direction.y, direction.z},
        .min_front = emitter->min_front * stretch,
        .min_back = emitter->min_back * stretch,
        .max_front = emitter->max_front * stretch,
        .max_back = emitter->max_back * stretch,
        .spatialize = emitter->spatialize,
        .profile = emitter->profile,
    };
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status reflect_emitter(const sulfur_scene_audio *bridge,attached_emitter *attached,
    sulfur_vec3d location,const sulfur_audio_listener *listener)
{
    if (!bridge->reflections || bridge->acoustics == NULL || !attached->emitter.spatialize) {
        attached->reflection_valid = false;
        return sulfur_audio_renderer_set_element_reflection(bridge->renderer,attached->element,0,0);
    }
    const uint64_t revision = sulfur_scene_instance_revision(bridge->instance);
    if (attached->reflection_valid && attached->reflection_revision == revision &&
        sulfur_vec3d_distance(attached->reflection_source,location) < 1e-9 &&
        sulfur_vec3d_distance(attached->reflection_listener,listener->position) < 1e-9) return SULFUR_STATUS_SUCCESS;
    enum { bins = 32 };
    sulfur_scene_acoustic_ray_description rays = sulfur_scene_acoustic_ray_description_default();
    rays.ray_count = 96;
    rays.max_order = 1;
    rays.bin_count = bins;
    rays.bin_seconds = SULFUR_AUDIO_MAX_REFLECTION_DELAY_SECONDS/bins;
    float energy[bins*SULFUR_AUDIO_ACOUSTIC_BANDS];
    sulfur_status status = sulfur_scene_acoustic_geometry_trace_reflections(bridge->acoustics,location,listener->position,
        &rays,energy);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    float strongest = 0.f;
    double delay = 0;
    for (size_t bin = 0; bin < bins; ++bin) {
        float average = 0.f;
        for (size_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band)
            average += energy[bin*SULFUR_AUDIO_ACOUSTIC_BANDS+band];
        average /= SULFUR_AUDIO_ACOUSTIC_BANDS;
        if (average > strongest) {
            strongest = average;
            delay = (bin+0.5)*rays.bin_seconds;
        }
    }
    status = sulfur_audio_renderer_set_element_reflection(bridge->renderer,attached->element,delay,sqrtf(strongest));
    if (status == SULFUR_STATUS_SUCCESS) {
        attached->reflection_source = location;
        attached->reflection_listener = listener->position;
        attached->reflection_revision = revision;
        attached->reflection_valid = true;
    }
    return status;
}

static sulfur_status place_emitter(const sulfur_scene_audio *bridge, attached_emitter *attached,
                                   const sulfur_audio_listener *listener)
{
    sulfur_audio_sound_spatial spatial;
    bool visible;
    sulfur_status status = sulfur_scene_audio_emitter_spatial(bridge, attached->occurrence, &attached->emitter,
                                                               &spatial, &visible);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    sulfur_audio_sound *sound = NULL;
    sulfur_audio_element_get_sound(attached->element, &sound);
    status = sulfur_audio_sound_set_spatial(sound, &spatial);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_element_set_gain(attached->element, visible ? attached->emitter.gain : 0.0f);
    }
    const sulfur_vec3d position = {spatial.position[0],spatial.position[1],spatial.position[2]};
    if (status == SULFUR_STATUS_SUCCESS) {
        status = shape_emitter(bridge, attached, position, listener);
    }
    if (status == SULFUR_STATUS_SUCCESS && (bridge->reflections || attached->reflection_valid))
        status = reflect_emitter(bridge,attached,position,listener);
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
                                               const sulfur_scene_acoustic_occlusion_description *desc)
{
    if (bridge == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (bridge->acoustics != geometry)
        for (size_t index = 0; index < bridge->emitter_count; ++index)
            bridge->emitters[index].reflection_valid = false;
    bridge->acoustics = geometry;
    bridge->occlusion = desc != NULL ? *desc : sulfur_scene_acoustic_occlusion_description_default();
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_audio_set_reflections(sulfur_scene_audio *bridge,bool enabled)
{
    if (bridge == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (bridge->reflections && !enabled) {
        for (size_t index = 0; index < bridge->emitter_count; ++index) {
            attached_emitter *attached = &bridge->emitters[index];
            attached->reflection_valid = false;
            (void)sulfur_audio_renderer_set_element_reflection(bridge->renderer,attached->element,0,0);
        }
    }
    bridge->reflections = enabled;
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
    double unit_meters = 1.0;
    (void)sulfur_scene_instance_get_axes(bridge->instance, NULL, &unit_meters);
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

sulfur_status sulfur_scene_audio_occurrence_listener(const sulfur_scene_audio *bridge, uint32_t occurrence,
    sulfur_audio_listener *listener)
{
    if (bridge == NULL || listener == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mat4d world;
    sulfur_scene_camera_pose pose;
    sulfur_status status = sulfur_scene_instance_get_world_f64(bridge->instance, occurrence, &world, NULL);
    if (status == SULFUR_STATUS_SUCCESS) {
        pose.origin = (sulfur_vec3d){world.m[3], world.m[7], world.m[11]};
        status = sulfur_scene_instance_get_world_rotation(bridge->instance, occurrence, &pose.orientation);
    }
    return status == SULFUR_STATUS_SUCCESS ? sulfur_scene_audio_listener(bridge, &pose, listener) : status;
}
