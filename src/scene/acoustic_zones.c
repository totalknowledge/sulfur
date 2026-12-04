#include <sulfur/math/transform.h>
#include <sulfur/scene_acoustics.h>

#include <math.h>
#include <stdlib.h>

typedef struct zone_slot {
    sulfur_scene_acoustic_zone zone;
    bool used;
} zone_slot;

struct sulfur_scene_acoustic_zones {
    const sulfur_scene_instance *instance;
    zone_slot *slots;
    uint32_t *order;
    uint32_t capacity;
    uint32_t ranked;
};

sulfur_scene_acoustic_zone sulfur_scene_acoustic_zone_default(void)
{
    sulfur_scene_acoustic_zone zone = {.occurrence = UINT32_MAX,
                                       .shape = {.type = SULFUR_SDF_BOX, .p1 = {1.0, 1.0, 1.0}},
                                       .fade = 1.0,
                                       .reverb = sulfur_audio_reverb_desc_default()};
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        zone.transmission[band] = 1.0f;
    }
    return zone;
}

static bool valid_zone(const sulfur_scene_acoustic_zones *zones, const sulfur_scene_acoustic_zone *zone)
{
    if (zone == NULL || !isfinite(zone->fade) || zone->fade < 0.0 ||
        isnan(sulfur_sdf_eval_point_f64((sulfur_vec3d){0.0, 0.0, 0.0}, &zone->shape, 1U)) ||
        (zone->occurrence != UINT32_MAX &&
         !sulfur_scene_occurrence_exists(sulfur_scene_instance_get_asset(zones->instance), zone->occurrence))) {
        return false;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        if (!isfinite(zone->transmission[band]) || zone->transmission[band] < 0.0f ||
            zone->transmission[band] > 1.0f) {
            return false;
        }
    }
    sulfur_audio_reverb_desc ignored;
    return sulfur_audio_reverb_desc_from_room(zone->reverb.decay_seconds, 1.0, &ignored) == SULFUR_STATUS_SUCCESS &&
           isfinite(zone->reverb.pre_delay_seconds) && zone->reverb.pre_delay_seconds >= 0.0 &&
           isfinite(zone->reverb.wet) && zone->reverb.wet >= 0.0f && isfinite(zone->reverb.dry) &&
           zone->reverb.dry >= 0.0f;
}

