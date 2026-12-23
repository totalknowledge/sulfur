#include <sulfur/animation.h>
#include <sulfur/math/arithmetic.h>
#include <sulfur/math/transform.h>
#include <sulfur/scheduler_native.h>
#include "src/scene/scene_internal.h"

#include <float.h>
#include <math.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

const double *sulfur_animation_frame_values(sulfur_animation_frames frames,uint32_t frame)
{
    if (frames.values == NULL || frames.channel_count == 0 || frame >= frames.frame_count ||
        frames.frame_count > (SIZE_MAX/sizeof(*frames.values))/frames.channel_count) return NULL;
    return frames.values+(size_t)frame*frames.channel_count;
}

uint32_t sulfur_animation_frame_advance(uint32_t frame,uint32_t first,uint32_t last,
    int32_t increment,bool wrap,bool *crossed)
{
    const uint32_t low = first < last ? first : last, high = first < last ? last : first;
    const int64_t size = (int64_t)high-low+1;
    const int64_t next = (int64_t)frame-low+increment;
    const bool boundary = next < 0 || next >= size;
    if (crossed != NULL) *crossed = boundary;
    if (boundary && !wrap) return next < 0 ? low : high;
    return low+(uint32_t)((next%size+size)%size);
}

sulfur_status sulfur_animation_validate_transform_frames(sulfur_animation_frames frames, uint32_t first_channel,
    const uint8_t *components, size_t count, double maximum_magnitude, bool require_positive_scale)
{
    if (first_channel > frames.channel_count || count > frames.channel_count - first_channel ||
        (count != 0 && components == NULL) ||
        (frames.frame_count != 0 && sulfur_animation_frame_values(frames, 0) == NULL) ||
        !(isfinite(maximum_magnitude) && maximum_magnitude > 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t channel = 0; channel < count; ++channel) {
        if (components[channel] > SULFUR_ANIMATION_SCALE_Z) return SULFUR_STATUS_INVALID_ARGUMENT;
        for (uint32_t frame = 0; frame < frames.frame_count; ++frame) {
            const double value = frames.values[(size_t)frame * frames.channel_count + first_channel + channel];
            if (!isfinite(value) || fabs(value) > maximum_magnitude ||
                (require_positive_scale && components[channel] >= SULFUR_ANIMATION_SCALE_X && value <= 0)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_frame_transform(sulfur_animation_frames frames, uint32_t frame,
    uint32_t first_channel, const uint8_t *components, size_t count, const bool *enabled, size_t enabled_count,
    double angle_turn, sulfur_quatd rotation_baseline, sulfur_spatial_transform *transform, bool *changed)
{
    const double *values = sulfur_animation_frame_values(frames, frame);
    if (values == NULL || transform == NULL || changed == NULL || !(angle_turn > 0 && isfinite(angle_turn)) ||
        (components == NULL && count != 0) ||
        (enabled == NULL && enabled_count != 0) || first_channel > frames.channel_count ||
        count > frames.channel_count - first_channel || enabled_count > frames.channel_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    static const sulfur_vec3d axes[] = {{1,0,0},{0,1,0},{0,0,1}};
    double translation[] = {transform->translation.x, transform->translation.y, transform->translation.z};
    double scale[] = {transform->scale.x, transform->scale.y, transform->scale.z};
    sulfur_quatd rotation = sulfur_quatd_identity();
    unsigned turned = 0;
    *changed = false;
    for (size_t c = 0; c < count; ++c) {
        const size_t channel = first_channel + c;
        if (channel < enabled_count && !enabled[channel]) {
            continue;
        }
        const unsigned field = components[c], axis = field % 3U;
        const double value = values[channel];
        if (field > SULFUR_ANIMATION_SCALE_Z || !isfinite(value)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (field < SULFUR_ANIMATION_ROTATE_X) {
            translation[axis] = value;
        } else if (field < SULFUR_ANIMATION_SCALE_X) {
            sulfur_quatd part;
            const double radians = remainder(value, angle_turn) * (2.0 * SULFUR_MATH_PI_F64 / angle_turn);
            const sulfur_status status = sulfur_quatd_from_axis_angle(axes[axis], radians, &part);
            if (status != SULFUR_STATUS_SUCCESS) {
                return status;
            }
            rotation = sulfur_quatd_multiply(rotation, part);
            ++turned;
        } else {
            scale[axis] = value;
        }
        *changed = true;
    }
    transform->translation = (sulfur_vec3d){translation[0],translation[1],translation[2]};
    transform->scale = (sulfur_vec3d){scale[0],scale[1],scale[2]};
    if (turned != 0) {
        transform->rotation = turned == 3 ? rotation : sulfur_quatd_multiply(rotation_baseline, rotation);
    }
    return SULFUR_STATUS_SUCCESS;
}

void sulfur_animation_frame_player_reschedule(sulfur_animation_frame_player *player, double time)
{
    if (player != NULL) {
        player->deadline = player->running && player->increment != 0 ?
            fmax(nextafter(time, INFINITY), time + player->duration) : INFINITY;
    }
}

bool sulfur_animation_frame_player_seek(sulfur_animation_frame_player *player, uint32_t frame, uint32_t frame_count)
{
    if (player == NULL || frame_count == 0) {
        return false;
    }
    player->selected_frame = frame < frame_count ? frame : frame_count - 1U;
    player->seek_pending = player->running && isfinite(player->deadline);
    if (!player->seek_pending) {
        player->frame = player->selected_frame;
    }
    return !player->seek_pending;
}

sulfur_animation_frame_event sulfur_animation_frame_player_step(sulfur_animation_frame_player *player,
    uint32_t frame_count, double time)
{
    if (player == NULL || frame_count == 0 || !isfinite(time) ||
        !(player->duration > 0 && isfinite(player->duration)) ||
        player->first >= frame_count || player->last >= frame_count || player->frame >= frame_count) {
        return SULFUR_ANIMATION_FRAME_IDLE;
    }
    if (!player->running) {
        player->running = true;
        player->started = time;
        player->elapsed = 0;
        sulfur_animation_frame_player_reschedule(player, time);
        return SULFUR_ANIMATION_FRAME_STARTED;
    }
    if (!(player->deadline <= time)) {
        return SULFUR_ANIMATION_FRAME_IDLE;
    }
    bool crossed = false;
    if (player->seek_pending) {
        player->frame = player->selected_frame < frame_count ? player->selected_frame : frame_count - 1U;
        player->seek_pending = false;
    } else {
        const int32_t step = player->first > player->last && player->increment != INT32_MIN ?
            -player->increment : player->increment;
        player->frame = sulfur_animation_frame_advance(player->frame, player->first, player->last, step, player->loop, &crossed);
    }
    player->deadline = crossed && !player->loop ? INFINITY :
        fmax(nextafter(time, INFINITY), player->deadline + player->duration);
    player->elapsed = time - player->started;
    return crossed && player->loop ? SULFUR_ANIMATION_FRAME_LOOPED : SULFUR_ANIMATION_FRAME_SAMPLED;
}

static uint32_t animation_upper_key(const void *keys, size_t stride, uint32_t count, double time)
{
    uint32_t left = 0, right = count;
    while (left < right) {
        const uint32_t middle = left + (right-left)/2;
        const double *key = (const double *)((const unsigned char *)keys + (size_t)middle*stride);
        if (time < *key) {
            right = middle;
        } else {
            left = middle + 1;
        }
    }
    return left;
}

sulfur_status sulfur_animation_validate_integer_sequence(const double *values, size_t count, bool keys)
{
    if (count != 0 && values == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (size_t i = 0; i < count; ++i) {
        if (!isfinite(values[i]) || (keys ? (i != 0 && values[i] < values[i-1]) :
            (values[i] < INT32_MIN || values[i] > INT32_MAX || trunc(values[i]) != values[i]))) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_animation_step_sequence(const double *keys, size_t count, sulfur_animation_sequence_action action,
    double time, size_t *index, bool *sampled)
{
    if (keys == NULL || count == 0 || index == NULL || *index >= count || sampled == NULL) return false;
    size_t selected = *index;
    switch (action) {
    case SULFUR_ANIMATION_SEQUENCE_SEEK: {
        if (!isfinite(time)) return false;
        size_t lo = 0, hi = count;
        while (lo < hi) {
            const size_t mid = lo + (hi-lo)/2;
            if (keys[mid] < time) lo = mid+1;
            else hi = mid;
        }
        selected = lo == 0 || (lo < count && keys[lo] == time) ? lo : lo-1;
        while (selected != 0 && keys[selected] == keys[selected-1]) --selected;
        if (*sampled && selected == *index) return false;
        break;
    }
    case SULFUR_ANIMATION_SEQUENCE_NEXT:
        selected = (selected+1) % count;
        break;
    case SULFUR_ANIMATION_SEQUENCE_PREVIOUS:
        selected = selected == 0 ? count-1 : selected-1;
        break;
    default:
        return false;
    }
    *index = selected;
    *sampled = true;
    return true;
}

static double animation_hermite_value(const double weights[4], double a, double b, double outgoing, double incoming)
{
    return weights[0]*a + weights[1]*b + weights[2]*outgoing + weights[3]*incoming;
}

sulfur_status sulfur_animation_track_sample(const sulfur_animation_track *track, double time, sulfur_vec4f *value)
{
    if (track == NULL || value == NULL || track->key_count == 0U || track->keys == NULL || !isfinite(time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t left = animation_upper_key(track->keys,sizeof(*track->keys),track->key_count,time);
    const sulfur_animation_key *a = &track->keys[left == 0U ? 0U : left - 1U];
    if (left == 0U || left == track->key_count || a->interpolation == SULFUR_ANIMATION_STEP || time == a->time) {
        *value = a->value;
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_animation_key *b = a + 1U;
    const double duration = b->time - a->time;
    if (!(duration > 0.0) || !isfinite(duration)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const double t = (time - a->time) / duration;
    if (track->target == SULFUR_ANIMATION_ROTATION && a->interpolation != SULFUR_ANIMATION_CUBIC) {
        const sulfur_quatf qa = {a->value.x, a->value.y, a->value.z, a->value.w};
        const sulfur_quatf qb = {b->value.x, b->value.y, b->value.z, b->value.w};
        sulfur_quatf rotation;
        const sulfur_status status = sulfur_quatf_slerp(qa, qb, (float)t, &rotation);
        if (status == SULFUR_STATUS_SUCCESS) *value = (sulfur_vec4f){rotation.x, rotation.y, rotation.z, rotation.w};
        return status;
    }
    if (a->interpolation == SULFUR_ANIMATION_CUBIC) {
        double weights[4];
        sulfur_math_hermite_weights_f64(t,weights);
        weights[2] *= duration;
        weights[3] *= duration;
        sulfur_quatd sample = {
            animation_hermite_value(weights, a->value.x, b->value.x, a->outgoing.x, b->incoming.x),
            animation_hermite_value(weights, a->value.y, b->value.y, a->outgoing.y, b->incoming.y),
            animation_hermite_value(weights, a->value.z, b->value.z, a->outgoing.z, b->incoming.z),
            animation_hermite_value(weights, a->value.w, b->value.w, a->outgoing.w, b->incoming.w),
        };
        if (track->target == SULFUR_ANIMATION_ROTATION) {
            const sulfur_status status = sulfur_quatd_normalize(sample, &sample);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (!(fabs(sample.x) <= FLT_MAX && fabs(sample.y) <= FLT_MAX &&
            fabs(sample.z) <= FLT_MAX && fabs(sample.w) <= FLT_MAX)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        *value = (sulfur_vec4f){(float)sample.x, (float)sample.y, (float)sample.z, (float)sample.w};
    } else {
        *value = (sulfur_vec4f){
            (float)sulfur_math_lerp_f64(a->value.x, b->value.x, t),
            (float)sulfur_math_lerp_f64(a->value.y, b->value.y, t),
            (float)sulfur_math_lerp_f64(a->value.z, b->value.z, t),
            (float)sulfur_math_lerp_f64(a->value.w, b->value.w, t),
        };
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool valid_magnification(float value)
{
    return isfinite(value) && value != 0.f && fabsf(value) <= FLT_MAX * .5f;
}

static_assert(SULFUR_ANIMATION_TEXTURE_DIFFUSE_TRANSMISSION_COLOR -
        SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH + 1 ==
    SULFUR_PBR_LAYER_MAP_COUNT, "PBR layer texture binding enum must match sulfur_pbr_layer_map");
static_assert(SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_BACK - SULFUR_ANIMATION_TEXTURE_REFLECTION_SPHERE + 1 ==
    SULFUR_MESH_REFLECTION_COUNT, "Reflection texture binding enum must match sulfur_mesh_reflection_type");

static sulfur_status apply_map_transform(sulfur_mesh_map *map, sulfur_animation_texture_property property,
    sulfur_vec4f value)
{
    switch (property) {
    case SULFUR_ANIMATION_TEXTURE_OFFSET:
        if (!isfinite(value.x) || !isfinite(value.y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        map->offset = (sulfur_vec2f){value.x, value.y};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_SCALE:
        if (!isfinite(value.x) || !isfinite(value.y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        map->scale = (sulfur_vec2f){value.x, value.y};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_ROTATION:
        if (!isfinite(value.x)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        map->rotation = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_CENTER:
        if (!isfinite(value.x) || !isfinite(value.y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        map->center = (sulfur_vec2f){value.x, value.y};
        return SULFUR_STATUS_SUCCESS;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static bool map_has_binding(const sulfur_mesh_map *map)
{
    return map->enabled || map->image != UINT32_MAX || map->path != NULL || map->texture != NULL;
}

static sulfur_status resolve_material_maps(sulfur_mesh_material *material, sulfur_animation_texture_binding binding,
    sulfur_mesh_map **primary, sulfur_mesh_map **secondary)
{
    *primary = NULL;
    *secondary = NULL;
    const bool pbr = material->shading == SULFUR_SHADING_PBR;
    switch (binding) {
    case SULFUR_ANIMATION_TEXTURE_DIFFUSE: *primary = &material->diffuse_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_OPACITY: *primary = &material->opacity_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_BUMP: *primary = &material->bump_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_AMBIENT: *primary = &material->ambient_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_SPECULAR: *primary = &material->specular_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_SHININESS: *primary = &material->shininess_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_EMISSIVE:
        if (pbr) {
            *primary = &material->pbr.emissive_map;
            if (map_has_binding(&material->emissive_map)) {
                *secondary = &material->emissive_map;
            }
        } else {
            *primary = &material->emissive_map;
        }
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_NORMAL:
        if (material->shading == SULFUR_SHADING_UNLIT) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (pbr) {
            *primary = &material->pbr.normal_map;
            if (map_has_binding(&material->normal_map)) {
                *secondary = &material->normal_map;
            }
        } else {
            *primary = &material->normal_map;
        }
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_DISPLACEMENT: *primary = &material->displacement_map; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_METALLIC:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        *primary = &material->pbr.metallic_map;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_ROUGHNESS:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        *primary = &material->pbr.roughness_map;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_OCCLUSION:
        if (material->shading == SULFUR_SHADING_UNLIT) return SULFUR_STATUS_INVALID_ARGUMENT;
        *primary = &material->pbr.occlusion_map;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH:
    case SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_COLOR:
    case SULFUR_ANIMATION_TEXTURE_CLEARCOAT:
    case SULFUR_ANIMATION_TEXTURE_CLEARCOAT_ROUGHNESS:
    case SULFUR_ANIMATION_TEXTURE_CLEARCOAT_NORMAL:
    case SULFUR_ANIMATION_TEXTURE_SHEEN_COLOR:
    case SULFUR_ANIMATION_TEXTURE_SHEEN_ROUGHNESS:
    case SULFUR_ANIMATION_TEXTURE_ANISOTROPY:
    case SULFUR_ANIMATION_TEXTURE_TRANSMISSION:
    case SULFUR_ANIMATION_TEXTURE_THICKNESS:
    case SULFUR_ANIMATION_TEXTURE_IRIDESCENCE:
    case SULFUR_ANIMATION_TEXTURE_IRIDESCENCE_THICKNESS:
    case SULFUR_ANIMATION_TEXTURE_DIFFUSE_TRANSMISSION:
    case SULFUR_ANIMATION_TEXTURE_DIFFUSE_TRANSMISSION_COLOR:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        *primary = &material->pbr.layer_maps[binding - SULFUR_ANIMATION_TEXTURE_PBR_SPECULAR_STRENGTH];
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_SPHERE:
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_RIGHT:
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_LEFT:
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_TOP:
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_BOTTOM:
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_FRONT:
    case SULFUR_ANIMATION_TEXTURE_REFLECTION_CUBE_BACK:
        *primary = &material->reflection_maps[binding - SULFUR_ANIMATION_TEXTURE_REFLECTION_SPHERE];
        return SULFUR_STATUS_SUCCESS;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_status load_target_material(const sulfur_scene_instance *instance, sulfur_animation_appearance_target target,
    uint32_t index, uint32_t section, sulfur_mesh_material *material)
{
    const sulfur_mesh_material *source = NULL;
    sulfur_status status;
    if (target == SULFUR_ANIMATION_SHARED_MATERIAL) {
        status = sulfur_scene_instance_get_shared_material(instance, index, &source);
    } else if (target == SULFUR_ANIMATION_OCCURRENCE_MATERIAL) {
        status = sulfur_scene_instance_resolve_material(instance, index, section, NULL, &source);
    } else {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (status != SULFUR_STATUS_SUCCESS || source == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *material = *source;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status store_target_material(sulfur_scene_instance *instance, sulfur_animation_appearance_target target,
    uint32_t index, uint32_t section, const sulfur_mesh_material *material)
{
    return target == SULFUR_ANIMATION_SHARED_MATERIAL ?
        sulfur_scene_instance_set_shared_material(instance, index, material) :
        sulfur_scene_instance_set_occurrence_material(instance, index, section, material);
}

static void enable_pbr_specular(sulfur_pbr_layers *layers)
{
    if (!layers->specular_enabled) {
        layers->specular_enabled = true;
        layers->specular_color = (sulfur_vec3f){1.f, 1.f, 1.f};
        layers->specular_strength = 1.f;
    }
}

static sulfur_status apply_camera_property(sulfur_scene_camera *camera,
    sulfur_animation_appearance_property property, sulfur_vec4f value)
{
    switch (property) {
    case SULFUR_ANIMATION_CAMERA_FOV:
        if (camera->orthographic) return SULFUR_STATUS_INVALID_ARGUMENT;
        camera->vertical_fov = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_ASPECT:
        if (camera->orthographic || !isfinite(value.x) || !(value.x > 0.f)) return SULFUR_STATUS_INVALID_ARGUMENT;
        camera->aspect = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_NEAR_PLANE:
        camera->near_plane = value.x;
        camera->automatic_near = false;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_FAR_PLANE:
        camera->far_plane = value.x;
        camera->automatic_far = false;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_CLIP_PLANES:
        camera->near_plane = value.x;
        camera->far_plane = value.y;
        camera->automatic_near = false;
        camera->automatic_far = false;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION:
        if (!camera->orthographic || !valid_magnification(value.x) || !valid_magnification(value.y)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        camera->orthographic_size = (sulfur_vec2f){2.f * fabsf(value.x), 2.f * fabsf(value.y)};
        camera->orthographic_flip_x = value.x < 0.f;
        camera->orthographic_flip_y = value.y < 0.f;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X:
        if (!camera->orthographic || !valid_magnification(value.x)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        camera->orthographic_size.x = 2.f * fabsf(value.x);
        camera->orthographic_flip_x = value.x < 0.f;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_Y:
        if (!camera->orthographic || !valid_magnification(value.x)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        camera->orthographic_size.y = 2.f * fabsf(value.x);
        camera->orthographic_flip_y = value.x < 0.f;
        return SULFUR_STATUS_SUCCESS;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_status apply_light_property(sulfur_scene_light *light,
    sulfur_animation_appearance_property property, sulfur_vec4f value)
{
    const bool punctual = light->type == SULFUR_LIGHT_POINT || light->type == SULFUR_LIGHT_SPOT;
    const bool positional = punctual || light->type == SULFUR_LIGHT_AREA;
    switch (property) {
    case SULFUR_ANIMATION_LIGHT_COLOR: light->color = (sulfur_vec3f){value.x, value.y, value.z}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_INTENSITY: light->intensity = value.x; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_CONES:
        if (light->type != SULFUR_LIGHT_SPOT) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->inner_cone = value.x;
        light->outer_cone = value.y;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_INNER_CONE:
        if (light->type != SULFUR_LIGHT_SPOT) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->inner_cone = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_OUTER_CONE:
        if (light->type != SULFUR_LIGHT_SPOT) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->outer_cone = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_ENABLED: light->enabled = value.x >= .5f; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_RANGE:
        if (!positional) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->range = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_ATTENUATION:
        if (!punctual || light->profile.attenuation != SULFUR_LIGHT_POLYNOMIAL) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->profile.coefficients = (sulfur_vec3f){value.x, value.y, value.z};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_DISTANCE_SCALE:
        if (!punctual) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->profile.distance_scale = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_LIGHT_MINIMUM_DISTANCE:
        if (!positional) return SULFUR_STATUS_INVALID_ARGUMENT;
        light->minimum_distance = value.x;
        return SULFUR_STATUS_SUCCESS;
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

sulfur_status sulfur_animation_apply_material_value(sulfur_mesh_material *material,
    sulfur_animation_appearance_property property, sulfur_vec4f value)
{
    if (material == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool pbr = material->shading == SULFUR_SHADING_PBR;
    switch (property) {
    case SULFUR_ANIMATION_MATERIAL_COLOR:
        material->diffuse = (sulfur_vec3f){value.x, value.y, value.z};
        if (material->ambient_uses_diffuse && material->ambient_intensity_explicit) {
            material->ambient = sulfur_vec3f_scale(material->diffuse, material->ambient_intensity);
        }
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_OPACITY: material->opacity = value.x; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_BASE_COLOR:
        material->diffuse = (sulfur_vec3f){value.x, value.y, value.z};
        material->opacity = value.w;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR: material->emissive = (sulfur_vec3f){value.x, value.y, value.z}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_AMBIENT_INTENSITY:
        if (material->shading != SULFUR_SHADING_TRADITIONAL || !(value.x >= 0.f && value.x <= 1.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        material->ambient_intensity = value.x;
        material->ambient_intensity_explicit = true;
        if (material->ambient_uses_diffuse) {
            material->ambient = sulfur_vec3f_scale(material->diffuse, value.x);
        }
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_NORMALIZED_SHININESS:
        if (material->shading != SULFUR_SHADING_TRADITIONAL || !(value.x >= 0.f && value.x <= 1.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        material->normalized_shininess = value.x;
        material->normalized_shininess_explicit = true;
        material->shininess = 128.f * value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_METALLIC:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.metallic = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ROUGHNESS:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.roughness = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.emissive_intensity = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR:
        if (pbr) {
            enable_pbr_specular(&material->pbr.layers);
            material->pbr.layers.specular_color = (sulfur_vec3f){value.x, value.y, value.z};
        } else if (material->shading == SULFUR_SHADING_TRADITIONAL) {
            material->specular = (sulfur_vec3f){value.x, value.y, value.z};
        } else {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SPECULAR_STRENGTH:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        enable_pbr_specular(&material->pbr.layers);
        material->pbr.layers.specular_strength = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IOR: {
        if (!pbr || !isfinite(value.x) || (value.x != 0.f && value.x < 1.f)) return SULFUR_STATUS_INVALID_ARGUMENT;
        const double ior = value.x;
        const double ratio = ior == 0.0 ? 1.0 : (ior - 1.0) / (ior + 1.0);
        material->pbr.layers.optics.ior = value.x;
        material->pbr.specular_reflectance = (float)(ratio * ratio);
        return SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_ANIMATION_MATERIAL_CLEARCOAT:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.clearcoat = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_CLEARCOAT_ROUGHNESS:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.clearcoat_roughness = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_CLEARCOAT_NORMAL_STRENGTH:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.clearcoat_normal_strength = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SHEEN_COLOR:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.sheen_color = (sulfur_vec3f){value.x, value.y, value.z};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SHEEN_ROUGHNESS:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.sheen_roughness = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ANISOTROPY:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.anisotropy = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ANISOTROPY_ROTATION:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.anisotropy_rotation = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_TRANSMISSION:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.transmission = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_THICKNESS:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.thickness = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ATTENUATION_DISTANCE:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.attenuation_distance = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ATTENUATION_COLOR:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.attenuation_color = (sulfur_vec3f){value.x, value.y, value.z};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.iridescence = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_IOR:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.iridescence_ior = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MIN:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.iridescence_thickness_min_nm = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MAX:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.iridescence_thickness_max_nm = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_DISPERSION:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.layers.optics.dispersion = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH:
        if (material->shading == SULFUR_SHADING_UNLIT || !isfinite(value.x) || (!pbr && value.x < 0.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (pbr) {
            material->pbr.normal_strength = value.x;
            if (map_has_binding(&material->normal_map) || (material->normal_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U) {
                material->normal_map.strength = value.x;
                material->normal_map.options |= SULFUR_MESH_MAP_STRENGTH;
            }
        } else {
            material->normal_map.strength = value.x;
            material->normal_map.options |= SULFUR_MESH_MAP_STRENGTH;
        }
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH:
        if (material->shading == SULFUR_SHADING_UNLIT || !(value.x >= 0.f && value.x <= 1.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        material->pbr.occlusion_map.strength = value.x;
        material->pbr.occlusion_map.options |= SULFUR_MESH_MAP_STRENGTH | SULFUR_MESH_MAP_VALUE_RANGE;
        material->pbr.occlusion_map.value_base = 1.f - value.x;
        material->pbr.occlusion_map.value_gain = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_OCCLUSION:
        if (!pbr) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->pbr.occlusion = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ALPHA_CUTOFF:
        if (!isfinite(value.x) || value.x < 0.f) return SULFUR_STATUS_INVALID_ARGUMENT;
        material->alpha_cutoff = value.x;
        material->pbr.alpha_cutoff = value.x;
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_OFFSET:
        return apply_map_transform(&material->diffuse_map, SULFUR_ANIMATION_TEXTURE_OFFSET, value);
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_SCALE:
        return apply_map_transform(&material->diffuse_map, SULFUR_ANIMATION_TEXTURE_SCALE, value);
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_ROTATION:
        return apply_map_transform(&material->diffuse_map, SULFUR_ANIMATION_TEXTURE_ROTATION, value);
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_CENTER:
        return apply_map_transform(&material->diffuse_map, SULFUR_ANIMATION_TEXTURE_CENTER, value);
    default:
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_status apply_material_texture_property(sulfur_mesh_material *material,
    sulfur_animation_texture_binding binding, sulfur_animation_texture_property property, sulfur_vec4f value)
{
    sulfur_mesh_map *primary, *secondary;
    sulfur_status status = resolve_material_maps(material, binding, &primary, &secondary);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = apply_map_transform(primary, property, value);
    if (status == SULFUR_STATUS_SUCCESS && secondary != NULL) {
        status = apply_map_transform(secondary, property, value);
    }
    return status;
}

sulfur_status sulfur_animation_apply_texture_transform(sulfur_scene_instance *instance,
    sulfur_animation_appearance_target target, uint32_t index, uint32_t section,
    sulfur_animation_texture_binding binding, sulfur_animation_texture_property property,
    const sulfur_animation_track *track, double time)
{
    if (instance == NULL || track == NULL ||
        (track->target != SULFUR_ANIMATION_SCALAR && track->target != SULFUR_ANIMATION_TEXTURE_TRANSFORM)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec4f value;
    sulfur_status status = sulfur_animation_track_sample(track, time, &value);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_mesh_material material;
    status = load_target_material(instance, target, index, section, &material);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    status = apply_material_texture_property(&material, binding, property, value);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    return store_target_material(instance, target, index, section, &material);
}

sulfur_status sulfur_animation_apply_appearance(sulfur_scene_instance *instance,
    sulfur_animation_appearance_target target, uint32_t index, uint32_t section,
    sulfur_animation_appearance_property property, const sulfur_animation_track *track, double time)
{
    if (instance == NULL || track == NULL ||
        (track->target != SULFUR_ANIMATION_SCALAR && track->target != SULFUR_ANIMATION_APPEARANCE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec4f value;
    sulfur_status status = sulfur_animation_track_sample(track, time, &value);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (target == SULFUR_ANIMATION_SHARED_CAMERA || target == SULFUR_ANIMATION_OCCURRENCE_CAMERA) {
        const sulfur_scene_camera *source;
        status = target == SULFUR_ANIMATION_SHARED_CAMERA ? sulfur_scene_instance_get_camera(instance, index, &source) :
            sulfur_scene_instance_get_occurrence_camera(instance, index, &source);
        if (status != SULFUR_STATUS_SUCCESS || source == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_scene_camera camera = *source;
        status = apply_camera_property(&camera, property, value);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return target == SULFUR_ANIMATION_SHARED_CAMERA ? sulfur_scene_instance_set_camera(instance, index, &camera) :
            sulfur_scene_instance_set_occurrence_camera(instance, index, &camera);
    }
    if (target == SULFUR_ANIMATION_SHARED_LIGHT || target == SULFUR_ANIMATION_OCCURRENCE_LIGHT) {
        const sulfur_scene_light *source;
        status = target == SULFUR_ANIMATION_SHARED_LIGHT ? sulfur_scene_instance_get_light(instance, index, &source) :
            sulfur_scene_instance_get_occurrence_light_description(instance, index, &source);
        if (status != SULFUR_STATUS_SUCCESS || source == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        sulfur_scene_light light = *source;
        status = apply_light_property(&light, property, value);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return target == SULFUR_ANIMATION_SHARED_LIGHT ? sulfur_scene_instance_set_light(instance, index, &light) :
            sulfur_scene_instance_set_occurrence_light(instance, index, &light);
    }
    sulfur_mesh_material material;
    status = load_target_material(instance, target, index, section, &material);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    status = sulfur_animation_apply_material_value(&material, property, value);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    return store_target_material(instance, target, index, section, &material);
}

sulfur_status sulfur_animation_playback_advance(const sulfur_animation_clip *clip, double elapsed,
    sulfur_animation_playback *playback)
{
    if (clip == NULL || playback == NULL || !isfinite(elapsed) || !isfinite(playback->time) ||
        !isfinite(playback->speed) || !isfinite(clip->start) || !isfinite(clip->end) || clip->end < clip->start) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (playback->paused) return SULFUR_STATUS_SUCCESS;
    const double duration = clip->end - clip->start;
    double time = playback->time + elapsed * playback->speed - clip->start;
    if (!isfinite(time) || !isfinite(duration)) return SULFUR_STATUS_INVALID_RANGE;
    if (playback->loop && duration > 0.) {
        time = fmod(time, duration);
        if (time < 0.) time += duration;
    }
    playback->time = clip->start + fmax(0., fmin(duration, time));
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status bind_failure(sulfur_animation_binding_diagnostic *diagnostic, sulfur_animation_binding_issue issue,
    uint32_t node, const char *property, sulfur_status status)
{
    if (diagnostic != NULL) *diagnostic = (sulfur_animation_binding_diagnostic){issue,node,property};
    return status;
}

sulfur_status sulfur_animation_bind_with_diagnostic(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t count,
    sulfur_animation_binding_diagnostic *diagnostic)
{
    if (diagnostic != NULL) *diagnostic = (sulfur_animation_binding_diagnostic){0};
    if (source == NULL || target == NULL || clip == NULL || mapping == NULL || count != source->node_count ||
        source->nodes == NULL || target->nodes == NULL || (target->mesh_count != 0U && target->meshes == NULL) ||
        (clip->track_count != 0U && clip->tracks == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (!isfinite(source->unit_meters) || !isfinite(target->unit_meters) ||
        fabs(source->unit_meters - target->unit_meters) > 1e-7 ||
        (source->axes.right != SULFUR_SCENE_AXIS_UNKNOWN && target->axes.right != SULFUR_SCENE_AXIS_UNKNOWN &&
          (source->axes.right != target->axes.right || source->axes.up != target->axes.up ||
           source->axes.front != target->axes.front))) {
        return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_COORDINATES,UINT32_MAX,NULL,SULFUR_STATUS_UNSUPPORTED);
    }
    for (uint32_t i = 0U; i < count; ++i) mapping[i] = UINT32_MAX;
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target == SULFUR_ANIMATION_SCALAR) continue;
        if (track->target == SULFUR_ANIMATION_VISIBILITY && track->scope != SULFUR_ANIMATION_OCCURRENCE) continue;
        if (track->target == SULFUR_ANIMATION_APPEARANCE || track->target == SULFUR_ANIMATION_TEXTURE_TRANSFORM) {
            if (track->appearance_target != SULFUR_ANIMATION_OCCURRENCE_LIGHT &&
                track->appearance_target != SULFUR_ANIMATION_OCCURRENCE_MATERIAL &&
                track->appearance_target != SULFUR_ANIMATION_OCCURRENCE_CAMERA) continue;
            uint32_t node = track->index;
            while (node != UINT32_MAX) {
                if (!sulfur_scene_occurrence_exists(source, node)) return SULFUR_STATUS_INVALID_ARGUMENT;
                if (mapping[node] != UINT32_MAX) break;
                mapping[node] = UINT32_MAX - 1U;
                const uint32_t parent = source->nodes[node].parent;
                if (parent != UINT32_MAX && parent >= node) return SULFUR_STATUS_INVALID_ARGUMENT;
                node = parent;
            }
            continue;
        }
        if (track->scope != SULFUR_ANIMATION_OCCURRENCE) return SULFUR_STATUS_UNSUPPORTED;
        uint32_t node = track->index;
        while (node != UINT32_MAX) {
            if (!sulfur_scene_occurrence_exists(source, node)) return SULFUR_STATUS_INVALID_ARGUMENT;
            if (mapping[node] != UINT32_MAX) break;
            mapping[node] = UINT32_MAX - 1U;
            const uint32_t parent = source->nodes[node].parent;
            if (parent != UINT32_MAX && parent >= node) return SULFUR_STATUS_INVALID_ARGUMENT;
            node = parent;
        }
    }
    for (uint32_t i = 0U; i < count; ++i) {
        if (mapping[i] == UINT32_MAX) continue;
        const sulfur_scene_node *src = &source->nodes[i];
        const uint32_t parent = src->parent == UINT32_MAX ? UINT32_MAX : mapping[src->parent];
        uint32_t match = explicit_map != NULL ? explicit_map[i] : UINT32_MAX;
        if (match == UINT32_MAX) {
            for (uint32_t j = 0U; j < target->node_count; ++j) {
                const sulfur_scene_node *dst = &target->nodes[j];
                if (parent == dst->parent && src->name != NULL && dst->name != NULL && strcmp(src->name, dst->name) == 0) {
                    if (match != UINT32_MAX) return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_AMBIGUOUS_NODE,i,NULL,
                        SULFUR_STATUS_INVALID_ARGUMENT);
                    match = j;
                }
            }
        }
        if (!sulfur_scene_occurrence_exists(target, match)) return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_MISSING_NODE,i,NULL,
            SULFUR_STATUS_UNSUPPORTED);
        const sulfur_scene_node *dst = &target->nodes[match];
        if (parent != dst->parent || src->joint != dst->joint) {
            return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_HIERARCHY,i,NULL,SULFUR_STATUS_UNSUPPORTED);
        }
        if (!sulfur_mat4f_approx_equal(src->local,dst->local,1e-4f,1e-4f)) {
            return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_REST_POSE,i,NULL,SULFUR_STATUS_UNSUPPORTED);
        }
        mapping[i] = match;
    }
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target != SULFUR_ANIMATION_MORPH) continue;
        const uint32_t mesh = target->nodes[mapping[track->index]].mesh;
        if (mesh >= target->mesh_count || track->channel >= target->meshes[mesh].morph_count ||
            target->meshes[mesh].morphs == NULL || track->property == NULL ||
            target->meshes[mesh].morphs[track->channel].name == NULL ||
            strcmp(track->property, target->meshes[mesh].morphs[track->channel].name) != 0) {
            return bind_failure(diagnostic,SULFUR_ANIMATION_BINDING_PROPERTY,track->index,track->property,
                SULFUR_STATUS_UNSUPPORTED);
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_bind(const sulfur_scene_asset *source, const sulfur_animation_clip *clip,
    const sulfur_scene_asset *target, const uint32_t *explicit_map, uint32_t *mapping, uint32_t count)
{
    return sulfur_animation_bind_with_diagnostic(source,clip,target,explicit_map,mapping,count,NULL);
}

struct animation_pose {
    sulfur_scene_transform *transforms;
    uint8_t *animated;
    float *weights;
    bool *animated_weights;
};

struct animation_property_edit {
    sulfur_animation_target kind;
    sulfur_animation_appearance_target target;
    uint32_t index, section;
    sulfur_animation_appearance_property property;
    sulfur_animation_texture_binding binding;
    sulfur_animation_texture_property texture_property;
    sulfur_vec4f first, second;
    double weight;
    bool has_first, has_second, committed;
};

struct animation_workspace {
    sulfur_scene_transform *transforms;
    uint8_t *animated;
    float *morphs;
    bool *animated_weights;
    size_t *definition_morph_offsets;
    double *layer_weights;
    struct animation_property_edit *property_edits;
    size_t property_count, property_capacity;
    size_t targets, weights;
};

static void destroy_workspace(void *data)
{
    struct animation_workspace *workspace = data;
    free(workspace->property_edits);
    free(workspace->definition_morph_offsets);
    free(workspace->layer_weights);
    free(workspace->animated_weights);
    free(workspace->morphs);
    free(workspace->animated);
    free(workspace->transforms);
    free(workspace);
}

static sulfur_status create_workspace(sulfur_scene_instance *instance, struct animation_workspace **out)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    const size_t nodes = asset->node_count, definitions = sulfur_scene_definition_slots(asset);
    if (definitions > SIZE_MAX - nodes || nodes + definitions > SIZE_MAX / 2U / sizeof(sulfur_scene_transform) ||
        definitions >= SIZE_MAX / sizeof(size_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct animation_workspace *workspace = calloc(1U, sizeof(*workspace));
    if (workspace == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    workspace->targets = nodes + definitions;
    workspace->weights = sulfur_scene_morph_offsets(instance)[nodes];
    if (definitions != 0U) {
        workspace->definition_morph_offsets = calloc(definitions + 1U, sizeof(*workspace->definition_morph_offsets));
        if (workspace->definition_morph_offsets == NULL) {
            destroy_workspace(workspace);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        workspace->definition_morph_offsets[0] = workspace->weights;
        for (uint32_t i = 0U; i < definitions; ++i) {
            const sulfur_scene_mesh *mesh = sulfur_scene_definition_mesh(instance, i);
            if (mesh != NULL) {
                if (mesh->morph_count > SIZE_MAX - workspace->weights) {
                    destroy_workspace(workspace);
                    return SULFUR_STATUS_INVALID_RANGE;
                }
                workspace->weights += mesh->morph_count;
            }
            workspace->definition_morph_offsets[i + 1U] = workspace->weights;
        }
    }
    if (workspace->weights > SIZE_MAX / 2U / sizeof(float)) {
        destroy_workspace(workspace);
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t targets = workspace->targets != 0U ? workspace->targets : 1U;
    workspace->transforms = malloc(targets * 2U * sizeof(*workspace->transforms));
    workspace->animated = malloc(targets * 2U * sizeof(*workspace->animated));
    if (workspace->weights != 0U) {
        workspace->morphs = malloc(workspace->weights * 2U * sizeof(*workspace->morphs));
        workspace->animated_weights = malloc(workspace->weights * 2U * sizeof(*workspace->animated_weights));
    }
    if (workspace->transforms == NULL || workspace->animated == NULL ||
        (workspace->weights != 0U && (workspace->morphs == NULL || workspace->animated_weights == NULL))) {
        destroy_workspace(workspace);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_scene_set_evaluation_workspace(instance, workspace, destroy_workspace);
    *out = workspace;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_scene_node *target_node(const sulfur_scene_asset *asset, size_t target)
{
    if (target < asset->node_count) {
        return sulfur_scene_occurrence_exists(asset, (uint32_t)target) ? &asset->nodes[target] : NULL;
    }
    return sulfur_scene_get_definition(asset->native_scene, (uint32_t)(target - asset->node_count));
}

static const sulfur_scene_mesh *target_mesh(const sulfur_scene_instance *instance, size_t target)
{
    const uint32_t count = sulfur_scene_instance_get_asset(instance)->node_count;
    return target < count ? sulfur_scene_node_mesh(instance, (uint32_t)target) :
        sulfur_scene_definition_mesh(instance, (uint32_t)(target - count));
}

static size_t target_morph_offset(const sulfur_scene_instance *instance, const struct animation_workspace *workspace, size_t target)
{
    const uint32_t count = sulfur_scene_instance_get_asset(instance)->node_count;
    return target < count ? sulfur_scene_morph_offsets(instance)[target] : workspace->definition_morph_offsets[target - count];
}

static sulfur_status evaluate_sample(sulfur_scene_instance *instance, const struct animation_workspace *workspace,
    const sulfur_animation_sample *sample, struct animation_pose *pose)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (pose->animated_weights != NULL) {
        memset(pose->animated_weights, 0, workspace->weights * sizeof(*pose->animated_weights));
    }
    for (size_t i = 0U; i < workspace->targets; ++i) {
        pose->animated[i] = 0U;
        const sulfur_scene_node *node = target_node(asset, i);
        if (node == NULL) {
            continue;
        }
        pose->transforms[i] = node->rest;
        const sulfur_scene_mesh *mesh = target_mesh(instance, i);
        if (mesh != NULL && mesh->morph_count != 0U) {
            if (mesh->morphs == NULL) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const size_t offset = target_morph_offset(instance, workspace, i);
            for (uint32_t j = 0U; j < mesh->morph_count; ++j) {
                pose->weights[offset + j] = mesh->morphs[j].default_weight;
            }
        }
    }
    if (sample == NULL || sample->clip == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_animation_clip *clip = sample->clip;
    if (!isfinite(sample->time) || (clip->track_count != 0U && clip->tracks == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target == SULFUR_ANIMATION_SCALAR || track->target == SULFUR_ANIMATION_APPEARANCE ||
            track->target == SULFUR_ANIMATION_TEXTURE_TRANSFORM || track->target == SULFUR_ANIMATION_VISIBILITY) continue;
        if (track->scope != SULFUR_ANIMATION_DEFINITION && track->scope != SULFUR_ANIMATION_OCCURRENCE) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const bool shared = track->scope == SULFUR_ANIMATION_DEFINITION;
        const uint32_t *mapping = shared ? sample->definition_mapping : sample->node_mapping;
        const uint32_t mapping_count = shared ? sample->definition_mapping_count : sample->mapping_count;
        uint32_t index = track->index;
        if (mapping != NULL) {
            if (index >= mapping_count) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            index = mapping[index];
        }
        if (index >= (shared ? workspace->targets - asset->node_count : asset->node_count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const size_t target = shared ? (size_t)asset->node_count + index : index;
        if (target_node(asset, target) == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_vec4f value;
        sulfur_status status = sulfur_animation_track_sample(track, sample->time, &value);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_scene_transform *transform = &pose->transforms[target];
        const sulfur_vec3f vector = {value.x, value.y, value.z};
        switch (track->target) {
        case SULFUR_ANIMATION_TRANSLATION: transform->translation = vector; break;
        case SULFUR_ANIMATION_SCALE: transform->scale = vector; break;
        case SULFUR_ANIMATION_ROTATION:
            transform->rotation = (sulfur_quatf){value.x, value.y, value.z, value.w}; break;
        case SULFUR_ANIMATION_MORPH: {
            const sulfur_scene_mesh *mesh = target_mesh(instance, target);
            if (mesh == NULL || track->channel >= mesh->morph_count || !isfinite(value.x)) return SULFUR_STATUS_INVALID_ARGUMENT;
            const size_t offset = target_morph_offset(instance, workspace, target) + track->channel;
            pose->weights[offset] = value.x;
            if (pose->animated_weights != NULL) {
                pose->animated_weights[offset] = true;
            }
            continue;
        }
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        pose->animated[target] |= (uint8_t)(1U << track->target);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3f mix(sulfur_vec3f a, sulfur_vec3f b, float t)
{
    return sulfur_vec3f_add(sulfur_vec3f_scale(a, 1.f - t), sulfur_vec3f_scale(b, t));
}

static sulfur_status commit_pose(sulfur_scene_instance *instance, const struct animation_workspace *workspace,
    struct animation_pose a, struct animation_pose b, float blend, bool reset_flat)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    const size_t targets = workspace->targets, weights = workspace->weights;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (size_t target = 0U; target < targets && status == SULFUR_STATUS_SUCCESS; ++target) {
        const sulfur_scene_node *node = target_node(asset, target);
        if (node == NULL) {
            continue;
        }
        const bool shared = target >= asset->node_count;
        const uint32_t index = (uint32_t)(shared ? target - asset->node_count : target);
        const bool animated = a.animated[target] != 0U || (blend != 0.f && b.animated[target] != 0U);
        if (animated) {
            sulfur_scene_transform transform = a.transforms[target];
            if (blend != 0.f) {
                const sulfur_scene_transform other = b.transforms[target];
                transform.translation = mix(transform.translation, other.translation, blend);
                transform.scale = mix(transform.scale, other.scale, blend);
                status = sulfur_quatf_slerp(transform.rotation, other.rotation, blend, &transform.rotation);
                if (status != SULFUR_STATUS_SUCCESS) {
                    break;
                }
            }
            sulfur_mat4f rotation;
            status = sulfur_quatf_to_mat4(transform.rotation, &rotation);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
            const sulfur_mat4f local = sulfur_mat4f_multiply(sulfur_transform_translation_f32(transform.translation),
                sulfur_mat4f_multiply(rotation, sulfur_transform_scale_f32(transform.scale)));
            status = shared ? sulfur_scene_instance_set_definition_local(instance, index, local) :
                sulfur_scene_instance_set_local(instance, index, local);
        } else if (reset_flat) {
            status = sulfur_scene_instance_set_local(instance, index, node->local);
        }
        if (!reset_flat && a.animated_weights != NULL && status == SULFUR_STATUS_SUCCESS) {
            const sulfur_scene_mesh *mesh = target_mesh(instance, target);
            if (mesh == NULL || mesh->morph_count == 0U) {
                continue;
            }
            const size_t offset = target_morph_offset(instance, workspace, target);
            for (uint32_t channel = 0U; channel < mesh->morph_count && status == SULFUR_STATUS_SUCCESS; ++channel) {
                const size_t weight = offset + channel;
                if (a.animated_weights[weight] || (blend != 0.f && b.animated_weights[weight])) {
                    const float value = blend != 0.f ? a.weights[weight] * (1.f - blend) + b.weights[weight] * blend :
                        a.weights[weight];
                    status = shared ? sulfur_scene_instance_set_definition_morph(instance, index, channel, value) :
                        sulfur_scene_instance_set_morph(instance, index, channel, value);
                }
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        if (reset_flat) {
            if (blend != 0.f) {
                for (size_t i = 0U; i < weights; ++i) {
                    a.weights[i] = a.weights[i] * (1.f - blend) + b.weights[i] * blend;
                }
            }
            sulfur_scene_commit_morphs(instance, a.weights);
        }
        status = sulfur_scene_instance_update(instance);
    }
    return status;
}

static sulfur_vec4f mix4(sulfur_vec4f a, sulfur_vec4f b, float t)
{
    return (sulfur_vec4f){
        (float)sulfur_math_lerp_f64(a.x, b.x, t),
        (float)sulfur_math_lerp_f64(a.y, b.y, t),
        (float)sulfur_math_lerp_f64(a.z, b.z, t),
        (float)sulfur_math_lerp_f64(a.w, b.w, t),
    };
}

static bool is_occurrence_target(sulfur_animation_appearance_target target)
{
    return target == SULFUR_ANIMATION_OCCURRENCE_LIGHT ||
        target == SULFUR_ANIMATION_OCCURRENCE_MATERIAL ||
        target == SULFUR_ANIMATION_OCCURRENCE_CAMERA;
}

static bool same_property_edit(const struct animation_property_edit *a, const struct animation_property_edit *b)
{
    return a->kind == b->kind && a->target == b->target && a->index == b->index && a->section == b->section &&
        (a->kind == SULFUR_ANIMATION_APPEARANCE ? a->property == b->property :
            (a->binding == b->binding && a->texture_property == b->texture_property));
}

static sulfur_status find_or_add_property_edit(struct animation_workspace *workspace,
    const struct animation_property_edit *key, struct animation_property_edit **out)
{
    for (size_t i = 0U; i < workspace->property_count; ++i) {
        if (same_property_edit(&workspace->property_edits[i], key)) {
            *out = &workspace->property_edits[i];
            return SULFUR_STATUS_SUCCESS;
        }
    }
    if (workspace->property_count == workspace->property_capacity) {
        const size_t next = workspace->property_capacity != 0U ? workspace->property_capacity * 2U : 16U;
        if (next <= workspace->property_capacity || next > SIZE_MAX / sizeof(*workspace->property_edits)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        struct animation_property_edit *grown = realloc(workspace->property_edits, next * sizeof(*grown));
        if (grown == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        workspace->property_edits = grown;
        workspace->property_capacity = next;
    }
    struct animation_property_edit *slot = &workspace->property_edits[workspace->property_count++];
    *slot = *key;
    *out = slot;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status read_map_property(const sulfur_mesh_map *map, sulfur_animation_texture_property property,
    sulfur_vec4f *out)
{
    *out = (sulfur_vec4f){0};
    switch (property) {
    case SULFUR_ANIMATION_TEXTURE_OFFSET: *out = (sulfur_vec4f){map->offset.x, map->offset.y, 0.f, 0.f}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_SCALE: *out = (sulfur_vec4f){map->scale.x, map->scale.y, 0.f, 0.f}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_ROTATION: *out = (sulfur_vec4f){map->rotation, 0.f, 0.f, 0.f}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_TEXTURE_CENTER: *out = (sulfur_vec4f){map->center.x, map->center.y, 0.f, 0.f}; return SULFUR_STATUS_SUCCESS;
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_status read_authored_property(const sulfur_scene_instance *instance,
    const struct animation_property_edit *edit, sulfur_vec4f *out)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    *out = (sulfur_vec4f){0};
    if (edit->kind == SULFUR_ANIMATION_VISIBILITY) {
        bool visible = false;
        sulfur_status status;
        if (edit->target == SULFUR_ANIMATION_OCCURRENCE_LIGHT) {
            sulfur_scene_occurrence_state state = {0};
            status = sulfur_scene_instance_get_occurrence_state(instance, edit->index, &state);
            visible = state.visible;
        } else {
            sulfur_scene_definition_state state = {0};
            status = sulfur_scene_instance_get_definition_state(instance, edit->index, &state);
            visible = state.visible;
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        *out = (sulfur_vec4f){visible ? 1.f : 0.f, 0.f, 0.f, 0.f};
        return SULFUR_STATUS_SUCCESS;
    }
    if (edit->target == SULFUR_ANIMATION_SHARED_CAMERA || edit->target == SULFUR_ANIMATION_OCCURRENCE_CAMERA) {
        uint32_t camera_id = edit->index;
        if (edit->target == SULFUR_ANIMATION_OCCURRENCE_CAMERA &&
            (sulfur_scene_instance_get_associations(instance, edit->index, NULL, &camera_id, NULL) != SULFUR_STATUS_SUCCESS ||
                camera_id >= asset->camera_count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (camera_id >= asset->camera_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_scene_camera *c = &asset->cameras[camera_id];
        const float xmag = (c->orthographic_flip_x ? -.5f : .5f) * c->orthographic_size.x;
        const float ymag = (c->orthographic_flip_y ? -.5f : .5f) * c->orthographic_size.y;
        switch (edit->property) {
        case SULFUR_ANIMATION_CAMERA_FOV: *out = (sulfur_vec4f){c->vertical_fov, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_ASPECT: *out = (sulfur_vec4f){c->aspect > 0.f ? c->aspect : 1.f, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_NEAR_PLANE: *out = (sulfur_vec4f){c->near_plane, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_FAR_PLANE: *out = (sulfur_vec4f){c->far_plane, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_CLIP_PLANES: *out = (sulfur_vec4f){c->near_plane, c->far_plane, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION: *out = (sulfur_vec4f){xmag, ymag, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_X: *out = (sulfur_vec4f){xmag, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_CAMERA_ORTHOGRAPHIC_MAGNIFICATION_Y: *out = (sulfur_vec4f){ymag, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (edit->target == SULFUR_ANIMATION_SHARED_LIGHT || edit->target == SULFUR_ANIMATION_OCCURRENCE_LIGHT) {
        uint32_t light_id = edit->index;
        if (edit->target == SULFUR_ANIMATION_OCCURRENCE_LIGHT &&
            (sulfur_scene_instance_get_associations(instance, edit->index, NULL, NULL, &light_id) != SULFUR_STATUS_SUCCESS ||
                light_id >= asset->light_count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (light_id >= asset->light_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        const sulfur_scene_light *l = &asset->lights[light_id];
        switch (edit->property) {
        case SULFUR_ANIMATION_LIGHT_COLOR: *out = (sulfur_vec4f){l->color.x, l->color.y, l->color.z, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_INTENSITY: *out = (sulfur_vec4f){l->intensity, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_CONES: *out = (sulfur_vec4f){l->inner_cone, l->outer_cone, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_INNER_CONE: *out = (sulfur_vec4f){l->inner_cone, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_OUTER_CONE: *out = (sulfur_vec4f){l->outer_cone, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_ENABLED: *out = (sulfur_vec4f){l->enabled ? 1.f : 0.f, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_RANGE: *out = (sulfur_vec4f){l->range, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_ATTENUATION:
            *out = (sulfur_vec4f){l->profile.coefficients.x, l->profile.coefficients.y, l->profile.coefficients.z, 0};
            return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_DISTANCE_SCALE: *out = (sulfur_vec4f){l->profile.distance_scale, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        case SULFUR_ANIMATION_LIGHT_MINIMUM_DISTANCE: *out = (sulfur_vec4f){l->minimum_distance, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    const sulfur_mesh_material *source = NULL;
    if (edit->target == SULFUR_ANIMATION_SHARED_MATERIAL) {
        if (edit->index >= asset->material_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        source = &asset->materials[edit->index];
    } else if (edit->target == SULFUR_ANIMATION_OCCURRENCE_MATERIAL) {
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, edit->index);
        uint32_t local = UINT32_MAX;
        if (mesh == NULL || edit->section >= mesh->geometry.section_count ||
            sulfur_scene_instance_get_material(instance, edit->index, edit->section, &local) != SULFUR_STATUS_SUCCESS ||
            local >= mesh->geometry.material_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        source = (mesh->shared_materials != NULL && mesh->shared_materials[local] < asset->material_count) ?
            &asset->materials[mesh->shared_materials[local]] : &mesh->geometry.materials[local];
    } else {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (edit->kind == SULFUR_ANIMATION_TEXTURE_TRANSFORM) {
        sulfur_mesh_material copy = *source;
        sulfur_mesh_map *primary, *secondary;
        const sulfur_status status = resolve_material_maps(&copy, edit->binding, &primary, &secondary);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        return read_map_property(primary, edit->texture_property, out);
    }
    const sulfur_mesh_material *m = source;
    const bool pbr = m->shading == SULFUR_SHADING_PBR;
    switch (edit->property) {
    case SULFUR_ANIMATION_MATERIAL_COLOR: *out = (sulfur_vec4f){m->diffuse.x, m->diffuse.y, m->diffuse.z, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_OPACITY: *out = (sulfur_vec4f){m->opacity, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_BASE_COLOR: *out = (sulfur_vec4f){m->diffuse.x, m->diffuse.y, m->diffuse.z, m->opacity}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_AMBIENT_INTENSITY:
        if (m->shading != SULFUR_SHADING_TRADITIONAL) return SULFUR_STATUS_INVALID_ARGUMENT;
        *out = (sulfur_vec4f){.x = m->ambient_intensity_explicit ? m->ambient_intensity : 1.f};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_NORMALIZED_SHININESS:
        if (m->shading != SULFUR_SHADING_TRADITIONAL) return SULFUR_STATUS_INVALID_ARGUMENT;
        *out = (sulfur_vec4f){.x = m->normalized_shininess_explicit ? m->normalized_shininess :
            fminf(1.f, m->shininess / 128.f)};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR: *out = (sulfur_vec4f){m->emissive.x, m->emissive.y, m->emissive.z, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_METALLIC: *out = (sulfur_vec4f){m->pbr.metallic, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ROUGHNESS: *out = (sulfur_vec4f){m->pbr.roughness, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_EMISSIVE_INTENSITY: *out = (sulfur_vec4f){m->pbr.emissive_intensity, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR: {
        const sulfur_vec3f c = pbr ? (m->pbr.layers.specular_enabled ? m->pbr.layers.specular_color : (sulfur_vec3f){1, 1, 1}) : m->specular;
        *out = (sulfur_vec4f){c.x, c.y, c.z, 0};
        return SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_ANIMATION_MATERIAL_SPECULAR_STRENGTH:
        *out = (sulfur_vec4f){m->pbr.layers.specular_enabled ? m->pbr.layers.specular_strength : 1.f, 0, 0, 0};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IOR: {
        const float ior = m->pbr.layers.optics.ior != 0.f ? m->pbr.layers.optics.ior :
            (m->pbr.specular_reflectance >= 1.f ? 0.f : 1.5f);
        *out = (sulfur_vec4f){ior, 0, 0, 0};
        return SULFUR_STATUS_SUCCESS;
    }
    case SULFUR_ANIMATION_MATERIAL_CLEARCOAT: *out = (sulfur_vec4f){m->pbr.layers.clearcoat, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_CLEARCOAT_ROUGHNESS: *out = (sulfur_vec4f){m->pbr.layers.clearcoat_roughness, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_CLEARCOAT_NORMAL_STRENGTH: *out = (sulfur_vec4f){m->pbr.layers.clearcoat_normal_strength, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SHEEN_COLOR:
        *out = (sulfur_vec4f){m->pbr.layers.sheen_color.x, m->pbr.layers.sheen_color.y, m->pbr.layers.sheen_color.z, 0};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_SHEEN_ROUGHNESS: *out = (sulfur_vec4f){m->pbr.layers.sheen_roughness, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ANISOTROPY: *out = (sulfur_vec4f){m->pbr.layers.anisotropy, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ANISOTROPY_ROTATION: *out = (sulfur_vec4f){m->pbr.layers.anisotropy_rotation, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_TRANSMISSION: *out = (sulfur_vec4f){m->pbr.layers.optics.transmission, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_THICKNESS: *out = (sulfur_vec4f){m->pbr.layers.optics.thickness, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ATTENUATION_DISTANCE: *out = (sulfur_vec4f){m->pbr.layers.optics.attenuation_distance, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ATTENUATION_COLOR:
        *out = (sulfur_vec4f){m->pbr.layers.optics.attenuation_color.x, m->pbr.layers.optics.attenuation_color.y,
            m->pbr.layers.optics.attenuation_color.z, 0};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE: *out = (sulfur_vec4f){m->pbr.layers.optics.iridescence, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_IOR: *out = (sulfur_vec4f){m->pbr.layers.optics.iridescence_ior, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MIN: *out = (sulfur_vec4f){m->pbr.layers.optics.iridescence_thickness_min_nm, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_IRIDESCENCE_THICKNESS_MAX: *out = (sulfur_vec4f){m->pbr.layers.optics.iridescence_thickness_max_nm, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_DISPERSION: *out = (sulfur_vec4f){m->pbr.layers.optics.dispersion, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_NORMAL_STRENGTH:
        *out = (sulfur_vec4f){pbr ? m->pbr.normal_strength : m->normal_map.strength, 0, 0, 0};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_OCCLUSION_STRENGTH:
        *out = (sulfur_vec4f){(m->pbr.occlusion_map.options & SULFUR_MESH_MAP_VALUE_RANGE) != 0U ?
            m->pbr.occlusion_map.value_gain : m->pbr.occlusion_map.strength, 0, 0, 0};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_OCCLUSION: *out = (sulfur_vec4f){m->pbr.occlusion, 0, 0, 0}; return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_ALPHA_CUTOFF:
        *out = (sulfur_vec4f){m->coverage_explicit ? m->alpha_cutoff : m->pbr.alpha_cutoff, 0, 0, 0};
        return SULFUR_STATUS_SUCCESS;
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_OFFSET: return read_map_property(&m->diffuse_map, SULFUR_ANIMATION_TEXTURE_OFFSET, out);
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_SCALE: return read_map_property(&m->diffuse_map, SULFUR_ANIMATION_TEXTURE_SCALE, out);
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_ROTATION: return read_map_property(&m->diffuse_map, SULFUR_ANIMATION_TEXTURE_ROTATION, out);
    case SULFUR_ANIMATION_MATERIAL_DIFFUSE_UV_CENTER: return read_map_property(&m->diffuse_map, SULFUR_ANIMATION_TEXTURE_CENTER, out);
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
}

static sulfur_status collect_property_edits(struct animation_workspace *workspace,
    const sulfur_animation_sample *sample, bool second_slot, bool layered, double weight)
{
    if (sample == NULL || sample->clip == NULL) return SULFUR_STATUS_SUCCESS;
    const sulfur_animation_clip *clip = sample->clip;
    for (uint32_t i = 0U; i < clip->track_count; ++i) {
        const sulfur_animation_track *track = &clip->tracks[i];
        if (track->target == SULFUR_ANIMATION_VISIBILITY) {
            if (track->scope != SULFUR_ANIMATION_DEFINITION && track->scope != SULFUR_ANIMATION_OCCURRENCE) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const bool occurrence = track->scope == SULFUR_ANIMATION_OCCURRENCE;
            uint32_t index = track->index;
            const uint32_t *mapping = occurrence ? sample->node_mapping : sample->definition_mapping;
            const uint32_t mapping_count = occurrence ? sample->mapping_count : sample->definition_mapping_count;
            if (mapping != NULL) {
                if (index >= mapping_count) return SULFUR_STATUS_INVALID_ARGUMENT;
                index = mapping[index];
            }
            sulfur_vec4f value;
            sulfur_status status = sulfur_animation_track_sample(track, sample->time, &value);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            const struct animation_property_edit key = {
                .kind = SULFUR_ANIMATION_VISIBILITY,
                .target = occurrence ? SULFUR_ANIMATION_OCCURRENCE_LIGHT : SULFUR_ANIMATION_SHARED_LIGHT,
                .index = index,
            };
            struct animation_property_edit *edit;
            status = find_or_add_property_edit(workspace, &key, &edit);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (layered) {
                const float fraction = (float)(weight / (edit->weight + weight));
                edit->weight += weight;
                edit->first = edit->has_first ? mix4(edit->first, value, fraction) : value;
                edit->has_first = true;
            } else if (second_slot) {
                edit->second = value;
                edit->has_second = true;
            } else {
                edit->first = value;
                edit->has_first = true;
            }
            continue;
        }
        if (track->target != SULFUR_ANIMATION_APPEARANCE && track->target != SULFUR_ANIMATION_TEXTURE_TRANSFORM) {
            continue;
        }
        uint32_t index = track->index;
        if (is_occurrence_target(track->appearance_target) && sample->node_mapping != NULL) {
            if (index >= sample->mapping_count) return SULFUR_STATUS_INVALID_ARGUMENT;
            index = sample->node_mapping[index];
        }
        sulfur_vec4f value;
        sulfur_status status = sulfur_animation_track_sample(track, sample->time, &value);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const struct animation_property_edit key = {
            .kind = track->target, .target = track->appearance_target, .index = index, .section = track->channel,
            .property = track->appearance_property, .binding = track->texture_binding,
            .texture_property = track->texture_property,
        };
        struct animation_property_edit *edit;
        status = find_or_add_property_edit(workspace, &key, &edit);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (layered) {
            const float fraction = (float)(weight / (edit->weight + weight));
            edit->weight += weight;
            edit->first = edit->has_first ? mix4(edit->first, value, fraction) : value;
            edit->has_first = true;
        } else if (second_slot) {
            edit->second = value;
            edit->has_second = true;
        } else {
            edit->first = value;
            edit->has_first = true;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status commit_property_edits(sulfur_scene_instance *instance, struct animation_workspace *workspace,
    float blend, bool layered)
{
    for (size_t i = 0U; i < workspace->property_count; ++i) {
        struct animation_property_edit *edit = &workspace->property_edits[i];
        if (!layered && blend != 0.f) {
            if (edit->has_first && edit->has_second) {
                edit->first = mix4(edit->first, edit->second, blend);
            } else {
                sulfur_vec4f authored;
                const sulfur_status status = read_authored_property(instance, edit, &authored);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                edit->first = edit->has_first ? mix4(edit->first, authored, blend) : mix4(authored, edit->second, blend);
            }
        }
    }
    for (size_t i = 0U; i < workspace->property_count; ++i) {
        struct animation_property_edit *edit = &workspace->property_edits[i];
        if (edit->kind != SULFUR_ANIMATION_VISIBILITY || edit->committed) continue;
        edit->committed = true;
        if (!isfinite(edit->first.x)) return SULFUR_STATUS_INVALID_ARGUMENT;
        const bool visible = edit->first.x >= 0.5f;
        const sulfur_status status = edit->target == SULFUR_ANIMATION_OCCURRENCE_LIGHT ?
            sulfur_scene_instance_set_visible(instance, edit->index, visible) :
            sulfur_scene_instance_set_definition_visible(instance, edit->index, visible);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    for (size_t i = 0U; i < workspace->property_count; ++i) {
        struct animation_property_edit *group = &workspace->property_edits[i];
        if (group->committed) continue;
        const sulfur_animation_appearance_target target = group->target;
        const uint32_t index = group->index, section = group->section;
        if (target == SULFUR_ANIMATION_SHARED_CAMERA || target == SULFUR_ANIMATION_OCCURRENCE_CAMERA) {
            const sulfur_scene_camera *source = NULL;
            sulfur_status status = target == SULFUR_ANIMATION_SHARED_CAMERA ?
                sulfur_scene_instance_get_camera(instance, index, &source) :
                sulfur_scene_instance_get_occurrence_camera(instance, index, &source);
            if (status != SULFUR_STATUS_SUCCESS || source == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            sulfur_scene_camera camera = *source;
            for (size_t j = i; j < workspace->property_count; ++j) {
                struct animation_property_edit *edit = &workspace->property_edits[j];
                if (edit->committed || edit->target != target || edit->index != index || edit->section != section) continue;
                edit->committed = true;
                if (edit->kind != SULFUR_ANIMATION_APPEARANCE) return SULFUR_STATUS_INVALID_ARGUMENT;
                status = apply_camera_property(&camera, edit->property, edit->first);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            status = target == SULFUR_ANIMATION_SHARED_CAMERA ?
                sulfur_scene_instance_set_camera(instance, index, &camera) :
                sulfur_scene_instance_set_occurrence_camera(instance, index, &camera);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (target == SULFUR_ANIMATION_SHARED_LIGHT || target == SULFUR_ANIMATION_OCCURRENCE_LIGHT) {
            const sulfur_scene_light *source = NULL;
            sulfur_status status = target == SULFUR_ANIMATION_SHARED_LIGHT ?
                sulfur_scene_instance_get_light(instance, index, &source) :
                sulfur_scene_instance_get_occurrence_light_description(instance, index, &source);
            if (status != SULFUR_STATUS_SUCCESS || source == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
            sulfur_scene_light light = *source;
            for (size_t j = i; j < workspace->property_count; ++j) {
                struct animation_property_edit *edit = &workspace->property_edits[j];
                if (edit->committed || edit->target != target || edit->index != index || edit->section != section) continue;
                edit->committed = true;
                if (edit->kind != SULFUR_ANIMATION_APPEARANCE) return SULFUR_STATUS_INVALID_ARGUMENT;
                status = apply_light_property(&light, edit->property, edit->first);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            status = target == SULFUR_ANIMATION_SHARED_LIGHT ?
                sulfur_scene_instance_set_light(instance, index, &light) :
                sulfur_scene_instance_set_occurrence_light(instance, index, &light);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else {
            sulfur_mesh_material material;
            sulfur_status status = load_target_material(instance, target, index, section, &material);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            for (size_t j = i; j < workspace->property_count; ++j) {
                struct animation_property_edit *edit = &workspace->property_edits[j];
                if (edit->committed || edit->target != target || edit->index != index || edit->section != section) continue;
                edit->committed = true;
                status = edit->kind == SULFUR_ANIMATION_TEXTURE_TRANSFORM ?
                    apply_material_texture_property(&material, edit->binding, edit->texture_property, edit->first) :
                    sulfur_animation_apply_material_value(&material, edit->property, edit->first);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            status = store_target_material(instance, target, index, section, &material);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_apply(sulfur_scene_instance *instance, const sulfur_animation_sample *first,
    const sulfur_animation_sample *second, float blend)
{
    if (instance == NULL || !isfinite(blend) || blend < 0.f || blend > 1.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct animation_workspace *workspace = sulfur_scene_get_evaluation_workspace(instance);
    if (workspace == NULL) {
        const sulfur_status status = create_workspace(instance, &workspace);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const size_t targets = workspace->targets, weights = workspace->weights;
    struct animation_pose a = {.transforms = workspace->transforms, .animated = workspace->animated,
        .weights = workspace->morphs, .animated_weights = workspace->animated_weights};
    struct animation_pose b = {.transforms = a.transforms + targets, .animated = a.animated + targets,
        .weights = a.weights != NULL ? a.weights + weights : NULL,
        .animated_weights = a.animated_weights != NULL ? a.animated_weights + weights : NULL};
    workspace->property_count = 0U;
    sulfur_status status = evaluate_sample(instance, workspace, first, &a);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = collect_property_edits(workspace, first, false, false, 1.0);
    }
    if (status == SULFUR_STATUS_SUCCESS && blend != 0.f) {
        status = evaluate_sample(instance, workspace, second, &b);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_property_edits(workspace, second, true, false, 1.0);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && workspace->property_count != 0U) {
        status = commit_property_edits(instance, workspace, blend, false);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = commit_pose(instance, workspace, a, b, blend, sulfur_scene_instance_get_asset(instance)->native_scene == NULL);
    }
    return status;
}

static float layer_fraction(double *total, double weight)
{
    *total += weight;
    return (float)(weight / *total);
}

sulfur_status sulfur_animation_apply_layers(sulfur_scene_instance *instance,
    const sulfur_animation_layer *layers, size_t count)
{
    if (instance == NULL || (count != 0U && layers == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (count == 0U) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct animation_workspace *workspace = sulfur_scene_get_evaluation_workspace(instance);
    if (workspace == NULL) {
        const sulfur_status status = create_workspace(instance, &workspace);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const size_t targets = workspace->targets, weights = workspace->weights;
    if (targets > (SIZE_MAX / sizeof(double) - weights) / 3U) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t slots = targets * 3U + weights;
    if (workspace->layer_weights == NULL && slots != 0U) {
        workspace->layer_weights = malloc(slots * sizeof(*workspace->layer_weights));
        if (workspace->layer_weights == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    if (slots != 0U) {
        memset(workspace->layer_weights, 0, slots * sizeof(*workspace->layer_weights));
    }
    workspace->property_count = 0U;
    struct animation_pose result = {.transforms = workspace->transforms, .animated = workspace->animated,
        .weights = workspace->morphs, .animated_weights = workspace->animated_weights};
    struct animation_pose sample = {.transforms = result.transforms + targets, .animated = result.animated + targets,
        .weights = result.weights != NULL ? result.weights + weights : NULL,
        .animated_weights = result.animated_weights != NULL ? result.animated_weights + weights : NULL};
    sulfur_status status = evaluate_sample(instance, workspace, NULL, &result);
    for (size_t i = 0; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const float weight = layers[i].weight;
        if (!isfinite(weight) || weight < 0.f) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (weight == 0.f) {
            continue;
        }
        status = evaluate_sample(instance, workspace, &layers[i].sample, &sample);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = collect_property_edits(workspace, &layers[i].sample, false, true, weight);
        }
        for (size_t n = 0; n < targets && status == SULFUR_STATUS_SUCCESS; ++n) {
            const uint8_t channels = sample.animated[n];
            double *totals = workspace->layer_weights + n * 3U;
            sulfur_scene_transform *to = &result.transforms[n];
            const sulfur_scene_transform *from = &sample.transforms[n];
            if (channels & (1U << SULFUR_ANIMATION_TRANSLATION)) {
                to->translation = mix(to->translation, from->translation, layer_fraction(&totals[0], weight));
            }
            if (channels & (1U << SULFUR_ANIMATION_ROTATION)) {
                const float fraction = layer_fraction(&totals[1], weight);
                status = sulfur_quatf_slerp(fraction == 1.f ? from->rotation : to->rotation,
                    from->rotation, fraction, &to->rotation);
            }
            if (channels & (1U << SULFUR_ANIMATION_SCALE)) {
                to->scale = mix(to->scale, from->scale, layer_fraction(&totals[2], weight));
            }
            result.animated[n] |= channels;
        }
        for (size_t n = 0; n < weights && status == SULFUR_STATUS_SUCCESS; ++n) {
            if (sample.animated_weights[n]) {
                const float t = layer_fraction(&workspace->layer_weights[targets * 3U + n], weight);
                result.weights[n] = result.weights[n] * (1.f - t) + sample.weights[n] * t;
                result.animated_weights[n] = true;
            }
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && workspace->property_count != 0U) {
        status = commit_property_edits(instance, workspace, 0.f, true);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        status = commit_pose(instance, workspace, result, sample, 0.f, false);
    }
    return status;
}

static sulfur_status skin_joint_node(const sulfur_scene_instance *instance,uint32_t node,
    const sulfur_scene_skin *skin,uint32_t joint,uint32_t *out)
{
    uint32_t definition = skin->joints[joint].node;
    if (!skin->joints_are_definitions) {
        *out = definition;
        return SULFUR_STATUS_SUCCESS;
    }
    if (skin->relative_definitions) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
        uint32_t owner;
        const sulfur_status status = sulfur_scene_get_occurrence_definition(asset,node,&owner);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const int64_t shifted = (int64_t)definition + owner - skin->binding_definition;
        const int64_t skeleton = (int64_t)skin->skeleton_definition + owner - skin->binding_definition;
        if (shifted < 0 || shifted >= UINT32_MAX || skeleton < 0 || skeleton >= UINT32_MAX) return SULFUR_STATUS_INVALID_RANGE;
        uint32_t root = node;
        for (; root != UINT32_MAX; root = sulfur_scene_instance_parent(instance,root)) {
            uint32_t ancestor;
            if (sulfur_scene_get_occurrence_definition(asset,root,&ancestor) == SULFUR_STATUS_SUCCESS && ancestor == (uint32_t)skeleton) break;
        }
        *out = UINT32_MAX;
        if (root == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
        for (uint32_t found = sulfur_scene_next_occurrence(asset,(uint32_t)shifted,UINT32_MAX); found != UINT32_MAX;
            found = sulfur_scene_next_occurrence(asset,(uint32_t)shifted,found)) {
            uint32_t parent = found;
            while (parent != UINT32_MAX && parent != root) parent = sulfur_scene_instance_parent(instance,parent);
            if (parent == root) {
                if (*out != UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
                *out = found;
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_scene_resolve_joint(instance,node,definition,out);
    if (status != SULFUR_STATUS_SUCCESS && skin->allow_external_joints) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
        const uint32_t first = sulfur_scene_next_occurrence(asset, definition, UINT32_MAX);
        if (first != UINT32_MAX && sulfur_scene_next_occurrence(asset, definition, first) == UINT32_MAX) {
            *out = first;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return status;
}

void sulfur_skin_weights_destroy(sulfur_skin_weights *weights)
{
    if (weights != NULL) {
        free(weights->influences);
        free(weights->offsets);
        *weights = (sulfur_skin_weights){0};
    }
}

sulfur_status sulfur_skin_weights_from_joints(const sulfur_skin_joint_weights *groups, uint32_t joint_count,
    uint32_t vertex_count, uint32_t max_influences, sulfur_skin_weights *weights, uint32_t *invalid_joint)
{
    if (weights == NULL || (joint_count != 0 && groups == NULL) ||
        (uint64_t)vertex_count + 1 > SIZE_MAX / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *weights = (sulfur_skin_weights){0};
    if (invalid_joint != NULL) {
        *invalid_joint = UINT32_MAX;
    }
    sulfur_skin_weights result = {.vertex_count = vertex_count,
        .offsets = calloc((size_t)vertex_count + 1U, sizeof(*result.offsets))};
    if (result.offsets == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool limited = false;
    for (uint32_t j = 0; j < joint_count && status == SULFUR_STATUS_SUCCESS; ++j) {
        const sulfur_skin_joint_weights group = groups[j];
        if (group.count != 0 && (group.vertices == NULL || group.weights == NULL)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        }
        for (size_t i = 0; i < group.count && status == SULFUR_STATUS_SUCCESS; ++i) {
            const uint32_t vertex = (uint32_t)group.vertices[i];
            const double weight = group.weights[i];
            if (group.vertices[i] < 0 || vertex >= vertex_count) {
                status = SULFUR_STATUS_INVALID_RANGE;
            } else if (!(weight >= 0 && weight <= 1)) {
                status = SULFUR_STATUS_INVALID_ARGUMENT;
            } else if ((float)weight > 0) {
                if (result.influence_count == max_influences) {
                    status = SULFUR_STATUS_INVALID_RANGE;
                    limited = true;
                } else {
                    ++result.offsets[(size_t)vertex + 1U];
                    ++result.influence_count;
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS && !limited && invalid_joint != NULL) {
            *invalid_joint = j;
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_skin_weights_destroy(&result);
        return status;
    }
    for (uint32_t i = 0; i < vertex_count; ++i) {
        result.offsets[(size_t)i + 1U] += result.offsets[i];
    }
    if (result.influence_count != 0) {
        if ((uint64_t)result.influence_count * sizeof(*result.influences) > SIZE_MAX) {
            sulfur_skin_weights_destroy(&result);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        uint32_t *cursor = malloc((size_t)vertex_count * sizeof(*cursor));
        result.influences = malloc((size_t)result.influence_count * sizeof(*result.influences));
        if (cursor == NULL || result.influences == NULL) {
            free(cursor);
            sulfur_skin_weights_destroy(&result);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        memcpy(cursor, result.offsets, (size_t)vertex_count * sizeof(*cursor));
        for (uint32_t j = 0; j < joint_count; ++j) {
            const sulfur_skin_joint_weights group = groups[j];
            for (size_t i = 0; i < group.count; ++i) {
                const float weight = (float)group.weights[i];
                if (weight > 0) {
                    result.influences[cursor[(uint32_t)group.vertices[i]]++] = (sulfur_skin_influence){j, weight};
                }
            }
        }
        free(cursor);
    }
    *weights = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_skin_weights_remap(const sulfur_skin_weights *source, const sulfur_mesh_mappings *mappings,
    uint32_t max_influences, size_t max_bytes, sulfur_skin_weights *weights)
{
    if (weights == NULL || source == NULL || source == weights || source->offsets == NULL || mappings == NULL ||
        (mappings->vertex_count != 0 && mappings->attribute_origins == NULL) ||
        (source->influence_count != 0 && source->influences == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *weights = (sulfur_skin_weights){0};
    const uint32_t vertices = mappings->vertex_count;
    const uint64_t offset_bytes = ((uint64_t)vertices + 1U) * sizeof(uint32_t);
    if (offset_bytes > max_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint64_t total = 0;
    for (uint32_t i = 0; i < vertices; ++i) {
        const uint32_t point = mappings->attribute_origins[i].position;
        if (point >= source->vertex_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const uint32_t first = source->offsets[point], last = source->offsets[(size_t)point + 1U];
        if (last < first || last > source->influence_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        total += last - first;
        if (total > max_influences || total > (max_bytes - offset_bytes) / sizeof(*source->influences)) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
    }
    sulfur_skin_weights result = {.vertex_count = vertices, .influence_count = (uint32_t)total,
        .offsets = malloc((size_t)offset_bytes),
        .influences = total != 0 ? malloc((size_t)total * sizeof(*result.influences)) : NULL};
    if (result.offsets == NULL || (total != 0 && result.influences == NULL)) {
        sulfur_skin_weights_destroy(&result);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    uint32_t at = 0;
    result.offsets[0] = 0;
    for (uint32_t i = 0; i < vertices; ++i) {
        const uint32_t point = mappings->attribute_origins[i].position;
        const uint32_t first = source->offsets[point], count = source->offsets[(size_t)point + 1U] - first;
        if (count != 0) {
            memcpy(result.influences + at, source->influences + first, (size_t)count * sizeof(*result.influences));
        }
        at += count;
        result.offsets[(size_t)i + 1U] = at;
    }
    *weights = result;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_skin_palette(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_mat4f *positions, sulfur_mat3f *normals, uint32_t capacity)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || mesh->skin == NULL || positions == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_skin *skin = mesh->skin;
    if (capacity < skin->joint_count || (skin->joint_count != 0U && skin->joints == NULL)) return SULFUR_STATUS_INVALID_RANGE;
    const bool precise = sulfur_scene_has_precise_transforms(instance);
    sulfur_mat4f inverse32;
    sulfur_mat4d inverse64;
    sulfur_status status;
    if (precise) {
        sulfur_mat4d world;
        status = sulfur_scene_instance_get_world_f64(instance, node, NULL, &world);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mat4d_inverse(world, &inverse64);
        }
    } else {
        sulfur_mat4f world;
        status = sulfur_scene_instance_get_node(instance, node, NULL, NULL, &world);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mat4f_inverse(world, &inverse32);
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    for (uint32_t i = 0U; i < skin->joint_count; ++i) {
        const sulfur_skin_joint *joint = &skin->joints[i];
        uint32_t joint_node;
        status = skin_joint_node(instance,node,skin,i,&joint_node);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (skin->relative_definitions && joint_node == UINT32_MAX) {
            positions[i] = sulfur_mat4f_identity();
            if (normals != NULL) normals[i] = sulfur_mat3f_identity();
            continue;
        }
        if (precise) {
            sulfur_mat4d world;
            status = sulfur_scene_instance_get_world_f64(instance, joint_node, &world, NULL);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_transform_relative_f32(sulfur_mat4d_multiply(inverse64,
                    sulfur_mat4d_multiply(world, sulfur_transform_widen_f32(joint->geometry_to_joint))),
                    (sulfur_vec3d){0}, &positions[i]);
            }
        } else {
            sulfur_mat4f world;
            status = sulfur_scene_instance_get_node(instance, joint_node, NULL, &world, NULL);
            if (status == SULFUR_STATUS_SUCCESS) {
                positions[i] = sulfur_mat4f_multiply(inverse32, sulfur_mat4f_multiply(world, joint->geometry_to_joint));
                if (!sulfur_transform_is_affine_f32(positions[i])) {
                    return SULFUR_STATUS_INVALID_RANGE;
                }
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (normals != NULL) {
            status = sulfur_transform_normal_matrix_f32(positions[i], &normals[i]);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_morph_joint_transform(const sulfur_scene_instance *instance,uint32_t node,
    uint32_t joint,sulfur_mat3f *transform)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || mesh->skin == NULL || joint >= mesh->skin->joint_count ||
        mesh->skin->joints == NULL || transform == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t joint_node;
    sulfur_status status = skin_joint_node(instance,node,mesh->skin,joint,&joint_node);
    if (status == SULFUR_STATUS_SUCCESS && mesh->skin->relative_definitions && joint_node == UINT32_MAX) {
        *transform = (sulfur_mat3f){0};
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_mat4d geometry, inverse, world;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_world_f64(instance,node,NULL,&geometry);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_world_f64(instance,joint_node,&world,NULL);
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_transform_inverse_f64(geometry,&inverse);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_mat4d local = sulfur_mat4d_multiply(inverse,world);
    for (unsigned row = 0; row < 3; ++row) {
        for (unsigned col = 0; col < 3; ++col) {
            const double value = local.m[4*row+col];
            if (!isfinite(value) || fabs(value) > FLT_MAX) return SULFUR_STATUS_INVALID_RANGE;
            transform->m[3*row+col] = (float)value;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

struct morph_work {
    sulfur_vec3f *outputs[3];
    const sulfur_vec3f *offsets[3];
    float weight;
    const sulfur_mat3f *transform;
};

static void apply_shape_range(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    const struct morph_work *work = user;
    for (size_t component = 0U; component < 3U; ++component) {
        sulfur_vec3f *output = work->outputs[component];
        const sulfur_vec3f *offset = work->offsets[component];
        if (output == NULL || offset == NULL) continue;
        for (uint64_t i = first; i < end; ++i) {
            const sulfur_vec3f delta = work->transform != NULL ? sulfur_mat3f_mul_vec(*work->transform,offset[i]) : offset[i];
            output[i] = sulfur_vec3f_add(output[i], sulfur_vec3f_scale(delta, work->weight));
        }
    }
}

static void apply_shape(const sulfur_morph_shape *shape, uint32_t count, float weight,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents,const sulfur_mat3f *transform,
    const sulfur_vec3f *offsets)
{
    if (shape == NULL || weight == 0.f) return;
    struct morph_work work = {
        .outputs = {positions, normals, tangents}, .offsets = {offsets, shape->normals, shape->tangents},
        .weight = weight, .transform = transform,
    };
    const unsigned components = (positions != NULL && offsets != NULL) +
        (normals != NULL && shape->normals != NULL) + (tangents != NULL && shape->tangents != NULL);
    (void)sulfur_scheduler_run_native(count, (double)count * components * 6.0, apply_shape_range, &work);
}

sulfur_status sulfur_morph_sample(const sulfur_scene_morph *morph, float weight, uint32_t indices[2], float factors[2])
{
    if (morph == NULL || indices == NULL || factors == NULL || !isfinite(weight) ||
        (morph->shape_count != 0U && morph->shapes == NULL)) return SULFUR_STATUS_INVALID_ARGUMENT;
    indices[0] = indices[1] = UINT32_MAX;
    factors[0] = factors[1] = 0.f;
    if (weight == 0.f || morph->shape_count == 0U) return SULFUR_STATUS_SUCCESS;
    if (morph->linear) {
        if (morph->shape_count != 1) return SULFUR_STATUS_INVALID_ARGUMENT;
        indices[0] = 0;
        factors[0] = weight;
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t start = 0U;
    while (start < morph->shape_count && morph->shapes[start].weight < 0.f) ++start;
    uint32_t previous = UINT32_MAX, next = UINT32_MAX;
    if (weight > 0.f) {
        if (start != 0U) previous = start - 1U;
        for (uint32_t i = start; i < morph->shape_count; ++i) {
            previous = next;
            next = i;
            if (morph->shapes[i].weight > weight) break;
        }
    } else {
        if (start < morph->shape_count) previous = start;
        for (uint32_t i = start; i != 0U; --i) {
            previous = next;
            next = i - 1U;
            if (morph->shapes[next].weight < weight) break;
        }
    }
    const float a = previous != UINT32_MAX ? morph->shapes[previous].weight : 0.f;
    const float b = next != UINT32_MAX ? morph->shapes[next].weight : 0.f;
    if (a == b) return SULFUR_STATUS_SUCCESS;
    const float t = (weight - a) / (b - a);
    if (!isfinite(t)) return SULFUR_STATUS_INVALID_ARGUMENT;
    indices[0] = previous;
    indices[1] = next;
    factors[0] = 1.f - t;
    factors[1] = t;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status apply_morphs(const sulfur_scene_instance *instance, uint32_t node, const sulfur_scene_mesh *mesh,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents,bool joint_space)
{
    for (uint32_t c = 0U; c < mesh->morph_count; ++c) {
        const sulfur_scene_morph *morph = &mesh->morphs[c];
        if (morph->joint_space != joint_space) continue;
        float weight;
        const sulfur_status weight_status = sulfur_scene_instance_get_morph(instance, node, c, &weight);
        if (weight_status != SULFUR_STATUS_SUCCESS) return weight_status;
        uint32_t indices[2];
        float factors[2];
        const sulfur_status status = sulfur_morph_sample(morph, weight, indices, factors);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_mat3f transform;
        if (joint_space && (indices[0] != UINT32_MAX || indices[1] != UINT32_MAX)) {
            const sulfur_status matrix = sulfur_scene_morph_joint_transform(instance,node,morph->joint,&transform);
            if (matrix != SULFUR_STATUS_SUCCESS) return matrix;
        }
        for (unsigned i = 0U; i < 2U; ++i) {
            if (indices[i] != UINT32_MAX) {
                apply_shape(&morph->shapes[indices[i]],mesh->geometry.vertex_count,factors[i],positions,
                    joint_space ? NULL : normals,joint_space ? NULL : tangents,joint_space ? &transform : NULL,
                    sulfur_scene_instance_morph_positions(instance,node,c,indices[i]));
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3f skin_direction(sulfur_vec3f value, sulfur_vec3f fallback)
{
    sulfur_vec3f normalized;
    return sulfur_vec3f_normalize(value, &normalized) == SULFUR_STATUS_SUCCESS ? normalized : fallback;
}

static sulfur_status skin_vertices(const sulfur_scene_skin *skin, const sulfur_mat4f *palette,
    const sulfur_mat3f *normal_palette, uint64_t begin, uint64_t end,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents)
{
    for (uint64_t i = begin; i < end; ++i) {
        const uint32_t first = skin->first_influence[i], last = skin->first_influence[i + 1U];
        if (first > last || last > skin->influence_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (first == last) continue;
        sulfur_vec3f position = {0}, normal = {0}, tangent = {0};
        const sulfur_vec4f point = {positions[i].x, positions[i].y, positions[i].z, 1.f};
        float sum = 0.f;
        for (uint32_t j = first; j < last; ++j) {
            const sulfur_skin_influence influence = skin->influences[j];
            if (influence.joint >= skin->joint_count || !isfinite(influence.weight) || influence.weight < 0.f) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            const sulfur_mat4f m = palette[influence.joint];
            const sulfur_vec4f p = sulfur_mat4f_mul_vec(m, point);
            position = sulfur_vec3f_add(position, sulfur_vec3f_scale((sulfur_vec3f){p.x,p.y,p.z}, influence.weight));
            if (normals != NULL) {
                const sulfur_vec3f n = sulfur_mat3f_mul_vec(normal_palette[influence.joint], normals[i]);
                normal = sulfur_vec3f_add(normal, sulfur_vec3f_scale(n, influence.weight));
            }
            if (tangents != NULL) {
                const sulfur_vec4f t = sulfur_mat4f_mul_vec(m, (sulfur_vec4f){tangents[i].x,tangents[i].y,tangents[i].z,0.f});
                tangent = sulfur_vec3f_add(tangent, sulfur_vec3f_scale((sulfur_vec3f){t.x,t.y,t.z}, influence.weight));
            }
            sum += influence.weight;
        }
        if (!isfinite(sum) || sum <= 0.f) return SULFUR_STATUS_INVALID_ARGUMENT;
        positions[i] = sulfur_vec3f_scale(position, 1.f / sum);
        if (normals != NULL) normals[i] = skin_direction(normal, normals[i]);
        if (tangents != NULL) tangents[i] = skin_direction(tangent, tangents[i]);
    }
    return SULFUR_STATUS_SUCCESS;
}

struct skin_work {
    const sulfur_scene_skin *skin;
    const sulfur_mat4f *palette;
    const sulfur_mat3f *normal_palette;
    sulfur_vec3f *positions, *normals, *tangents;
    atomic_int status;
};

static void skin_range(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    (void)worker;
    struct skin_work *work = user;
    const sulfur_status status = skin_vertices(work->skin, work->palette, work->normal_palette,
        first, end, work->positions, work->normals, work->tangents);
    if (status != SULFUR_STATUS_SUCCESS) atomic_store(&work->status, status);
}

sulfur_status sulfur_scene_deform_cpu(const sulfur_scene_instance *instance, uint32_t node,
    sulfur_vec3f *positions, sulfur_vec3f *normals, sulfur_vec3f *tangents, uint32_t capacity)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance, node);
    if (mesh == NULL || positions == NULL || mesh->geometry.positions == NULL ||
        (normals != NULL && mesh->geometry.normals == NULL) || (tangents != NULL && mesh->tangents == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint32_t count = mesh->geometry.vertex_count;
    if (count > capacity) return SULFUR_STATUS_INVALID_RANGE;
    memcpy(positions, mesh->geometry.positions, (size_t)count * sizeof(*positions));
    if (normals != NULL) memcpy(normals, mesh->geometry.normals, (size_t)count * sizeof(*normals));
    if (tangents != NULL) memcpy(tangents, mesh->tangents, (size_t)count * sizeof(*tangents));
    sulfur_status status = apply_morphs(instance, node, mesh, positions, normals, tangents,false);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (mesh->skin != NULL && mesh->skin->joint_count != 0U) {
        const uint32_t joints = mesh->skin->joint_count;
        sulfur_mat4f *palette = calloc(joints, sizeof(*palette));
        sulfur_mat3f *normal_palette = normals != NULL ? calloc(joints, sizeof(*normal_palette)) : NULL;
        if (palette == NULL || (normals != NULL && normal_palette == NULL)) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        } else {
            status = sulfur_scene_skin_palette(instance, node, palette, normal_palette, joints);
            if (status == SULFUR_STATUS_SUCCESS) {
                if (mesh->skin->first_influence == NULL ||
                    (mesh->skin->influence_count != 0U && mesh->skin->influences == NULL)) {
                    status = SULFUR_STATUS_INVALID_ARGUMENT;
                } else {
                    struct skin_work work = {mesh->skin, palette, normal_palette, positions, normals, tangents, 0};
                    atomic_init(&work.status, SULFUR_STATUS_SUCCESS);
                    const double per_influence = 32.0 + (normals != NULL ? 18.0 : 0) + (tangents != NULL ? 32.0 : 0);
                    (void)sulfur_scheduler_run_native(count, (double)mesh->skin->influence_count * per_influence,
                        skin_range, &work);
                    status = atomic_load(&work.status);
                }
            }
        }
        free(normal_palette);
        free(palette);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = apply_morphs(instance,node,mesh,positions,normals,tangents,true);
    if (normals != NULL) {
        for (uint32_t i = 0; i < count; ++i) normals[i] = skin_direction(normals[i], mesh->geometry.normals[i]);
    }
    if (tangents != NULL) {
        for (uint32_t i = 0; i < count; ++i) tangents[i] = skin_direction(tangents[i], mesh->tangents[i]);
    }
    return status;
}

sulfur_status sulfur_scene_deformed_bounds(const sulfur_scene_instance *instance,uint32_t node,sulfur_aabbd *bounds)
{
    const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,node);
    if (mesh == NULL || bounds == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (mesh->skin == NULL && mesh->morph_count == 0) return sulfur_scene_instance_get_bounds(instance,node,bounds);
    const uint32_t count = mesh->geometry.vertex_count;
    if (count == 0) return SULFUR_STATUS_INVALID_ARGUMENT;
    sulfur_vec3f *positions = calloc(count,sizeof(*positions));
    if (positions == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = sulfur_scene_deform_cpu(instance,node,positions,NULL,NULL,count);
    sulfur_mesh_bounds local;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_mesh_bounds_f32(positions,count,&local);
    free(positions);
    sulfur_mat4d world;
    if (status == SULFUR_STATUS_SUCCESS) status = sulfur_scene_instance_get_world_f64(instance,node,NULL,&world);
    if (status == SULFUR_STATUS_SUCCESS) {
        const sulfur_vec3f low = local.box.min, high = local.box.max;
        status = sulfur_aabb_transform_f64((sulfur_aabbd){{low.x,low.y,low.z},{high.x,high.y,high.z}},world,bounds);
    }
    return status;
}

sulfur_status sulfur_scene_deformed_visible_bounds(const sulfur_scene_instance *instance,sulfur_aabbd *bounds,bool *found)
{
    if (!sulfur_scene_instance_is_evaluated(instance) || bounds == NULL || found == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *bounds = (sulfur_aabbd){0};
    *found = false;
    const sulfur_scene_asset *scene = sulfur_scene_instance_get_asset(instance);
    for (uint32_t i = 0; i < scene->node_count; ++i) {
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(instance,i);
        bool visible;
        if (mesh == NULL || mesh->geometry.vertex_count == 0 ||
            sulfur_scene_instance_get_visible(instance,i,&visible) != SULFUR_STATUS_SUCCESS || !visible) continue;
        sulfur_aabbd node;
        const sulfur_status status = sulfur_scene_deformed_bounds(instance,i,&node);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (*found) {
            bounds->min = (sulfur_vec3d){fmin(bounds->min.x,node.min.x),fmin(bounds->min.y,node.min.y),fmin(bounds->min.z,node.min.z)};
            bounds->max = (sulfur_vec3d){fmax(bounds->max.x,node.max.x),fmax(bounds->max.y,node.max.y),fmax(bounds->max.z,node.max.z)};
        } else {
            *bounds = node;
            *found = true;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_interpolate_position(const sulfur_coordinate_system *system,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user, sulfur_vec3d *result)
{
    if (result == NULL || !(fraction >= 0.0 && fraction <= 1.0) ||
        policy < SULFUR_ANIMATION_COORDINATES_NATIVE || policy > SULFUR_ANIMATION_COORDINATES_CUSTOM) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t dimensions = sulfur_coordinate_dimensions(system);
    const size_t embedding = sulfur_coordinate_embedding_dimensions(system);
    if (dimensions < 2U || dimensions > 3U || embedding < 2U || embedding > 3U) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double a[] = {first.x, first.y, first.z}, b[] = {second.x, second.y, second.z};
    double value[3] = {0};
    sulfur_status status;
    if (policy == SULFUR_ANIMATION_COORDINATES_CUSTOM) {
        if (custom == NULL) {
            return SULFUR_STATUS_UNSUPPORTED;
        }
        sulfur_vec3d p;
        status = custom(first, second, fraction, &p, user);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        value[0] = p.x; value[1] = p.y; value[2] = p.z;
    } else if (policy == SULFUR_ANIMATION_COORDINATES_CARTESIAN ||
               policy == SULFUR_ANIMATION_COORDINATES_SPHERICAL_DIRECTION) {
        double x[3] = {0}, y[3] = {0};
        status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, a, x);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, b, y);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const sulfur_vec3d left = {x[0], x[1], x[2]}, right = {y[0], y[1], y[2]};
        sulfur_vec3d point = sulfur_vec3d_lerp(left, right, fraction);
        if (policy == SULFUR_ANIMATION_COORDINATES_SPHERICAL_DIRECTION && fraction > 0.0 && fraction < 1.0) {
            sulfur_vec3d u, v;
            if (sulfur_vec3d_normalize(left, &u) != SULFUR_STATUS_SUCCESS ||
                sulfur_vec3d_normalize(right, &v) != SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
            const sulfur_vec3d axis = sulfur_vec3d_cross(u, v);
            const double sine = sulfur_vec3d_length(axis), cosine = sulfur_vec3d_dot(u, v);
            if (sine == 0.0 && cosine < 0.0) {
                return SULFUR_STATUS_UNSUPPORTED;
            }
            sulfur_vec3d direction = u;
            if (sine != 0.0) {
                sulfur_quatd rotation;
                status = sulfur_quatd_from_axis_angle(axis, fraction * atan2(sine, cosine), &rotation);
                if (status == SULFUR_STATUS_SUCCESS) {
                    status = sulfur_quatd_rotate_vec3(rotation, u, &direction);
                }
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            const double radius = (1.0 - fraction) * sulfur_vec3d_length(left) + fraction * sulfur_vec3d_length(right);
            point = sulfur_vec3d_scale(direction, radius);
        }
        const double cartesian[] = {point.x, point.y, point.z};
        status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_INVERSE, cartesian, value);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    } else {
        for (size_t i = 0U; i < dimensions; ++i) {
            if (!isfinite(a[i]) || !isfinite(b[i])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            double period = 0.0;
            if (policy == SULFUR_ANIMATION_COORDINATES_PERIODIC) {
                status = sulfur_coordinate_period(system, i, &period);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
            }
            value[i] = period > 0.0
                ? remainder(remainder(a[i], period) + fraction * remainder(remainder(b[i], period) - remainder(a[i], period), period), period)
                : (1.0 - fraction) * a[i] + fraction * b[i];
        }
    }
    double checked[3];
    status = sulfur_coordinate_evaluate_f64(system, SULFUR_COORDINATE_FORWARD, value, checked);
    if (status == SULFUR_STATUS_SUCCESS) {
        *result = (sulfur_vec3d){value[0], value[1], value[2]};
    }
    return status;
}

static sulfur_status apply_position(sulfur_scene_instance *instance, uint32_t index, bool shared,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user)
{
    sulfur_scene_placement placement;
    sulfur_status status = shared ? sulfur_scene_instance_get_definition_placement(instance, index, &placement) :
        sulfur_scene_instance_get_placement(instance, index, &placement);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    const sulfur_coordinate_system *system = sulfur_scene_placement_system(sulfur_scene_instance_get_asset(instance), &placement);
    status = sulfur_animation_interpolate_position(system, policy, first, second, fraction, custom, user, &placement.position);
    if (status == SULFUR_STATUS_SUCCESS) {
        placement.enabled = true;
        status = shared ? sulfur_scene_instance_set_definition_placement(instance, index, &placement) :
            sulfur_scene_instance_set_placement(instance, index, &placement);
    }
    return status;
}

sulfur_status sulfur_animation_apply_position(sulfur_scene_instance *instance, uint32_t node,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user)
{
    return apply_position(instance, node, false, policy, first, second, fraction, custom, user);
}

sulfur_status sulfur_animation_apply_definition_position(sulfur_scene_instance *instance, uint32_t definition,
    sulfur_animation_coordinates policy, sulfur_vec3d first, sulfur_vec3d second, double fraction,
    sulfur_animation_coordinate_function custom, void *user)
{
    return apply_position(instance, definition, true, policy, first, second, fraction, custom, user);
}

enum { TIME_MAX_BOUNDARIES = 8, TIME_MAX_EVENTS = 64 };

struct time_sensor {
    sulfur_time_sensor_state state;
    double cursor, cycle_start, elapsed_base, paused_at, handled_pause;
    double phase, phase_start;
    uint32_t definition;
    bool armed, new_occurrence;
};

struct time_workspace {
    uint32_t count;
    uint64_t structure_revision;
    double time;
    bool initialized, processing;
    struct time_sensor sensors[];
};

struct time_emission {
    sulfur_time_sensor_event *events;
    uint32_t count, capacity, sensor;
};

sulfur_time_sensor_inputs sulfur_time_sensor_default_inputs(void)
{
    return (sulfur_time_sensor_inputs){.cycle_interval = 1,.enabled = true};
}

static bool time_inputs_valid(sulfur_time_sensor_inputs inputs)
{
    return isfinite(inputs.cycle_interval) && inputs.cycle_interval > 0 && isfinite(inputs.start_time) &&
        isfinite(inputs.stop_time) && isfinite(inputs.pause_time) && isfinite(inputs.resume_time);
}

static bool same_time_sensor(const sulfur_scene_node *a, const sulfur_scene_node *b)
{
    return (a->definition != NULL && a->definition == b->definition) ||
        (a->shared_time_sensor_source && b->shared_time_sensor_source && a->id == b->id);
}

static uint32_t time_occurrence(const sulfur_scene_asset *asset,const struct time_sensor *sensor)
{
    const uint32_t old = sensor->state.occurrence;
    if (sulfur_scene_occurrence_exists(asset,old) && asset->nodes[old].time_sensor != NULL) return old;
    uint32_t occurrence = sulfur_scene_next_occurrence(asset,sensor->definition,UINT32_MAX);
    if (occurrence != UINT32_MAX) return occurrence;
    if (sensor->definition == UINT32_MAX) return UINT32_MAX;
    const sulfur_scene_node *definition = sulfur_scene_get_definition(asset->native_scene,sensor->definition);
    if (definition == NULL || !definition->shared_time_sensor_source) return UINT32_MAX;
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        const sulfur_scene_node *node = &asset->nodes[i];
        if (node->time_sensor != NULL && same_time_sensor(node,definition)) return i;
    }
    return UINT32_MAX;
}

sulfur_status sulfur_time_sensors_prepare(sulfur_scene_instance *instance, uint32_t *count)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (asset == NULL || count == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    const uint64_t revision = sulfur_scene_instance_structure_revision(instance);
    if (workspace != NULL && revision == workspace->structure_revision) {
        *count = workspace->count;
        return SULFUR_STATUS_SUCCESS;
    }
    if (workspace != NULL && workspace->processing) return SULFUR_STATUS_RESOURCE_BUSY;
    uint32_t representatives[SULFUR_TIME_SENSOR_MAX_COUNT];
    const uint32_t prior = workspace != NULL ? workspace->count : 0;
    uint32_t found = prior;
    for (uint32_t i = 0; i < prior; ++i) representatives[i] = time_occurrence(asset,&workspace->sensors[i]);
    for (uint32_t i = 0; i < asset->node_count; ++i) {
        const sulfur_scene_node *node = &asset->nodes[i];
        if (node->time_sensor == NULL || !sulfur_scene_occurrence_exists(asset,i)) continue;
        if (!time_inputs_valid(*node->time_sensor)) return SULFUR_STATUS_INVALID_ARGUMENT;
        uint32_t j = 0;
        for (; j < found; ++j) {
            if (representatives[j] != UINT32_MAX && same_time_sensor(node,&asset->nodes[representatives[j]])) break;
            if (representatives[j] == UINT32_MAX && j < prior) {
                const struct time_sensor *old = &workspace->sensors[j];
                const sulfur_scene_node *definition = sulfur_scene_get_definition(asset->native_scene,old->definition);
                if (definition != NULL && (definition == node->definition || same_time_sensor(node,definition))) {
                    representatives[j] = i;
                    break;
                }
            }
        }
        if (j < found) continue;
        if (found == SULFUR_TIME_SENSOR_MAX_COUNT) return SULFUR_STATUS_INVALID_RANGE;
        representatives[found++] = i;
    }
    struct time_workspace *updated = calloc(1,sizeof(*updated)+(size_t)found*sizeof(*updated->sensors));
    if (updated == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (workspace != NULL) {
        updated->time = workspace->time;
        updated->initialized = workspace->initialized;
    }
    updated->count = found;
    updated->structure_revision = revision;
    for (uint32_t i = 0; i < found; ++i) {
        const uint32_t occurrence = representatives[i];
        struct time_sensor *sensor = &updated->sensors[i];
        if (i < prior) *sensor = workspace->sensors[i];
        if (occurrence == UINT32_MAX) {
            sensor->state.occurrence = UINT32_MAX;
            sensor->state.name = sensor->state.description = NULL;
            sensor->state.active = sensor->state.paused = sensor->armed = false;
            continue;
        }
        const sulfur_scene_node *node = &asset->nodes[occurrence];
        if (i >= prior || sensor->state.occurrence == UINT32_MAX) {
            const sulfur_time_sensor_inputs inputs = *node->time_sensor;
            *sensor = (struct time_sensor){.state.inputs = inputs,.new_occurrence = true,
                .armed = inputs.loop || inputs.start_time != 0,.handled_pause = -INFINITY};
        }
        sensor->state.occurrence = occurrence;
        sensor->state.name = node->name;
        sensor->state.description = node->time_sensor_description;
        sensor->state.source_id = node->id;
        sensor->definition = UINT32_MAX;
        (void)sulfur_scene_get_occurrence_definition(asset,occurrence,&sensor->definition);
    }
    free(workspace);
    sulfur_scene_set_time_workspace(instance,updated);
    *count = found;
    return SULFUR_STATUS_SUCCESS;
}

static void time_event(struct time_emission *out, sulfur_time_sensor_output output, double timestamp,
    sulfur_time_sensor_value value)
{
    if (out->count < out->capacity) {
        out->events[out->count++] = (sulfur_time_sensor_event){out->sensor,output,timestamp,value};
    }
}

static void time_sample(struct time_sensor *sensor, double time, float fraction, struct time_emission *out)
{
    sensor->state.time = time;
    sensor->state.fraction = fraction;
    time_event(out,SULFUR_TIME_ABSOLUTE,time,(sulfur_time_sensor_value){.seconds = time});
    time_event(out,SULFUR_TIME_FRACTION,time,(sulfur_time_sensor_value){.fraction = fraction});
    time_event(out,SULFUR_TIME_ELAPSED,time,(sulfur_time_sensor_value){.seconds = sensor->state.elapsed});
}

static void time_cycle(struct time_sensor *sensor, double timestamp, double beginning, struct time_emission *out)
{
    sensor->state.cycle_time = beginning;
    time_event(out,SULFUR_TIME_CYCLE,timestamp,(sulfur_time_sensor_value){.seconds = beginning});
}

static void time_deactivate(struct time_sensor *sensor, double time, struct time_emission *out)
{
    if (sensor->state.paused) {
        sensor->state.paused = false;
        time_event(out,SULFUR_TIME_IS_PAUSED,time,(sulfur_time_sensor_value){.boolean = false});
    }
    sensor->state.active = false;
    sensor->armed = false;
    time_event(out,SULFUR_TIME_IS_ACTIVE,time,(sulfur_time_sensor_value){.boolean = false});
}

static double time_stop(const struct time_sensor *sensor)
{
    const sulfur_time_sensor_inputs inputs = sensor->state.inputs;
    return inputs.stop_time > inputs.start_time ? inputs.stop_time : INFINITY;
}

static double time_pause(const struct time_sensor *sensor)
{
    const sulfur_time_sensor_inputs inputs = sensor->state.inputs;
    return inputs.pause_time > inputs.resume_time && inputs.pause_time > sensor->handled_pause ?
        fmax(sensor->cursor,inputs.pause_time) : INFINITY;
}

static double time_resume(const struct time_sensor *sensor)
{
    const sulfur_time_sensor_inputs inputs = sensor->state.inputs;
    return inputs.resume_time > sensor->handled_pause ? fmax(sensor->cursor,inputs.resume_time) : INFINITY;
}

static long double time_completed_cycles(const struct time_sensor *sensor, double timestamp)
{
    const long double interval = sensor->state.inputs.cycle_interval;
    const long double offset = (long double)timestamp - sensor->phase_start + sensor->phase;
    const long double cycles = floorl(fmaxl(0,offset)/interval);
    const double next = (double)((long double)sensor->phase_start+(cycles+1)*interval-sensor->phase);
    return next <= timestamp ? cycles+1 : cycles;
}

static void time_run_segment(struct time_sensor *sensor, double end, struct time_emission *out)
{
    const double interval = sensor->state.inputs.cycle_interval;
    const long double progressed = fmaxl(0,(long double)end - sensor->phase_start + sensor->phase);
    const long double cycles = time_completed_cycles(sensor,end);
    const long double prior = time_completed_cycles(sensor,sensor->cursor);
    const double last_boundary = (double)((long double)sensor->phase_start + cycles*interval - sensor->phase);
    const double remaining = last_boundary == end ? 0 : (double)fmodl(progressed,interval);
    const long double next = prior + 1;
    const unsigned emit_count = (unsigned)fmaxl(0,fminl(TIME_MAX_BOUNDARIES,cycles - prior));
    for (unsigned i = 0; i < emit_count; ++i) {
        const long double cycle = i + 1 == emit_count ? cycles : next + i;
        const double boundary = fmax(sensor->cursor,(double)((long double)sensor->phase_start + cycle*interval - sensor->phase));
        sensor->state.elapsed = sensor->elapsed_base + (boundary-sensor->cycle_start);
        time_sample(sensor,boundary,1,out);
        if (!sensor->state.inputs.loop || boundary >= time_stop(sensor)) {
            sensor->cursor = boundary;
            time_deactivate(sensor,boundary,out);
            return;
        }
        time_cycle(sensor,boundary,boundary,out);
    }
    if (end > sensor->cursor && (remaining != 0 || emit_count == 0)) {
        sulfur_animation_playback playback = {.speed = 1};
        (void)sulfur_animation_playback_advance(&(sulfur_animation_clip){.end = interval},remaining,&playback);
        sensor->state.elapsed = sensor->elapsed_base + (end-sensor->cycle_start);
        time_sample(sensor,end,(float)(playback.time/interval),out);
    }
    sensor->cursor = end;
}

static void time_advance(struct time_sensor *sensor, double now, struct time_emission *out)
{
    if (!sensor->state.inputs.enabled || (!sensor->state.active && !sensor->armed)) return;
    const sulfur_time_sensor_inputs inputs = sensor->state.inputs;
    if (!sensor->state.active) {
        if (now < inputs.start_time) return;
        sensor->state.active = true;
        sensor->state.paused = false;
        sensor->state.elapsed = 0;
        sensor->elapsed_base = 0;
        sensor->phase = 0;
        sensor->phase_start = sensor->cycle_start = sensor->cursor = inputs.start_time;
        sensor->handled_pause = -INFINITY;
        time_event(out,SULFUR_TIME_IS_ACTIVE,sensor->cursor,(sulfur_time_sensor_value){.boolean = true});
        time_cycle(sensor,sensor->cursor,sensor->cursor,out);
        time_sample(sensor,sensor->cursor,0,out);
    }
    while (sensor->state.active) {
        const bool paused = sensor->state.paused;
        const double change = paused ? time_resume(sensor) : time_pause(sensor);
        const double stop = fmax(sensor->cursor,time_stop(sensor));
        const double point = fmin(now,fmin(change,stop));
        if (!paused) time_run_segment(sensor,point,out);
        else sensor->cursor = point;
        if (!sensor->state.active) break;
        if (point == stop) {
            if (sensor->state.time != point) time_sample(sensor,point,sensor->state.fraction,out);
            time_deactivate(sensor,point,out);
            break;
        }
        if (point != change) break;
        sensor->state.paused = !paused;
        time_event(out,SULFUR_TIME_IS_PAUSED,point,(sulfur_time_sensor_value){.boolean = !paused});
        if (paused) {
            sensor->phase_start += point - sensor->paused_at;
            sensor->cycle_start = point;
            sensor->elapsed_base = sensor->state.elapsed;
            time_sample(sensor,point,sensor->state.fraction,out);
        } else {
            sensor->handled_pause = inputs.pause_time;
            sensor->paused_at = point;
        }
        if (point == now) break;
    }
}

struct time_ordered_event {
    sulfur_time_sensor_event event;
    uint32_t order;
};

static int ordered_time_compare(const void *left, const void *right)
{
    const struct time_ordered_event *a = left, *b = right;
    if (a->event.timestamp != b->event.timestamp) return a->event.timestamp < b->event.timestamp ? -1 : 1;
    return a->order < b->order ? -1 : a->order > b->order;
}

sulfur_status sulfur_time_sensors_step(sulfur_scene_instance *instance, double simulation_time,
    sulfur_time_sensor_emit emit, void *user)
{
    if (!isfinite(simulation_time)) return SULFUR_STATUS_INVALID_ARGUMENT;
    uint32_t count;
    sulfur_status status = sulfur_time_sensors_prepare(instance,&count);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    if (workspace->processing || (workspace->initialized && simulation_time < workspace->time)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    struct time_ordered_event *ordered = emit != NULL && count != 0 ?
        malloc((size_t)count*TIME_MAX_EVENTS*sizeof(*ordered)) : NULL;
    if (emit != NULL && count != 0 && ordered == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    unsigned used = 0;
    for (uint32_t i = 0; i < count; ++i) {
        struct time_sensor *sensor = &workspace->sensors[i];
        if (sensor->state.occurrence == UINT32_MAX) continue;
        sulfur_time_sensor_event events[TIME_MAX_EVENTS];
        struct time_emission out = {events,0,emit != NULL ? TIME_MAX_EVENTS : 0,i};
        if ((!workspace->initialized || sensor->new_occurrence) && sensor->state.inputs.start_time < simulation_time) {
            time_advance(sensor,simulation_time,&(struct time_emission){0});
            if (sensor->state.active) {
                sensor->state.elapsed = sensor->elapsed_base = 0;
                sensor->cycle_start = simulation_time;
                time_event(&out,SULFUR_TIME_IS_ACTIVE,simulation_time,(sulfur_time_sensor_value){.boolean = true});
                time_cycle(sensor,simulation_time,sensor->state.cycle_time,&out);
                time_sample(sensor,simulation_time,sensor->state.fraction,&out);
                if (sensor->state.paused) {
                    time_event(&out,SULFUR_TIME_IS_PAUSED,simulation_time,(sulfur_time_sensor_value){.boolean = true});
                }
            }
        } else {
            time_advance(sensor,simulation_time,&out);
        }
        sensor->new_occurrence = false;
        for (unsigned j = 0; j < out.count; ++j) {
            ordered[used] = (struct time_ordered_event){events[j],used};
            ++used;
        }
    }
    workspace->time = simulation_time;
    workspace->initialized = true;
    if (used > 1) qsort(ordered,used,sizeof(*ordered),ordered_time_compare);
    workspace->processing = true;
    for (unsigned i = 0; i < used; ++i) {
        const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
        if (time_occurrence(asset,&workspace->sensors[ordered[i].event.sensor]) != UINT32_MAX) emit(&ordered[i].event,user);
    }
    workspace->processing = false;
    free(ordered);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_time_sensor_find(const sulfur_scene_instance *instance, uint32_t occurrence, uint32_t *sensor)
{
    const struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (workspace == NULL || sensor == NULL || !sulfur_scene_occurrence_exists(asset,occurrence) ||
        asset->nodes[occurrence].time_sensor == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < workspace->count; ++i) {
        const uint32_t original = time_occurrence(asset,&workspace->sensors[i]);
        if (original == occurrence || (original != UINT32_MAX &&
            same_time_sensor(&asset->nodes[occurrence],&asset->nodes[original]))) {
            *sensor = i;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    return SULFUR_STATUS_INVALID_ARGUMENT;
}

sulfur_status sulfur_time_sensor_get(const sulfur_scene_instance *instance, uint32_t sensor, sulfur_time_sensor_state *state)
{
    const struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    if (workspace == NULL || state == NULL || sensor >= workspace->count) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    const uint32_t occurrence = time_occurrence(asset,&workspace->sensors[sensor]);
    if (occurrence == UINT32_MAX) return SULFUR_STATUS_INVALID_ARGUMENT;
    *state = workspace->sensors[sensor].state;
    state->occurrence = occurrence;
    state->name = asset->nodes[occurrence].name;
    state->description = asset->nodes[occurrence].time_sensor_description;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_time_sensor_set(sulfur_scene_instance *instance, uint32_t index, sulfur_time_sensor_input input,
    sulfur_time_sensor_value value, sulfur_time_sensor_emit emit, void *user, bool *accepted)
{
    struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    if (workspace == NULL || !workspace->initialized || workspace->processing || index >= workspace->count ||
        (unsigned)input > SULFUR_TIME_LOOP || accepted == NULL ||
        (input <= SULFUR_TIME_RESUME && !isfinite(value.seconds)) ||
        (input == SULFUR_TIME_CYCLE_INTERVAL && value.seconds <= 0)) return SULFUR_STATUS_INVALID_ARGUMENT;
    *accepted = false;
    struct time_sensor *sensor = &workspace->sensors[index];
    sulfur_time_sensor_inputs *inputs = &sensor->state.inputs;
    sulfur_time_sensor_event events[TIME_MAX_EVENTS];
    struct time_emission out = {events,0,emit != NULL ? TIME_MAX_EVENTS : 0,index};
    const double now = workspace->time;
    if (time_occurrence(sulfur_scene_instance_get_asset(instance),sensor) == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (sensor->state.active && (input == SULFUR_TIME_START ||
        (input == SULFUR_TIME_STOP && value.seconds <= inputs->start_time))) return SULFUR_STATUS_SUCCESS;

    switch (input) {
    case SULFUR_TIME_CYCLE_INTERVAL:
        if (sensor->state.active && inputs->cycle_interval != value.seconds) {
            const double current = sensor->state.paused ? sensor->paused_at : now;
            const double position = (double)fmodl((long double)current-sensor->phase_start+sensor->phase,inputs->cycle_interval);
            sensor->phase_start = current;
            sensor->phase = position < value.seconds ? position/inputs->cycle_interval*value.seconds : 0;
            if (position >= value.seconds) {
                time_sample(sensor,now,1,&out);
                if (inputs->loop) time_cycle(sensor,now,now,&out);
                else time_deactivate(sensor,now,&out);
            }
        }
        inputs->cycle_interval = value.seconds;
        break;
    case SULFUR_TIME_START:
        inputs->start_time = value.seconds;
        sensor->armed = true;
        break;
    case SULFUR_TIME_STOP:
        inputs->stop_time = value.seconds;
        if (sensor->state.active && value.seconds <= now) {
            time_sample(sensor,now,sensor->state.fraction,&out);
            time_deactivate(sensor,now,&out);
        }
        break;
    case SULFUR_TIME_PAUSE: inputs->pause_time = value.seconds; break;
    case SULFUR_TIME_RESUME: inputs->resume_time = value.seconds; break;
    case SULFUR_TIME_ENABLED:
        if (inputs->enabled != value.boolean) {
            if (!value.boolean && sensor->state.active) {
                time_sample(sensor,now,sensor->state.fraction,&out);
                time_deactivate(sensor,now,&out);
            } else if (value.boolean) {
                sensor->armed |= inputs->loop && time_stop(sensor) > now;
            }
            inputs->enabled = value.boolean;
        }
        break;
    case SULFUR_TIME_LOOP:
        inputs->loop = value.boolean;
        if (value.boolean && !sensor->state.active && time_stop(sensor) > now) sensor->armed = true;
        break;
    }
    if (!sensor->state.active && sensor->armed && inputs->start_time < now) {
        time_advance(sensor,now,&(struct time_emission){0});
        if (sensor->state.active) {
            sensor->state.elapsed = sensor->elapsed_base = 0;
            sensor->cycle_start = now;
            time_event(&out,SULFUR_TIME_IS_ACTIVE,now,(sulfur_time_sensor_value){.boolean = true});
            time_cycle(sensor,now,sensor->state.cycle_time,&out);
            time_sample(sensor,now,sensor->state.fraction,&out);
        }
    } else {
        time_advance(sensor,now,&out);
    }
    *accepted = true;
    workspace->processing = true;
    for (unsigned i = 0; i < out.count; ++i) emit(&events[i],user);
    workspace->processing = false;
    return SULFUR_STATUS_SUCCESS;
}

double sulfur_time_sensors_deadline(const sulfur_scene_instance *instance, double sample_period)
{
    const struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    if (workspace == NULL || !workspace->initialized || !isfinite(sample_period) || sample_period <= 0) return INFINITY;
    const double now = workspace->time;
    double deadline = INFINITY;
    for (uint32_t i = 0; i < workspace->count; ++i) {
        const struct time_sensor *sensor = &workspace->sensors[i];
        if (!sensor->state.inputs.enabled ||
            time_occurrence(sulfur_scene_instance_get_asset(instance),sensor) == UINT32_MAX) continue;
        if (sensor->state.active) {
            double change = sensor->state.paused ? time_resume(sensor) : fmin(time_pause(sensor),now+sample_period);
            if (!sensor->state.paused) {
                const double interval = sensor->state.inputs.cycle_interval;
                const long double offset = (long double)now - sensor->phase_start + sensor->phase;
                const double remaining = interval - (double)fmodl(offset,interval);
                change = fmin(change,now + remaining);
            }
            deadline = fmin(deadline,fmin(time_stop(sensor),change));
        } else if (sensor->armed) {
            deadline = fmin(deadline,sensor->state.inputs.start_time);
        }
    }
    return deadline;
}

enum { INTERPOLATOR_KEYS = 65536, INTERPOLATOR_VALUES = 4194304, INTERPOLATOR_TUPLES = 1048576 };

struct sulfur_animation_interpolator {
    sulfur_animation_interpolator_description description;
    uint32_t tuples;
    double length;
    double data[];
};

static bool interpolator_finite(const double *values, size_t count, double minimum, double maximum)
{
    if (count != 0 && values == NULL) {
        return false;
    }
    for (size_t i = 0; i < count; ++i) {
        if (!isfinite(values[i]) || values[i] < minimum || values[i] > maximum) {
            return false;
        }
    }
    return true;
}

static sulfur_vec3d animation_vec3(const double *values)
{
    return (sulfur_vec3d){values[0],values[1],values[2]};
}

static sulfur_quatd animation_quat(const double *values)
{
    return (sulfur_quatd){values[0],values[1],values[2],values[3]};
}

static double quaternion_dot(sulfur_quatd a, sulfur_quatd b)
{
    return a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w;
}

static double array_distance(const double *a, const double *b, unsigned count)
{
    double length = 0;
    for (unsigned i = 0; i < count; ++i) {
        length = hypot(length,a[i]-b[i]);
    }
    return length;
}

static sulfur_status create_interpolator(const sulfur_animation_interpolator_description *description,
    double radians_per_unit, sulfur_animation_interpolator **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (description == NULL || (unsigned)description->mode > SULFUR_ANIMATION_INTERPOLATE_EASE ||
        description->components == 0 || description->components > 4) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_animation_interpolator_description d = *description;
    const bool rotation = d.mode == SULFUR_ANIMATION_INTERPOLATE_ROTATION || d.mode == SULFUR_ANIMATION_INTERPOLATE_SQUAD;
    const bool axis_angle = radians_per_unit != 0;
    const bool normal = d.mode == SULFUR_ANIMATION_INTERPOLATE_NORMALS;
    const bool color = d.mode == SULFUR_ANIMATION_INTERPOLATE_COLOR;
    const bool easing = d.mode == SULFUR_ANIMATION_INTERPOLATE_EASE;
    const bool spline = d.mode == SULFUR_ANIMATION_INTERPOLATE_SPLINE;
    if (d.key_count > INTERPOLATOR_KEYS || d.value_count > INTERPOLATOR_VALUES ||
        d.velocity_count > INTERPOLATOR_KEYS) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const uint32_t tuples = d.key_count == 0 ? 0 : d.value_count/d.key_count;
    if ((axis_angle && !rotation) || (rotation && d.components != 4) || ((normal || color) && d.components != 3) ||
        (easing && d.components != 2) || (!rotation && !normal && !color && !easing && d.components > 3) ||
        (d.key_count == 0 ? d.value_count != 0 : d.value_count % d.key_count != 0) ||
        ((d.mode != SULFUR_ANIMATION_INTERPOLATE_LINEAR && !normal) && d.key_count != 0 && tuples != 1) ||
        (d.key_count != 0 && tuples == 0) || (!spline && d.velocity_count != 0) ||
        (d.key_count == 0 && d.velocity_count != 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (tuples > INTERPOLATOR_TUPLES) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const size_t values = (size_t)d.value_count*d.components;
    const size_t velocities = (size_t)d.velocity_count*d.components;
    const double maximum_value = axis_angle ? DBL_MAX : color || easing ? 1 : FLT_MAX;
    if (!interpolator_finite(d.keys,d.key_count,-DBL_MAX/4,DBL_MAX/4) ||
        !interpolator_finite(d.values,values,color || easing ? 0 : -maximum_value,maximum_value) ||
        !interpolator_finite(d.velocities,velocities,-FLT_MAX,FLT_MAX)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t i = 1; i < d.key_count; ++i) {
        if (d.keys[i] < d.keys[i-1]) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_animation_interpolator *interpolator = malloc(sizeof(*interpolator) +
        ((size_t)d.key_count+values+velocities)*sizeof(double));
    if (interpolator == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    *interpolator = (sulfur_animation_interpolator){.tuples = tuples};
    double *key_storage = interpolator->data, *value_storage = key_storage+d.key_count;
    double *velocity_storage = value_storage+values;
    if (d.key_count != 0) {
        memcpy(key_storage,d.keys,d.key_count*sizeof(double));
        memcpy(value_storage,d.values,values*sizeof(double));
    }
    if (velocities != 0) {
        memcpy(velocity_storage,d.velocities,velocities*sizeof(double));
    }
    d.keys = key_storage;
    d.values = value_storage;
    d.velocities = velocity_storage;
    if (normal || rotation) {
        for (uint32_t i = 0; i < d.value_count; ++i) {
            double *value = value_storage+(size_t)i*d.components;
            sulfur_status status;
            if (normal) {
                sulfur_vec3d unit;
                status = sulfur_vec3d_normalize(animation_vec3(value),&unit);
                if (status == SULFUR_STATUS_SUCCESS) {
                    memcpy(value,(double[]){unit.x,unit.y,unit.z},3*sizeof(double));
                }
            } else {
                sulfur_quatd quaternion = animation_quat(value);
                if (axis_angle) {
                    const double radians = value[3] * radians_per_unit;
                    quaternion = sulfur_quatd_identity();
                    if (!isfinite(radians) || (radians != 0 &&
                        sulfur_quatd_from_axis_angle(animation_vec3(value), radians, &quaternion) != SULFUR_STATUS_SUCCESS)) {
                        free(interpolator);
                        return SULFUR_STATUS_INVALID_ARGUMENT;
                    }
                }
                sulfur_quatd unit;
                status = sulfur_quatd_normalize(quaternion,&unit);
                if (status == SULFUR_STATUS_SUCCESS) {
                    memcpy(value,(double[]){unit.x,unit.y,unit.z,unit.w},4*sizeof(double));
                }
            }
            if (status != SULFUR_STATUS_SUCCESS) {
                free(interpolator);
                return status;
            }
        }
    }
    if (d.normalize_velocity && (spline || d.mode == SULFUR_ANIMATION_INTERPOLATE_SQUAD)) {
        for (uint32_t i = 1; i < d.key_count; ++i) {
            const double *a = d.values+(size_t)(i-1)*d.components, *b = a+d.components;
            interpolator->length += rotation ? acos(fmin(1,fabs(quaternion_dot(animation_quat(a),animation_quat(b))))) :
                array_distance(a,b,d.components);
        }
    }
    if (spline && d.closed) {
        d.closed = d.key_count > 2 && array_distance(d.values,d.values+(size_t)(d.key_count-1)*d.components,d.components) == 0;
    }
    interpolator->description = d;
    *out = interpolator;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_interpolator_create(const sulfur_animation_interpolator_description *description,
    sulfur_animation_interpolator **out)
{
    return create_interpolator(description, 0, out);
}

sulfur_status sulfur_animation_interpolator_create_axis_angle(const sulfur_animation_interpolator_description *description,
    double radians_per_unit, sulfur_animation_interpolator **out)
{
    if (!(radians_per_unit > 0 && isfinite(radians_per_unit))) {
        if (out != NULL) *out = NULL;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return create_interpolator(description, radians_per_unit, out);
}

void sulfur_animation_interpolator_destroy(sulfur_animation_interpolator *interpolator)
{
    free(interpolator);
}

size_t sulfur_animation_interpolator_output_size(const sulfur_animation_interpolator *interpolator)
{
    if (interpolator == NULL || interpolator->description.key_count == 0) {
        return 0;
    }
    const sulfur_animation_interpolator_description *d = &interpolator->description;
    return d->mode == SULFUR_ANIMATION_INTERPOLATE_EASE ? 1 : (size_t)interpolator->tuples*d->components;
}

sulfur_status sulfur_animation_rgb_to_hsv(sulfur_vec3d rgb, sulfur_vec3d *hsv)
{
    if (hsv == NULL || !interpolator_finite((double[]){rgb.x,rgb.y,rgb.z},3,0,1)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double high = fmax(rgb.x,fmax(rgb.y,rgb.z));
    const double range = high-fmin(rgb.x,fmin(rgb.y,rgb.z));
    double hue = 0;
    if (range > 0) {
        if (high == rgb.x) {
            hue = (rgb.y-rgb.z)/range;
        } else if (high == rgb.y) {
            hue = 2+(rgb.z-rgb.x)/range;
        } else {
            hue = 4+(rgb.x-rgb.y)/range;
        }
        hue /= 6;
        hue -= floor(hue);
    }
    *hsv = (sulfur_vec3d){hue,high == 0 ? 0 : range/high,high};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_hsv_to_rgb(sulfur_vec3d hsv, sulfur_vec3d *rgb)
{
    if (rgb == NULL || !isfinite(hsv.x) || !interpolator_finite((double[]){hsv.y,hsv.z},2,0,1)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const double h = 6*(hsv.x-floor(hsv.x)), c = hsv.y*hsv.z;
    double values[3];
    for (unsigned i = 0; i < 3; ++i) {
        const double sector = fmod(h+(double[]){5,3,1}[i],6);
        values[i] = hsv.z - c*fmax(0,fmin(1,fmin(sector,4-sector)));
    }
    *rgb = (sulfur_vec3d){values[0],values[1],values[2]};
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_vec3d direction_perpendicular(sulfur_vec3d direction)
{
    const double x = fabs(direction.x), y = fabs(direction.y), z = fabs(direction.z);
    const sulfur_vec3d axis = x <= y && x <= z ? (sulfur_vec3d){1,0,0} :
        y <= z ? (sulfur_vec3d){0,1,0} : (sulfur_vec3d){0,0,1};
    sulfur_vec3d perpendicular = sulfur_vec3d_cross(direction,axis);
    (void)sulfur_vec3d_normalize(perpendicular,&perpendicular);
    return perpendicular;
}

sulfur_status sulfur_animation_direction_slerp(sulfur_vec3d a, sulfur_vec3d b, double fraction, sulfur_vec3d *out)
{
    if (out == NULL || !(fraction >= 0 && fraction <= 1) ||
        sulfur_vec3d_normalize(a,&a) != SULFUR_STATUS_SUCCESS || sulfur_vec3d_normalize(b,&b) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (fraction == 0 || fraction == 1) {
        *out = fraction == 0 ? a : b;
        return SULFUR_STATUS_SUCCESS;
    }
    const double dot = fmax(-1,fmin(1,sulfur_vec3d_dot(a,b)));
    const sulfur_vec3d projection = sulfur_vec3d_sub(b,sulfur_vec3d_scale(a,dot));
    const double sine = sulfur_vec3d_length(projection);
    if (sine < 1e-12 && dot >= 0) {
        return sulfur_vec3d_normalize(sulfur_vec3d_add(sulfur_vec3d_scale(a,1-fraction),
            sulfur_vec3d_scale(b,fraction)),out);
    }
    const sulfur_vec3d tangent = sine < 1e-12 ? direction_perpendicular(a) : sulfur_vec3d_scale(projection,1/sine);
    const double angle = atan2(sine,dot)*fraction;
    return sulfur_vec3d_normalize(sulfur_vec3d_add(sulfur_vec3d_scale(a,cos(angle)),
        sulfur_vec3d_scale(tangent,sin(angle))),out);
}

sulfur_status sulfur_animation_direction_rotation(sulfur_vec3d from, sulfur_vec3d to, sulfur_quatd *rotation)
{
    if (rotation == NULL || sulfur_vec3d_normalize(from,&from) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_normalize(to,&to) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d axis = sulfur_vec3d_cross(from,to);
    const double sine = sulfur_vec3d_length(axis), cosine = sulfur_vec3d_dot(from,to);
    if (sine < 1e-12 && cosine >= 0) {
        *rotation = (sulfur_quatd){0,0,0,1};
        return SULFUR_STATUS_SUCCESS;
    }
    if (sine < 1e-12) {
        axis = direction_perpendicular(from);
    }
    return sulfur_quatd_from_axis_angle(axis,atan2(sine,cosine),rotation);
}

struct interpolator_segment {
    uint32_t first, second;
    double fraction;
};

static struct interpolator_segment interpolator_segment(const sulfur_animation_interpolator_description *d, double time)
{
    const uint32_t next = animation_upper_key(d->keys,sizeof(*d->keys),d->key_count,time);
    if (next == 0 || next == d->key_count || time == d->keys[next-1]) {
        const uint32_t at = next == 0 ? 0 : next-1;
        return (struct interpolator_segment){at,at,0};
    }
    const uint32_t previous = next-1;
    return (struct interpolator_segment){previous,next,(time-d->keys[previous])/(d->keys[next]-d->keys[previous])};
}

static void spline_velocity(const sulfur_animation_interpolator *sampler, uint32_t index, bool outgoing, double *result)
{
    const sulfur_animation_interpolator_description *d = &sampler->description;
    const uint32_t last = d->key_count-1;
    const unsigned width = d->components;
    const bool first = index == 0, final = index == last;
    const bool endpoint = !d->closed && (first || final);
    const uint32_t previous = first ? last-1 : index-1, next = final ? 1 : index+1;
    const double before = first ? d->keys[last]-d->keys[previous] : d->keys[index]-d->keys[previous];
    const double after = final ? d->keys[next]-d->keys[0] : d->keys[next]-d->keys[index];
    const uint32_t authored = d->velocity_count == d->key_count ? index :
        d->velocity_count == 2 && (first || final) ? (final ? 1U : 0U) : UINT32_MAX;
    double factor = endpoint ? 1 : before > 0 && after > 0 ? 2*(outgoing ? before : after)/(before+after) : 0;
    if (authored != UINT32_MAX) {
        const double *value = d->velocities+(size_t)authored*width;
        if (d->normalize_velocity) {
            const double magnitude = array_distance(value,(double[]){0,0,0},width);
            factor *= magnitude > 0 ? sampler->length/magnitude : 0;
        }
        for (unsigned i = 0; i < width; ++i) {
            result[i] = value[i]*factor;
        }
    } else if (endpoint || factor == 0) {
        memset(result,0,width*sizeof(*result));
    } else {
        const double *a = d->values+(size_t)previous*width, *b = d->values+(size_t)next*width;
        for (unsigned i = 0; i < width; ++i) {
            result[i] = (b[i]-a[i])*.5*factor;
        }
    }
}

static sulfur_vec3d orientation_log(sulfur_quatd from, sulfur_quatd to)
{
    sulfur_quatd relative = sulfur_quatd_multiply(sulfur_quatd_conjugate(from),to);
    if (relative.w < 0) {
        relative = (sulfur_quatd){-relative.x,-relative.y,-relative.z,-relative.w};
    }
    const sulfur_vec3d vector = {relative.x,relative.y,relative.z};
    const double sine = sulfur_vec3d_length(vector);
    return sine > 0 ? sulfur_vec3d_scale(vector,atan2(sine,relative.w)/sine) : vector;
}

static sulfur_quatd orientation_exp(sulfur_vec3d tangent)
{
    const double angle = sulfur_vec3d_length(tangent);
    const double scale = angle > 0 ? sin(angle)/angle : 1;
    return (sulfur_quatd){tangent.x*scale,tangent.y*scale,tangent.z*scale,cos(angle)};
}

static sulfur_vec3d squad_velocity(const sulfur_animation_interpolator *sampler, uint32_t index, double duration)
{
    const sulfur_animation_interpolator_description *d = &sampler->description;
    const sulfur_quatd center = animation_quat(d->values+4*(size_t)index);
    const bool previous = index != 0 && d->keys[index-1] < d->keys[index];
    const bool next = index+1 < d->key_count && d->keys[index+1] > d->keys[index];
    sulfur_vec3d tangent = {0};
    if (previous && next) {
        const sulfur_vec3d incoming = orientation_log(center,animation_quat(d->values+4*(size_t)(index-1)));
        const sulfur_vec3d outgoing = orientation_log(center,animation_quat(d->values+4*(size_t)(index+1)));
        tangent = sulfur_vec3d_scale(sulfur_vec3d_sub(outgoing,incoming),duration/(d->keys[index+1]-d->keys[index-1]));
    } else if (previous) {
        tangent = sulfur_vec3d_scale(orientation_log(center,animation_quat(d->values+4*(size_t)(index-1))),-1);
    } else if (next) {
        tangent = orientation_log(center,animation_quat(d->values+4*(size_t)(index+1)));
    }
    if (d->normalize_velocity) {
        const double magnitude = sulfur_vec3d_length(tangent);
        const double key_range = d->keys[d->key_count-1]-d->keys[0];
        if (magnitude > 0 && key_range > 0) {
            tangent = sulfur_vec3d_scale(tangent,(duration/key_range)*sampler->length/magnitude);
        }
    }
    return tangent;
}

struct interpolator_batch {
    const double *first, *second;
    float *result;
    double fraction;
    unsigned components;
    bool normals;
};

static void interpolate_batch(void *user, uint64_t begin, uint64_t end, uint32_t worker)
{
    (void)worker;
    const struct interpolator_batch *batch = user;
    for (uint64_t tuple = begin; tuple < end; ++tuple) {
        const size_t at = tuple*batch->components;
        if (batch->normals) {
            sulfur_vec3d normal;
            (void)sulfur_animation_direction_slerp(animation_vec3(batch->first+at),animation_vec3(batch->second+at),
                batch->fraction,&normal);
            batch->result[at] = (float)normal.x;
            batch->result[at+1] = (float)normal.y;
            batch->result[at+2] = (float)normal.z;
        } else {
            for (unsigned i = 0; i < batch->components; ++i) {
                const size_t element = at+i;
                batch->result[element] = (float)sulfur_math_lerp_f64(
                    batch->first[element], batch->second[element], batch->fraction);
            }
        }
    }
}

sulfur_status sulfur_animation_interpolator_sample(const sulfur_animation_interpolator *interpolator,
    double fraction, float *result, size_t capacity)
{
    if (interpolator == NULL || !isfinite(fraction)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_animation_interpolator_description *d = &interpolator->description;
    if (d->key_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (result == NULL || capacity < sulfur_animation_interpolator_output_size(interpolator)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    const struct interpolator_segment segment = interpolator_segment(d,fraction);
    const size_t stride = (size_t)interpolator->tuples*d->components;
    const double *a = d->values+segment.first*stride, *b = d->values+segment.second*stride;
    const double t = segment.fraction;
    const double duration = d->keys[segment.second]-d->keys[segment.first];
    if (d->mode == SULFUR_ANIMATION_INTERPOLATE_EASE) {
        if (duration == 0) {
            result[0] = d->key_count > 1 && fraction >= d->keys[d->key_count-1] ? 1 : 0;
            return SULFUR_STATUS_SUCCESS;
        }
        const double sum = a[1]+b[0];
        const double start = a[1]/fmax(1,sum), end = b[0]/fmax(1,sum);
        const double slope = 1/(2-start-end);
        const double modified = t < start ? slope*t*t/start : t <= 1-end ?
            slope*(2*t-start) : 1-slope*(1-t)*(1-t)/end;
        result[0] = (float)modified;
    } else if (duration == 0) {
        for (size_t i = 0; i < stride; ++i) {
            result[i] = (float)a[i];
        }
    } else if (d->mode == SULFUR_ANIMATION_INTERPOLATE_ROTATION || d->mode == SULFUR_ANIMATION_INTERPOLATE_SQUAD) {
        const sulfur_quatd q0 = animation_quat(a), q1 = animation_quat(b);
        sulfur_quatd rotation;
        sulfur_status status = sulfur_quatd_slerp(q0,q1,t,&rotation);
        if (status == SULFUR_STATUS_SUCCESS && d->mode == SULFUR_ANIMATION_INTERPOLATE_SQUAD) {
            const sulfur_vec3d outgoing = squad_velocity(interpolator,segment.first,duration);
            const sulfur_vec3d incoming = squad_velocity(interpolator,segment.second,duration);
            const sulfur_quatd c0 = sulfur_quatd_multiply(q0,orientation_exp(sulfur_vec3d_scale(
                sulfur_vec3d_sub(outgoing,orientation_log(q0,q1)),.5)));
            const sulfur_quatd c1 = sulfur_quatd_multiply(q1,orientation_exp(sulfur_vec3d_scale(
                sulfur_vec3d_add(orientation_log(q1,q0),incoming),-.5)));
            sulfur_quatd control;
            status = sulfur_quatd_slerp(c0,c1,t,&control);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = sulfur_quatd_slerp(rotation,control,2*t*(1-t),&rotation);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        memcpy(result,(float[]){(float)rotation.x,(float)rotation.y,(float)rotation.z,(float)rotation.w},4*sizeof(float));
    } else if (d->mode == SULFUR_ANIMATION_INTERPOLATE_COLOR) {
        sulfur_vec3d first, second, rgb;
        (void)sulfur_animation_rgb_to_hsv(animation_vec3(a),&first);
        (void)sulfur_animation_rgb_to_hsv(animation_vec3(b),&second);
        if (first.y == 0) {
            first.x = second.x;
        }
        if (second.y == 0) {
            second.x = first.x;
        }
        double hue = second.x-first.x;
        if (hue > .5) {
            --hue;
        } else if (hue <= -.5) {
            ++hue;
        }
        (void)sulfur_animation_hsv_to_rgb((sulfur_vec3d){first.x+t*hue,(1-t)*first.y+t*second.y,
            (1-t)*first.z+t*second.z},&rgb);
        memcpy(result,(float[]){(float)rgb.x,(float)rgb.y,(float)rgb.z},3*sizeof(float));
    } else if (d->mode == SULFUR_ANIMATION_INTERPOLATE_SPLINE) {
        double outgoing[3], incoming[3], weights[4], values[3];
        spline_velocity(interpolator,segment.first,true,outgoing);
        spline_velocity(interpolator,segment.second,false,incoming);
        sulfur_math_hermite_weights_f64(t,weights);
        for (unsigned i = 0; i < d->components; ++i) {
            values[i] = animation_hermite_value(weights, a[i], b[i], outgoing[i], incoming[i]);
            if (!isfinite(values[i]) || fabs(values[i]) > FLT_MAX) {
                return SULFUR_STATUS_INVALID_RANGE;
            }
        }
        for (unsigned i = 0; i < d->components; ++i) {
            result[i] = (float)values[i];
        }
    } else {
        struct interpolator_batch batch = {.first = a,.second = b,.result = result,.fraction = t,
            .components = d->components,.normals = d->mode == SULFUR_ANIMATION_INTERPOLATE_NORMALS};
        const double work = (double)interpolator->tuples*(batch.normals ? 90 : 3*d->components);
        (void)sulfur_scheduler_run_native(interpolator->tuples,work,interpolate_batch,&batch);
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_rotation_axis_angle(sulfur_quatd rotation, double radians_per_unit, float result[4])
{
    if (result == NULL || !(isfinite(radians_per_unit) && radians_per_unit > 0)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_vec3d axis;
    double radians;
    const sulfur_status status = sulfur_quatd_to_axis_angle(rotation, &axis, &radians);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const double angle = radians / radians_per_unit;
    if (!isfinite(angle) || fabs(angle) > FLT_MAX) return SULFUR_STATUS_INVALID_RANGE;
    memcpy(result, (float[]){(float)axis.x, (float)axis.y, (float)axis.z, (float)angle}, 4 * sizeof(float));
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_animation_interpolator_sample_axis_angle(const sulfur_animation_interpolator *interpolator,
    double fraction, double radians_per_unit, float result[4])
{
    if (interpolator == NULL || result == NULL || !isfinite(fraction) ||
        !(isfinite(radians_per_unit) && radians_per_unit > 0) ||
        (interpolator->description.mode != SULFUR_ANIMATION_INTERPOLATE_ROTATION &&
            interpolator->description.mode != SULFUR_ANIMATION_INTERPOLATE_SQUAD)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (interpolator->description.key_count == 0) return SULFUR_STATUS_SUCCESS;
    float rotation[4];
    const sulfur_status status = sulfur_animation_interpolator_sample(interpolator, fraction, rotation, 4);
    return status == SULFUR_STATUS_SUCCESS ? sulfur_animation_rotation_axis_angle(
        (sulfur_quatd){rotation[0], rotation[1], rotation[2], rotation[3]}, radians_per_unit, result) : status;
}

sulfur_status sulfur_animation_sample_curve(const sulfur_nurbs_curve *curve, sulfur_vec2d domain, double parameter,
    const sulfur_vec3d *forward, sulfur_vec3d *position, sulfur_quatd *orientation)
{
    if (!isfinite(parameter) || !isfinite(domain.x) || !isfinite(domain.y) || domain.x > domain.y ||
        (position == NULL && orientation == NULL) || (orientation != NULL && forward == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_nurbs_curve_result evaluated;
    sulfur_status status = sulfur_nurbs_curve_evaluate_f64(curve, fmax(domain.x, fmin(domain.y, parameter)), &evaluated);
    if (status == SULFUR_STATUS_SUCCESS && orientation != NULL) {
        status = sulfur_animation_direction_rotation(*forward, evaluated.derivative, orientation);
    }
    if (status == SULFUR_STATUS_SUCCESS && position != NULL) *position = evaluated.position;
    return status;
}

sulfur_status sulfur_animation_sample_surface(const sulfur_nurbs_surface *surface, sulfur_vec2d lower,
    sulfur_vec2d upper, sulfur_vec2d parameter, sulfur_nurbs_surface_result *result)
{
    if (!isfinite(parameter.x) || !isfinite(parameter.y) || !isfinite(lower.x) || !isfinite(lower.y) ||
        !isfinite(upper.x) || !isfinite(upper.y) || lower.x > upper.x || lower.y > upper.y) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_vec2d clamped = {fmax(lower.x, fmin(upper.x, parameter.x)), fmax(lower.y, fmin(upper.y, parameter.y))};
    return sulfur_nurbs_surface_evaluate_f64(surface, clamped, result);
}

enum { TIME_SENSOR_STATE_VERSION = 1 };

struct time_sensor_snapshot {
    struct time_sensor sensor;
    double workspace_time;
};

sulfur_status sulfur_time_sensors_capture_state(const sulfur_scene_instance *instance, sulfur_scene_state *state)
{
    if (instance == NULL || state == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    const uint32_t count = workspace != NULL ? workspace->count : 0U;
    const size_t size = sizeof(uint32_t) * 2U + sizeof(double) + (size_t)count * sizeof(struct time_sensor);
    unsigned char *data = calloc(1U, size);
    if (data == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const uint32_t header[2] = {count, (uint32_t)sizeof(struct time_sensor)};
    memcpy(data, header, sizeof(header));
    if (workspace != NULL) {
        memcpy(data + sizeof(header), &workspace->time, sizeof(workspace->time));
        for (uint32_t i = 0U; i < count; ++i) {
            struct time_sensor sensor = workspace->sensors[i];
            sensor.state.name = NULL;
            sensor.state.description = NULL;
            memcpy(data + sizeof(header) + sizeof(double) + (size_t)i * sizeof(sensor), &sensor, sizeof(sensor));
        }
    }
    const sulfur_status status = sulfur_scene_state_set_section(state, SULFUR_SCENE_STATE_TAG('T','I','M','E'),
        TIME_SENSOR_STATE_VERSION, data, size);
    free(data);
    return status;
}

sulfur_status sulfur_time_sensors_restore_state(sulfur_scene_instance *instance, const sulfur_scene_state *state)
{
    const void *data;
    size_t size;
    uint32_t version;
    if (instance == NULL || state == NULL ||
        sulfur_scene_state_get_section(state, SULFUR_SCENE_STATE_TAG('T','I','M','E'), &version, &data, &size) !=
        SULFUR_STATUS_SUCCESS || size < sizeof(uint32_t) * 2U + sizeof(double)) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (version != TIME_SENSOR_STATE_VERSION) return SULFUR_STATUS_UNSUPPORTED;
    uint32_t header[2];
    memcpy(header, data, sizeof(header));
    uint32_t count = 0U;
    sulfur_status status = header[0] != 0U ? sulfur_time_sensors_prepare(instance, &count) : SULFUR_STATUS_SUCCESS;
    struct time_workspace *workspace = sulfur_scene_get_time_workspace(instance);
    if (status == SULFUR_STATUS_SUCCESS && header[0] != 0U && workspace != NULL) count = workspace->count;
    if (status != SULFUR_STATUS_SUCCESS || header[0] != count || header[1] != sizeof(struct time_sensor) ||
        size != sizeof(header) + sizeof(double) + (size_t)count * sizeof(struct time_sensor)) {
        return status != SULFUR_STATUS_SUCCESS ? status : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const unsigned char *bytes = (const unsigned char *)data + sizeof(header) + sizeof(double);
    for (uint32_t i = 0U; i < count; ++i) {
        struct time_sensor sensor;
        memcpy(&sensor, bytes + (size_t)i * sizeof(sensor), sizeof(sensor));
        if (sensor.definition != workspace->sensors[i].definition ||
            sensor.state.occurrence != workspace->sensors[i].state.occurrence) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (workspace == NULL) return SULFUR_STATUS_SUCCESS;
    memcpy(&workspace->time, (const unsigned char *)data + sizeof(header), sizeof(workspace->time));
    for (uint32_t i = 0U; i < count; ++i) {
        struct time_sensor sensor;
        memcpy(&sensor, bytes + (size_t)i * sizeof(sensor), sizeof(sensor));
        sensor.state.name = workspace->sensors[i].state.name;
        sensor.state.description = workspace->sensors[i].state.description;
        workspace->sensors[i] = sensor;
    }
    workspace->initialized = true;
    workspace->processing = false;
    return SULFUR_STATUS_SUCCESS;
}