sulfur_status sulfur_scene_acoustic_zones_create(const sulfur_scene_instance *instance, uint32_t capacity,
                                                 sulfur_scene_acoustic_zones **zones)
{
    if (zones != NULL) {
        *zones = NULL;
    }
    if (instance == NULL || capacity == 0U || zones == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_acoustic_zones *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->slots = calloc(capacity, sizeof(*created->slots));
    created->order = calloc(capacity, sizeof(*created->order));
    if (created->slots == NULL || created->order == NULL) {
        sulfur_scene_acoustic_zones_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->instance = instance;
    created->capacity = capacity;
    *zones = created;
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_scene_acoustic_zones_destroy(sulfur_scene_acoustic_zones *zones)
{
    if (zones == NULL) {
        return;
    }
    free(zones->order);
    free(zones->slots);
    free(zones);
}

static bool outranks(const zone_slot *slots, uint32_t first, uint32_t second)
{
    return slots[first].zone.priority > slots[second].zone.priority ||
           (slots[first].zone.priority == slots[second].zone.priority && first < second);
}

static void rank_zones(sulfur_scene_acoustic_zones *zones)
{
    zones->ranked = 0U;
    for (uint32_t index = 0U; index < zones->capacity; index++) {
        if (!zones->slots[index].used) {
            continue;
        }
        uint32_t position = zones->ranked++;
        while (position > 0U && outranks(zones->slots, index, zones->order[position - 1U])) {
            zones->order[position] = zones->order[position - 1U];
            position--;
        }
        zones->order[position] = index;
    }
}

sulfur_status sulfur_scene_acoustic_zones_add(sulfur_scene_acoustic_zones *zones,
                                              const sulfur_scene_acoustic_zone *zone, uint32_t *index)
{
    if (zones == NULL || index == NULL || !valid_zone(zones, zone)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t slot = 0U; slot < zones->capacity; slot++) {
        if (!zones->slots[slot].used) {
            zones->slots[slot] = (zone_slot){.zone = *zone, .used = true};
            rank_zones(zones);
            *index = slot;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_RESOURCE_BUSY;
}

static zone_slot *used_slot(const sulfur_scene_acoustic_zones *zones, uint32_t index)
{
    return zones != NULL && index < zones->capacity && zones->slots[index].used ? &zones->slots[index] : NULL;
}

sulfur_status sulfur_scene_acoustic_zones_set(sulfur_scene_acoustic_zones *zones, uint32_t index,
                                              const sulfur_scene_acoustic_zone *zone)
{
    zone_slot *slot = used_slot(zones, index);
    if (slot == NULL || !valid_zone(zones, zone)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slot->zone = *zone;
    rank_zones(zones);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_zones_get(const sulfur_scene_acoustic_zones *zones, uint32_t index,
                                              sulfur_scene_acoustic_zone *zone)
{
    const zone_slot *slot = used_slot(zones, index);
    if (slot == NULL || zone == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *zone = slot->zone;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_zones_remove(sulfur_scene_acoustic_zones *zones, uint32_t index)
{
    zone_slot *slot = used_slot(zones, index);
    if (slot == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    slot->used = false;
    rank_zones(zones);
    return SULFUR_STATUS_SUCCESS;
}

static double meters_per_unit(const sulfur_scene_acoustic_zones *zones)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(zones->instance);
    return asset != NULL && isfinite(asset->unit_meters) && asset->unit_meters > 0.0 ? asset->unit_meters : 1.0;
}

static float zone_presence(const sulfur_scene_acoustic_zones *zones, const sulfur_scene_acoustic_zone *zone,
                           sulfur_vec3d point)
{
    sulfur_mat4d world = sulfur_mat4d_identity();
    bool visible = true;
    if (zone->occurrence != UINT32_MAX &&
        (sulfur_scene_instance_get_visible(zones->instance, zone->occurrence, &visible) != SULFUR_STATUS_SUCCESS ||
         !visible ||
         sulfur_scene_instance_get_world_f64(zones->instance, zone->occurrence, &world, NULL) !=
             SULFUR_STATUS_SUCCESS)) {
        return 0.0f;
    }
    sulfur_mat4d inverse;
    sulfur_vec3d local;
    if (sulfur_transform_inverse_f64(world, &inverse) != SULFUR_STATUS_SUCCESS ||
        sulfur_transform_point_f64(inverse, point, &local) != SULFUR_STATUS_SUCCESS) {
        return 0.0f;
    }
    double scale = cbrt(fabs(sulfur_mat4d_determinant(world))) * meters_per_unit(zones);
    double depth = -sulfur_sdf_eval_point_f64(local, &zone->shape, 1U) * scale;
    if (zone->fade == 0.0) {
        return depth >= 0.0 ? 1.0f : 0.0f;
    }
    return (float)fmin(fmax(depth / zone->fade, 0.0), 1.0);
}

sulfur_status sulfur_scene_acoustic_zones_weights(const sulfur_scene_acoustic_zones *zones, sulfur_vec3d point,
                                                  float *weights, uint32_t weight_count, float *outside)
{
    if (zones == NULL || (weights == NULL && weight_count > 0U) || outside == NULL || !isfinite(point.x) ||
        !isfinite(point.y) || !isfinite(point.z)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (weight_count < zones->capacity) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (uint32_t index = 0U; index < zones->capacity; index++) {
        weights[index] = 0.0f;
    }
    float remaining = 1.0f;
    for (uint32_t rank = 0U; rank < zones->ranked; rank++) {
        uint32_t index = zones->order[rank];
        weights[index] = remaining * zone_presence(zones, &zones->slots[index].zone, point);
        remaining -= weights[index];
    }
    *outside = remaining;
    return SULFUR_STATUS_SUCCESS;
}

static void blend_reverb(sulfur_audio_reverb_desc *sum, const sulfur_audio_reverb_desc *part, float weight)
{
    if (weight <= 0.0f) {
        return;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        sum->decay_seconds[band] += weight * part->decay_seconds[band];
    }
    sum->pre_delay_seconds += weight * part->pre_delay_seconds;
    sum->wet += weight * part->wet;
    sum->dry += weight * part->dry;
}

sulfur_status sulfur_scene_acoustic_zones_reverb(const sulfur_scene_acoustic_zones *zones, sulfur_vec3d point,
                                                 const sulfur_audio_reverb_desc *outside,
                                                 sulfur_audio_reverb_desc *desc)
{
    if (zones == NULL || outside == NULL || desc == NULL || !isfinite(point.x) || !isfinite(point.y) ||
        !isfinite(point.z)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_audio_reverb_desc blended = {.size = outside->size};
    float remaining = 1.0f;
    for (uint32_t rank = 0U; rank < zones->ranked; rank++) {
        const sulfur_scene_acoustic_zone *zone = &zones->slots[zones->order[rank]].zone;
        float weight = remaining * zone_presence(zones, zone, point);
        blend_reverb(&blended, &zone->reverb, weight);
        remaining -= weight;
    }
    blend_reverb(&blended, outside, remaining);
    *desc = blended;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_zones_transmission(const sulfur_scene_acoustic_zones *zones, sulfur_vec3d source,
                                                       sulfur_vec3d listener,
                                                       float gains[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    if (zones == NULL || gains == NULL || !isfinite(source.x) || !isfinite(source.y) || !isfinite(source.z) ||
        !isfinite(listener.x) || !isfinite(listener.y) || !isfinite(listener.z)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        gains[band] = 1.0f;
    }
    for (uint32_t rank = 0U; rank < zones->ranked; rank++) {
        const sulfur_scene_acoustic_zone *zone = &zones->slots[zones->order[rank]].zone;
        float crossing = fabsf(zone_presence(zones, zone, source) - zone_presence(zones, zone, listener));
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            gains[band] *= 1.0f - crossing * (1.0f - zone->transmission[band]);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_zones_estimate(sulfur_scene_acoustic_zones *zones, uint32_t index,
                                                   const sulfur_scene_acoustic_geometry *geometry,
                                                   sulfur_audio_reverberation_formula formula)
{
    zone_slot *slot = used_slot(zones, index);
    if (slot == NULL || geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(zones->instance);
    size_t capacity = (size_t)asset->material_count + 1U;
    sulfur_audio_acoustic_surface *surfaces = calloc(capacity, sizeof(*surfaces));
    if (surfaces == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_scene_acoustic_room room;
    double seconds[SULFUR_AUDIO_ACOUSTIC_BANDS];
    sulfur_audio_reverb_desc estimated;
    sulfur_status status = sulfur_scene_acoustic_geometry_room_within(geometry, slot->zone.occurrence,
                                                                      &slot->zone.shape, surfaces, capacity, &room);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_acoustic_reverberation_time(surfaces, room.surface_count, room.volume, formula, seconds);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_audio_reverb_desc_from_room(seconds, room.volume, &estimated);
    }
    free(surfaces);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        slot->zone.reverb.decay_seconds[band] = estimated.decay_seconds[band];
    }
    slot->zone.reverb.pre_delay_seconds = estimated.pre_delay_seconds;
    slot->zone.reverb.size = estimated.size;
    return SULFUR_STATUS_SUCCESS;
}
