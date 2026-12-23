#include <sulfur/graphics_mesh.h>

#include "graphics/mesh_internal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static sulfur_vec3f clamp_color(sulfur_vec3f color)
{
    return (sulfur_vec3f){fminf(color.x, 1.f), fminf(color.y, 1.f), fminf(color.z, 1.f)};
}

static sulfur_vec3d wide_vec(sulfur_vec3f value)
{
    return (sulfur_vec3d){value.x, value.y, value.z};
}

static sulfur_vec3f narrow_vec(sulfur_vec3d value)
{
    return (sulfur_vec3f){(float)value.x, (float)value.y, (float)value.z};
}

static sulfur_status scene_area_basis(const sulfur_scene_light *source, sulfur_mat4d world, sulfur_graphics_light *light)
{
    sulfur_vec3d right = {1,0,0}, up = {0,1,0}, direction = {0,0,1};
    const bool sphere = source->area_shape == SULFUR_LIGHT_AREA_SPHERE;
    if (!sphere) {
        if (sulfur_vec3d_normalize(wide_vec(source->direction), &direction) != SULFUR_STATUS_SUCCESS ||
            sulfur_vec3d_normalize(sulfur_vec3d_cross(wide_vec(source->up), direction), &right) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        up = sulfur_vec3d_cross(direction, right);
    }
    right = sulfur_transform_direction_f64(world, right);
    up = sulfur_transform_direction_f64(world, up);
    direction = sulfur_transform_direction_f64(world, direction);
    const double x = sulfur_vec3d_length(right), y = sulfur_vec3d_length(up), z = sulfur_vec3d_length(direction);
    if (sulfur_vec3d_normalize(right, &right) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_normalize(up, &up) != SULFUR_STATUS_SUCCESS ||
        sulfur_vec3d_normalize(direction, &direction) != SULFUR_STATUS_SUCCESS ||
        fabs(sulfur_vec3d_dot(right, up)) > 1e-6) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (source->area_shape != SULFUR_LIGHT_AREA_RECTANGLE && fabs(x - y) > 1e-6 * fmax(x, y)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    if (sphere && (fabs(x - z) > 1e-6 * fmax(x, z) || fabs(sulfur_vec3d_dot(right, direction)) > 1e-6 ||
        fabs(sulfur_vec3d_dot(up, direction)) > 1e-6)) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const double width = x * source->width, height = y * source->height, radius = x * source->radius;
    if ((source->area_shape == SULFUR_LIGHT_AREA_RECTANGLE && (width > FLT_MAX || height > FLT_MAX)) ||
        (source->area_shape != SULFUR_LIGHT_AREA_RECTANGLE && radius > FLT_MAX)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    sulfur_vec3d normal = sulfur_vec3d_cross(right, up);
    if (sulfur_vec3d_dot(normal, direction) < 0.0) {
        normal = sulfur_vec3d_scale(normal, -1.0);
    }
    light->width = source->area_shape == SULFUR_LIGHT_AREA_RECTANGLE ? (float)width : 0.f;
    light->height = source->area_shape == SULFUR_LIGHT_AREA_RECTANGLE ? (float)height : 0.f;
    light->radius = source->area_shape != SULFUR_LIGHT_AREA_RECTANGLE ? (float)radius : 0.f;
    light->direction = narrow_vec(normal);
    light->up = narrow_vec(up);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_light_prepare(const sulfur_scene_instance *instance,
    uint32_t occurrence, uint32_t recipient, sulfur_vec3d origin, sulfur_graphics_light *light)
{
    if (light == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *light = (sulfur_graphics_light){0};
    if (!isfinite(origin.x) || !isfinite(origin.y) || !isfinite(origin.z)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_light *source;
    const sulfur_status status = sulfur_scene_instance_get_occurrence_light(instance, occurrence, recipient, &source);
    return status == SULFUR_STATUS_SUCCESS && source != NULL ?
        sulfur_graphics_scene_light_resolve(instance,occurrence,source,origin,light) : status;
}

sulfur_status sulfur_graphics_scene_light_resolve(const sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_scene_light *source, sulfur_vec3d origin, sulfur_graphics_light *light)
{
    *light = (sulfur_graphics_light){0};
    sulfur_status status = sulfur_scene_light_validate(source);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const bool punctual = source->type == SULFUR_LIGHT_POINT || source->type == SULFUR_LIGHT_SPOT;
    const bool area = source->type == SULFUR_LIGHT_AREA;
    const bool oriented = source->type == SULFUR_LIGHT_DIRECTIONAL || source->type == SULFUR_LIGHT_SPOT;
    sulfur_graphics_light result = {.type = source->type, .enabled = source->enabled, .color = source->color,
        .intensity = source->intensity, .range = source->range, .minimum_distance = source->minimum_distance,
        .inner_cone = source->inner_cone, .outer_cone = source->outer_cone, .profile = source->profile,
        .area_shape = source->area_shape, .area_double_sided = source->area_double_sided,
        .range_limited = source->range_limited};
    double uniform_scale = 1.0;
    sulfur_mat4d world;
    if (punctual || area || oriented) {
        status = sulfur_scene_instance_get_world_f64(instance, occurrence, &world, NULL);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    if (punctual || area) {
        sulfur_vec3d position;
        sulfur_mat4d relative = world;
        relative.m[3] -= origin.x;
        relative.m[7] -= origin.y;
        relative.m[11] -= origin.z;
        status = sulfur_transform_point_f64(relative, source->position, &position);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (!isfinite(position.x) || !isfinite(position.y) || !isfinite(position.z) ||
            fabs(position.x) > FLT_MAX || fabs(position.y) > FLT_MAX || fabs(position.z) > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        result.position = narrow_vec(position);
    }
    if (punctual) {
        if (!source->ignore_scale) {
            const sulfur_mat3d linear = {{world.m[0],world.m[1],world.m[2], world.m[4],world.m[5],world.m[6],
                world.m[8],world.m[9],world.m[10]}};
            const sulfur_mat3d gram = sulfur_mat3d_multiply(sulfur_mat3d_transpose(linear), linear);
            const double squared_scale = fmax(gram.m[0], fmax(gram.m[4], gram.m[8]));
            if (!isfinite(squared_scale) || squared_scale == 0.0) return SULFUR_STATUS_UNSUPPORTED;
            const double tolerance = squared_scale * 1e-6;
            const bool uniform = fabs(gram.m[0] - gram.m[4]) <= tolerance && fabs(gram.m[4] - gram.m[8]) <= tolerance &&
                fabs(gram.m[1]) <= tolerance && fabs(gram.m[2]) <= tolerance && fabs(gram.m[5]) <= tolerance;
            double range_scale = sqrt(squared_scale);
            if (uniform) {
                uniform_scale = range_scale;
            } else {
                sulfur_mat3d inverse;
                if (sulfur_mat3d_inverse(linear, &inverse) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_UNSUPPORTED;
                for (size_t i = 0; i < 9; ++i) {
                    if (!isfinite(inverse.m[i]) || fabs(inverse.m[i]) > FLT_MAX) return SULFUR_STATUS_UNSUPPORTED;
                    result.world_to_light.m[i] = (float)inverse.m[i];
                }
                double upper = 0.0;
                for (size_t row = 0; row < 9; row += 3) {
                    upper = fmax(upper, fabs(gram.m[row]) + fabs(gram.m[row + 1]) + fabs(gram.m[row + 2]));
                }
                range_scale = sqrt(upper);
                result.has_light_space = true;
                result.local_range = source->range;
                result.local_minimum_distance = source->minimum_distance;
            }
            const double world_range = source->range * range_scale;
            const double world_minimum = source->minimum_distance * uniform_scale;
            if (world_range > FLT_MAX || world_minimum > FLT_MAX ||
                (source->range > 0.f && (float)world_range == 0.f)) return SULFUR_STATUS_INVALID_RANGE;
            result.range = (float)world_range;
            result.minimum_distance = (float)world_minimum;
        }
        const double units = sulfur_scene_instance_get_asset(instance)->unit_meters;
        const double world_units = units > 0.0 ? units : 1.0;
        const double unit = source->attenuation_unit_meters > 0.0 ? source->attenuation_unit_meters :
            (source->profile.intensity_unit == SULFUR_LIGHT_INTENSITY_LEGACY ? world_units : 1.0);
        const double factor = source->profile.distance_scale > 0.f ? source->profile.distance_scale : 1.0;
        const double scale = (factor / uniform_scale) * (world_units / unit);
        if (!isfinite(scale) || scale < FLT_MIN || scale > FLT_MAX) {
            return SULFUR_STATUS_INVALID_RANGE;
        }
        result.profile.distance_scale = (float)scale;
    }
    if (oriented) {
        sulfur_vec3d direction;
        if (source->ignore_scale) {
            sulfur_quatd rotation;
            status = sulfur_scene_instance_get_world_rotation(instance,occurrence,&rotation);
            if (status == SULFUR_STATUS_SUCCESS)
                status = sulfur_quatd_rotate_vec3(rotation,wide_vec(source->direction),&direction);
        } else {
            direction = sulfur_transform_direction_f64(world,wide_vec(source->direction));
        }
        if (status != SULFUR_STATUS_SUCCESS ||
            sulfur_vec3d_normalize(direction,&direction) != SULFUR_STATUS_SUCCESS) return SULFUR_STATUS_UNSUPPORTED;
        result.direction = narrow_vec(direction);
    }
    if (area) {
        status = scene_area_basis(source, world, &result);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const bool unsupported_shadow = source->shadow.requested && (area || source->type == SULFUR_LIGHT_AMBIENT);
    result.shadow_requested = source->shadow.requested;
    if (source->shadow.requested && !unsupported_shadow) {
        result.shadow_resolution = source->shadow.resolution;
        result.shadow_intensity = source->shadow.intensity;
        result.shadow_depth_bias = source->shadow.depth_bias;
        result.shadow_normal_bias = source->shadow.normal_bias;
        result.shadow_filter_radius = source->shadow.filter_radius;
        result.shadow_distance = (float)(source->shadow.distance * uniform_scale);
        result.shadow_near = (float)(source->shadow.near_plane * uniform_scale);
        result.shadow_far = (float)(source->shadow.far_plane * uniform_scale);
        result.shadow_filter = source->shadow.filter;
        result.shadow_update = source->shadow.update;
    }
    status = sulfur_graphics_light_validate(&result);
    if (status == SULFUR_STATUS_SUCCESS) {
        *light = result;
        if (unsupported_shadow) return SULFUR_STATUS_UNSUPPORTED;
    }
    return status;
}

sulfur_status sulfur_graphics_scene_lights(const sulfur_scene_instance *instance, uint32_t recipient,
    sulfur_vec3d origin, sulfur_graphics_light *lights, size_t capacity, size_t *count, size_t *unsupported)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (asset == NULL || count == NULL || (capacity != 0U && lights == NULL) ||
        (recipient != UINT32_MAX && !sulfur_scene_occurrence_exists(asset, recipient))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = 0U;
    if (unsupported != NULL) *unsupported = 0U;
    if (asset->light_count == 0U) return SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < asset->node_count; ++i) {
        if (!sulfur_scene_occurrence_exists(asset, i)) {
            continue;
        }
        sulfur_graphics_light light = {0};
        const sulfur_status status = sulfur_graphics_scene_light_prepare(instance, i, recipient, origin, &light);
        if (status == SULFUR_STATUS_UNSUPPORTED && unsupported != NULL) {
            ++*unsupported;
            if (!light.enabled) continue;
        } else if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        if (light.enabled) {
            if (*count < capacity) lights[*count] = light;
            ++*count;
        }
    }
    return lights != NULL && *count > capacity ? SULFUR_STATUS_INVALID_RANGE : SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_scene_lights_update(const sulfur_scene_instance *instance, uint32_t recipient,
    sulfur_vec3d origin, sulfur_graphics_scene_light_cache *cache)
{
    if (instance == NULL || cache == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const uint64_t revision = sulfur_scene_instance_lighting_revision(instance);
    if (cache->instance == instance && cache->revision == revision && cache->recipient == recipient &&
        cache->prepared == cache->lights && cache->prepared_capacity == cache->capacity &&
        cache->origin.x == origin.x && cache->origin.y == origin.y && cache->origin.z == origin.z) {
        return SULFUR_STATUS_SUCCESS;
    }
    const sulfur_status status = sulfur_graphics_scene_lights(instance, recipient, origin, cache->lights, cache->capacity,
        &cache->count, &cache->unsupported);
    cache->instance = status == SULFUR_STATUS_SUCCESS ? instance : NULL;
    cache->revision = revision;
    cache->recipient = recipient;
    cache->origin = origin;
    cache->prepared = cache->lights;
    cache->prepared_capacity = cache->capacity;
    return status;
}

sulfur_status sulfur_graphics_scene_environment_create(sulfur_graphics_context *context,
    const sulfur_scene_instance *instance, sulfur_graphics_environment **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (context == NULL || instance == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_environment *environment = sulfur_scene_instance_get_environment(instance);
    if (environment == NULL) return SULFUR_STATUS_SUCCESS;
    if (environment->source->type == SULFUR_ENVIRONMENT_PREPARED) return SULFUR_STATUS_UNSUPPORTED;
    const sulfur_graphics_environment_source graphics = scene_environment_description(environment->source);
    return sulfur_graphics_environment_create(context,&graphics,&environment->quality,out);
}

sulfur_status sulfur_graphics_scene_environment_replace(const sulfur_scene_instance *instance,
    sulfur_graphics_environment *resource)
{
    const sulfur_scene_environment *environment = sulfur_scene_instance_get_environment(instance);
    if (environment == NULL || resource == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (environment->source->type == SULFUR_ENVIRONMENT_PREPARED) return SULFUR_STATUS_UNSUPPORTED;
    const sulfur_graphics_environment_source graphics = scene_environment_description(environment->source);
    return sulfur_graphics_environment_replace(resource,&graphics,&environment->quality);
}

sulfur_status sulfur_graphics_scene_environment_lighting(const sulfur_scene_instance *instance,
    sulfur_graphics_environment *environment, sulfur_graphics_lighting *lighting)
{
    if (instance == NULL || lighting == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_scene_environment *source = sulfur_scene_instance_get_environment(instance);
    if (source != NULL && source->enabled && environment == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    lighting->environment_map = source != NULL && source->enabled && !environment->background_only ? environment : NULL;
    lighting->environment_settings = lighting->environment_map != NULL ? &source->settings : NULL;
    lighting->exposure_ev = source != NULL && source->source->type != SULFUR_ENVIRONMENT_BACKDROP ? source->exposure_ev : 0.f;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_graphics_map_sampling mesh_sampling(const sulfur_mesh_map *map)
{
    return (sulfur_graphics_map_sampling){
        .uv_transform = map->uv_transform, .transform = true,
        .flip_v = map->flip_v, .repeat = !map->clamp, .wrap_u = map->wrap_u, .wrap_v = map->wrap_v,
        .texcoord_set = map->texcoord_set, .sampler = map->sampler,
        .value_range = (map->options & SULFUR_MESH_MAP_VALUE_RANGE) != 0U,
        .value_base = map->value_base, .value_gain = map->value_gain,
        .nearest_u = (map->options & SULFUR_MESH_MAP_NEAREST_U) != 0U,
        .nearest_v = (map->options & SULFUR_MESH_MAP_NEAREST_V) != 0U,
    };
}

static bool mesh_map_enabled(const sulfur_mesh_map *map)
{
    return (map->enabled || map->path != NULL) && map->image != UINT32_MAX;
}

struct graphics_mesh_image {
    struct graphics_mesh_image *next;
    const sulfur_scene_instance *instance;
    sulfur_graphics_texture *texture;
    uint64_t revision;
    size_t references;
    bool mipmapped;
};

struct graphics_mesh_image_reference {
    struct graphics_mesh_image_reference *next;
    struct graphics_mesh_image *image;
};

static const sulfur_scene_texture_image *texture_override(const sulfur_graphics_mesh *mesh,
    const sulfur_mesh_map *map, uint64_t *revision)
{
    return (map->options & SULFUR_MESH_MAP_DYNAMIC_IMAGE) != 0 ?
        sulfur_scene_instance_texture_image(mesh->instance,mesh->occurrence,map->texture,revision) : NULL;
}

static bool mapped_image_present(const sulfur_graphics_mesh *mesh, const sulfur_mesh_map *map)
{
    const sulfur_scene_texture_image *replacement = texture_override(mesh,map,NULL);
    return replacement != NULL ? replacement->image != NULL : map->image != UINT32_MAX;
}

static bool section_map_enabled(const sulfur_graphics_mesh *mesh, const sulfur_mesh_map *map)
{
    const sulfur_scene_texture_image *replacement = texture_override(mesh,map,NULL);
    return replacement != NULL ? replacement->image != NULL : mesh_map_enabled(map);
}

static sulfur_status replacement_texture(sulfur_graphics_mesh *mesh, const sulfur_scene_texture_image *source,
    uint64_t revision, bool mipmapped, sulfur_graphics_texture **out)
{
    struct graphics_mesh_image **entry = &mesh->base->replacement_images;
    while (*entry != NULL) {
        if ((*entry)->instance == mesh->instance && (*entry)->revision == revision &&
            (*entry)->mipmapped == mipmapped) break;
        entry = &(*entry)->next;
    }
    for (struct graphics_mesh_image_reference *use = mesh->replacement_references; use != NULL; use = use->next) {
        if (use->image == *entry) {
            *out = use->image->texture;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    struct graphics_mesh_image_reference *use = malloc(sizeof(*use));
    if (use == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    if (*entry == NULL) {
        struct graphics_mesh_image *image = malloc(sizeof(*image));
        if (image == NULL) {
            free(use);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        *image = (struct graphics_mesh_image){.instance = mesh->instance,.revision = revision,.mipmapped = mipmapped};
        const sulfur_status status = sulfur_graphics_texture_create_material(mesh->context,source->image,
            mipmapped,mipmapped,&image->texture);
        if (status != SULFUR_STATUS_SUCCESS) {
            free(image);
            free(use);
            return status;
        }
        *entry = image;
    }
    *use = (struct graphics_mesh_image_reference){mesh->replacement_references,*entry};
    mesh->replacement_references = use;
    ++(*entry)->references;
    *out = (*entry)->texture;
    return SULFUR_STATUS_SUCCESS;
}

static void release_replacement_textures(sulfur_graphics_mesh *mesh)
{
    while (mesh->replacement_references != NULL) {
        struct graphics_mesh_image_reference *use = mesh->replacement_references;
        mesh->replacement_references = use->next;
        struct graphics_mesh_image *image = use->image;
        free(use);
        if (--image->references != 0) continue;
        struct graphics_mesh_image **entry = &mesh->base->replacement_images;
        while (*entry != image) entry = &(*entry)->next;
        *entry = image->next;
        sulfur_graphics_texture_release(image->texture);
        free(image);
    }
}

static sulfur_status mesh_apply_map(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const sulfur_mesh_map *source, sulfur_graphics_material_map *map, sulfur_graphics_map_sampling *sampling,
    const sulfur_scene_node *appearance)
{
    uint64_t revision;
    const sulfur_scene_texture_image *replacement = texture_override(mesh,source,&revision);
    if (replacement != NULL ? replacement->image == NULL : source->image == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    sulfur_graphics_texture *texture = NULL;
    if (replacement == NULL) {
        if (source->image >= mesh->image_count || mesh->images[source->image] == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
        texture = mesh->images[source->image];
    }
    *sampling = mesh_sampling(source);
    if (source->texcoord_name != NULL) {
        sulfur_mesh_attribute_set coordinates;
        const sulfur_status status = sulfur_mesh_asset_get_named_texcoords(asset, source->texcoord_name, &coordinates);
        if (status == SULFUR_STATUS_SUCCESS) {
            sampling->texcoord_set = coordinates.set;
        } else if (source->require_texcoord_name) {
            return status;
        }
    }
    uint32_t offset;
    const sulfur_status status = graphics_material_uv_offset(mesh->geometry, sampling->texcoord_set, &offset);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (appearance != NULL && appearance->appearance_texture_transform != NULL) {
        const sulfur_texture_transform transform = *appearance->appearance_texture_transform;
        if (source->scale.x == 1.f && source->scale.y == 1.f &&
            source->offset.x == 0.f && source->offset.y == 0.f && source->rotation == 0.f) {
            sampling->uv_transform = transform;
        } else {
            sampling->appearance_transform = transform;
            sampling->apply_appearance_transform = true;
        }
    }
    const sulfur_graphics_filter filter = sampling->nearest_u && sampling->nearest_v ?
        SULFUR_GRAPHICS_FILTER_NEAREST : SULFUR_GRAPHICS_FILTER_LINEAR;
    if (replacement != NULL) {
        const sulfur_status uploaded = replacement_texture(mesh,replacement,revision,source->sampler.mipmapped,&texture);
        if (uploaded != SULFUR_STATUS_SUCCESS) return uploaded;
    }
    *map = (sulfur_graphics_material_map){texture,filter};
    return SULFUR_STATUS_SUCCESS;
}

static bool matching_reflections(const sulfur_mesh_map *first, const sulfur_mesh_map *second)
{
    const unsigned render_options = SULFUR_MESH_MAP_VALUE_RANGE | SULFUR_MESH_MAP_NEAREST_U | SULFUR_MESH_MAP_NEAREST_V;
    for (unsigned i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        const sulfur_mesh_map *a = &first[i], *b = &second[i];
        const bool active = mesh_map_enabled(a);
        if (active != mesh_map_enabled(b)) return false;
        if (!active) continue;
        if (a->image != b->image || a->clamp != b->clamp || a->flip_v != b->flip_v ||
            a->scale.x != b->scale.x || a->scale.y != b->scale.y || a->offset.x != b->offset.x || a->offset.y != b->offset.y ||
            a->rotation != b->rotation || a->center.x != b->center.x || a->center.y != b->center.y ||
            (a->options & render_options) != (b->options & render_options) ||
            ((a->options & SULFUR_MESH_MAP_VALUE_RANGE) != 0U &&
                (a->value_base != b->value_base || a->value_gain != b->value_gain))) return false;
    }
    return true;
}

static sulfur_status mesh_reflection(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const sulfur_mesh_map *maps, sulfur_graphics_environment **out)
{
    while (mesh->base != NULL) mesh = mesh->base;
    bool cube = true;
    for (unsigned i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        if (mesh_map_enabled(&maps[i]) && maps[i].image >= asset->image_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (i != SULFUR_MESH_REFLECTION_SPHERE) cube &= mesh_map_enabled(&maps[i]);
    }
    if (!cube && !mesh_map_enabled(&maps[SULFUR_MESH_REFLECTION_SPHERE])) return SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < mesh->reflection_count; ++i) {
        const graphics_mesh_reflection *cached = &mesh->reflections[i];
        if (matching_reflections(maps, cached->maps)) {
            *out = cached->environment;
            return SULFUR_STATUS_SUCCESS;
        }
    }
    sulfur_graphics_environment_source source = {0};
    sulfur_graphics_map_sampling settings[6];
    uint8_t *pixels = NULL;
    uint32_t size = 0U;
    if (cube) {
        size_t face_bytes = 0U;
        for (unsigned i = 0U; i < 6U && cube; ++i) {
            const sulfur_image *image = asset->images[maps[1U+i].image].image;
            sulfur_image_information info;
            sulfur_status status = sulfur_image_get_information(image,&info);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if (i == 0U) {
                size = info.width;
                face_bytes = info.byte_count;
            }
            cube = info.width == size && info.height == size && info.pixel_format == SULFUR_IMAGE_RGBA8 &&
                info.byte_count == face_bytes && info.stride == (size_t)size*4U;
        }
        if (cube) {
            VkPhysicalDeviceProperties device;
            vkGetPhysicalDeviceProperties(mesh->context->device->physical,&device);
            if ((uint64_t)face_bytes*6U+288U > device.limits.maxStorageBufferRange) return SULFUR_STATUS_INVALID_RANGE;
            pixels = malloc(face_bytes*6U);
            if (pixels == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            for (unsigned i = 0U; i < 6U; ++i) {
                const sulfur_mesh_map *map = &maps[1U+i];
                const uint8_t *data;
                const sulfur_status status = sulfur_image_get_pixels(asset->images[map->image].image,&data);
                if (status != SULFUR_STATUS_SUCCESS) {
                    free(pixels);
                    return status;
                }
                memcpy(pixels+i*face_bytes,data,face_bytes);
                settings[i] = mesh_sampling(map);
            }
            source = (sulfur_graphics_environment_source){.type=SULFUR_GRAPHICS_ENVIRONMENT_CUBEMAP,
                .pixels=pixels,.byte_count=face_bytes*6U,.width=size,.height=size,.source_sampling=settings};
        }
    }
    if (!cube) {
        const sulfur_mesh_map *map = &maps[SULFUR_MESH_REFLECTION_SPHERE];
        if (!mesh_map_enabled(map)) return SULFUR_STATUS_SUCCESS;
        sulfur_graphics_texture *texture = mesh->images[map->image];
        size = texture->width < texture->height ? texture->width : texture->height;
        settings[0] = mesh_sampling(map);
        source = (sulfur_graphics_environment_source){.type=SULFUR_GRAPHICS_ENVIRONMENT_SPHERE,
            .texture=texture,.source_sampling=settings};
    }
    if (mesh->reflection_count == mesh->reflection_capacity) {
        const uint64_t capacity = mesh->reflection_capacity != 0U ? 2ULL * mesh->reflection_capacity : 4U;
        if (capacity > UINT32_MAX || capacity > SIZE_MAX / sizeof(*mesh->reflections)) {
            free(pixels);
            return SULFUR_STATUS_INVALID_RANGE;
        }
        graphics_mesh_reflection *entries = realloc(mesh->reflections, (size_t)capacity * sizeof(*entries));
        if (entries == NULL) {
            free(pixels);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        mesh->reflections = entries;
        mesh->reflection_capacity = (uint32_t)capacity;
    }
    uint32_t face_size = 32U;
    while (face_size < size && face_size < 256U) face_size *= 2U;
    const sulfur_graphics_environment_quality quality = {.face_size=face_size,.diffuse_size=4U,
        .diffuse_samples=16U,.specular_samples=96U};
    graphics_mesh_reflection *reflection = &mesh->reflections[mesh->reflection_count];
    sulfur_status status = sulfur_graphics_environment_create(mesh->context,&source,&quality,&reflection->environment);
    free(pixels);
    if (status == SULFUR_STATUS_UNSUPPORTED) return SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        memcpy(reflection->maps, maps, sizeof(reflection->maps));
        ++mesh->reflection_count;
        *out = reflection->environment;
    }
    return status;
}

static sulfur_status section_material(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const sulfur_mesh_section *section, const sulfur_mesh_material *source, bool transparent,
    sulfur_scene_material_coverage coverage, const sulfur_scene_node *appearance, sulfur_graphics_lit_material *lit_material)
{
    if (source != NULL) {
        sulfur_status valid = sulfur_mesh_material_validate(source, asset->image_count);
        if (valid == SULFUR_STATUS_SUCCESS && !section->unlit_uses_emissive) {
            valid = sulfur_mesh_material_validate_texcoords(source, asset, section);
        }
        if (valid != SULFUR_STATUS_SUCCESS) return valid;
    }
    const bool lit = section->topology == SULFUR_MESH_TRIANGLES && asset->normals != NULL &&
        (source == NULL || source->shading != SULFUR_SHADING_UNLIT);
    const sulfur_shading_model shading = !lit ? SULFUR_SHADING_UNLIT :
        source != NULL ? source->shading : SULFUR_SHADING_TRADITIONAL;
    const bool pbr = shading == SULFUR_SHADING_PBR;
    sulfur_graphics_material *material = &lit_material->surface;
    sulfur_status status = sulfur_graphics_lit_material_init(lit_material, shading);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    material->double_sided = section->double_sided;
    material->vertex_color_linear = section->vertex_color_linear;
    const bool wire = section->unlit_uses_emissive && section->topology != SULFUR_MESH_TRIANGLES;
    const bool emission_base = source != NULL && !lit && source->unlit_emission_base;
    if (source != NULL) {
        material->color_encoding = source->color_encoding;
        material->diffuse = pbr ? source->diffuse : clamp_color(source->diffuse);
        material->emissive = pbr || source->color_encoding == SULFUR_COLOR_LINEAR ?
            source->emissive : clamp_color(source->emissive);
        material->opacity = source->opacity;
        if (source->shading == SULFUR_SHADING_PBR && !lit && !wire && !emission_base) {
            material->emissive = (sulfur_vec3f){0};
        }
        lit_material->receive_shadows = !source->ignore_shadows;
        material->double_sided |= source->double_sided ||
            (pbr && !source->double_sided_explicit && source->pbr.double_sided);
        if (source->coverage_explicit) {
            material->coverage = source->coverage;
            material->alpha_cutoff = source->alpha_cutoff;
        } else if (pbr) {
            material->coverage = source->pbr.coverage;
            material->alpha_cutoff = source->pbr.alpha_cutoff;
        }
        if (lit && !pbr) {
            sulfur_graphics_traditional_material *traditional = &material->properties.traditional;
            traditional->ambient_color = clamp_color(source->ambient);
            traditional->use_ambient_color = !source->ambient_uses_diffuse;
            if (source->ambient_intensity_explicit) {
                traditional->scale_ambient_color = true;
                traditional->ambient_intensity = source->ambient_intensity;
            }
            if (shading == SULFUR_SHADING_TRADITIONAL) {
                traditional->specular = clamp_color(source->specular);
                if (source->normalized_shininess_explicit) {
                    traditional->shininess = source->normalized_shininess;
                } else {
                    traditional->specular_exponent = fmaxf(1.f, source->shininess);
                }
            }
        }
        const sulfur_mesh_map *primary = emission_base ? &source->emissive_map : &source->diffuse_map;
        if (!mapped_image_present(mesh,primary) && appearance != NULL &&
            section_map_enabled(mesh,&appearance->appearance_texture)) {
            primary = &appearance->appearance_texture;
        }
        const bool has_uvs = mesh->geometry->has_texcoords || mesh->geometry->uv_set_count != 0;
        if (!wire && (has_uvs || source->coverage_explicit)) {
            if (mapped_image_present(mesh,primary)) {
                status = mesh_apply_map(mesh,asset, primary, &material->diffuse_map, &material->diffuse_sampling, appearance);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                material->diffuse_map_replaces_color = primary->replaces_color;
                material->diffuse_map_replaces_alpha = primary->replaces_alpha;
                const sulfur_scene_texture_image *replacement = texture_override(mesh,primary,NULL);
                if (replacement != NULL && (primary->options & SULFUR_MESH_MAP_REPLACE_BY_COMPONENTS) != 0) {
                    material->diffuse_map_replaces_color = replacement->replaces_color;
                    material->diffuse_map_replaces_alpha = replacement->replaces_alpha;
                }
                const bool texture_alpha = replacement != NULL ? replacement->has_transparency :
                    asset->images[primary->image].has_transparency;
                transparent = texture_alpha || (!material->diffuse_map_replaces_alpha && transparent);
            }
            if (mapped_image_present(mesh,&source->opacity_map)) {
                status = mesh_apply_map(mesh,asset, &source->opacity_map, &material->opacity_map, &material->opacity_sampling, appearance);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                material->opacity_channel = source->opacity_map.channel;
                transparent = true;
            }
            if (!emission_base && section_map_enabled(mesh,&source->emissive_map)) {
                status = mesh_apply_map(mesh,asset, &source->emissive_map, &material->emissive_map,
                    pbr ? &lit_material->emissive_sampling : &material->emissive_sampling, appearance);
            }
        }
        if (status == SULFUR_STATUS_SUCCESS && lit && has_uvs && section_map_enabled(mesh,&source->bump_map)) {
            status = mesh_apply_map(mesh,asset,&source->bump_map,&material->bump_map,&material->bump_sampling, appearance);
            material->bump_strength = (source->bump_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U ?
                source->bump_map.strength : 1.f;
            material->bump_channel = source->bump_map.channel;
        }
        if (status == SULFUR_STATUS_SUCCESS && lit && !pbr && has_uvs) {
            sulfur_graphics_traditional_material *trad = &material->properties.traditional;
            const sulfur_mesh_map *inputs[] = {&source->ambient_map,&source->specular_map,&source->shininess_map,&source->normal_map};
            sulfur_graphics_material_map *outputs[] = {&trad->ambient_map,&trad->specular_map,&trad->shininess_map,&trad->normal_map};
            sulfur_graphics_map_sampling *samplers[] = {&trad->ambient_sampling,&trad->specular_sampling,&trad->shininess_sampling,&trad->normal_sampling};
            for (unsigned i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
                if (section_map_enabled(mesh,inputs[i])) status = mesh_apply_map(mesh,asset,inputs[i],outputs[i],samplers[i], appearance);
            }
            if (status == SULFUR_STATUS_SUCCESS && section_map_enabled(mesh,&source->pbr.occlusion_map)) {
                status = mesh_apply_map(mesh,asset, &source->pbr.occlusion_map, &trad->occlusion_map, &trad->occlusion_sampling, appearance);
            }
            if (trad->shininess_map.texture != NULL) {
                trad->shininess_channel = source->shininess_map.channel;
                trad->shininess_channel_set = true;
            }
            if ((source->normal_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U) trad->normal_strength = source->normal_map.strength;
        }
        if (status == SULFUR_STATUS_SUCCESS && lit) {
            status = mesh_reflection(mesh, asset, source->reflection_maps, &material->reflection_environment);
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (section->single_sided) material->double_sided = false;
    if (emission_base || (wire && source != NULL && source->shading != SULFUR_SHADING_UNLIT)) {
        material->diffuse = material->emissive;
        material->emissive = (sulfur_vec3f){0};
    }
    if (section->vertex_color_replaces_diffuse) {
        material->diffuse = (sulfur_vec3f){1, 1, 1};
        if (!lit) material->emissive = (sulfur_vec3f){0};
    }
    if (section->vertex_alpha_replaces_opacity) {
        material->opacity = 1.f;
    }
    transparent |= !material->diffuse_map_replaces_alpha && material->opacity < 1.f;
    if (coverage.enabled) {
        material->coverage = coverage.mode;
        material->alpha_cutoff = coverage.alpha_cutoff;
    } else if (section->vertex_alpha_replaces_opacity) {
        material->coverage = transparent ? SULFUR_COVERAGE_BLENDED : SULFUR_COVERAGE_OPAQUE;
    } else if (transparent && (source == NULL || !source->coverage_explicit) &&
        (!pbr || material->coverage == SULFUR_COVERAGE_OPAQUE)) {
        material->coverage = SULFUR_COVERAGE_BLENDED;
    }
    if (pbr) {
        const sulfur_mesh_pbr_material *properties = &source->pbr;
        lit_material->layers = properties->layers;
        lit_material->transmission_channel = properties->layer_maps[SULFUR_PBR_TRANSMISSION].channel;
        lit_material->thickness_channel = properties->layer_maps[SULFUR_PBR_THICKNESS].channel;
        lit_material->iridescence_channel = properties->layer_maps[SULFUR_PBR_IRIDESCENCE].channel;
        lit_material->iridescence_thickness_channel = properties->layer_maps[SULFUR_PBR_IRIDESCENCE_THICKNESS].channel;
        for (size_t i = 0U; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
            const sulfur_mesh_map *map = &properties->layer_maps[i];
            if (!section_map_enabled(mesh, map)) continue;
            status = mesh_apply_map(mesh, asset, map, &lit_material->layer_maps[i],
                &lit_material->layer_sampling[i], appearance);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        lit_material->metallic = properties->metallic;
        lit_material->roughness = properties->roughness;
        lit_material->specular_reflectance = properties->specular_reflectance;
        lit_material->emissive_intensity = properties->emissive_intensity;
        lit_material->occlusion = properties->occlusion;
        lit_material->normal_strength = properties->normal_strength;
        lit_material->metallic_channel = properties->metallic_map.channel;
        lit_material->roughness_channel = properties->roughness_map.channel;
        lit_material->occlusion_channel = properties->occlusion_map.channel;
        const sulfur_mesh_map *maps[] = {
            &properties->metallic_map, &properties->roughness_map, &properties->occlusion_map,
            &properties->normal_map, &properties->emissive_map,
        };
        sulfur_graphics_material_map *destination[] = {
            &lit_material->metallic_map, &lit_material->roughness_map, &lit_material->occlusion_map,
            &lit_material->normal_map, &material->emissive_map,
        };
        sulfur_graphics_map_sampling *sampling[] = {
            &lit_material->metallic_sampling, &lit_material->roughness_sampling, &lit_material->occlusion_sampling,
            &lit_material->normal_sampling, &lit_material->emissive_sampling,
        };
        for (size_t i = 0; i < sizeof(maps) / sizeof(maps[0]); ++i) {
            const sulfur_mesh_map *map = maps[i];
            if (!mapped_image_present(mesh,map)) {
                continue;
            }
            status = mesh_apply_map(mesh,asset, map, destination[i], sampling[i], appearance);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (lit_material->normal_map.texture == NULL && section_map_enabled(mesh,&source->normal_map)) {
            status = mesh_apply_map(mesh,asset,&source->normal_map,&lit_material->normal_map,&lit_material->normal_sampling, appearance);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if ((source->normal_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U) lit_material->normal_strength = source->normal_map.strength;
        }
        return sulfur_graphics_lit_material_validate(lit_material);
    }
    return sulfur_graphics_material_validate(material);
}

static sulfur_status prepare_back(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset, uint32_t index,
    const sulfur_mesh_material *material, uint64_t revision, sulfur_scene_material_coverage coverage,
    const sulfur_scene_node *appearance, const graphics_mesh_section *previous)
{
    const graphics_mesh_section *front = &mesh->sections[index];
    if (material == NULL || front->topology != SULFUR_GRAPHICS_TRIANGLES || !front->material.surface.double_sided) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (mesh->backs == NULL) {
        mesh->backs = calloc(mesh->section_count, sizeof(*mesh->backs));
        if (mesh->backs == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    graphics_mesh_section *back = &mesh->backs[index];
    if (previous != NULL && previous->source_revision == revision && previous->source_material == material) {
        *back = *previous;
    } else {
        *back = *front;
        const sulfur_status status = section_material(mesh, asset, &asset->sections[index], material,
            back->transparent_vertices, coverage, appearance, &back->material);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        back->material.surface.double_sided = true;
        back->source_material = material;
        back->source_revision = revision;
    }
    ++mesh->back_count;
    mesh->transmission_count += graphics_material_transmits(&back->material);
    mesh->blended_count += back->material.surface.coverage == SULFUR_COVERAGE_BLENDED;
    return SULFUR_STATUS_SUCCESS;
}

static void release_section_shaders(sulfur_graphics_mesh *mesh)
{
    if (mesh->section_shaders == NULL) {
        return;
    }
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        graphics_shader_release_material(&mesh->section_shaders[i]);
    }
    free(mesh->section_shaders);
    mesh->section_shaders = NULL;
}

static void release_mesh(sulfur_graphics_mesh *mesh)
{
    release_section_shaders(mesh);
    release_replacement_textures(mesh);
    if (mesh->base != NULL) {
        --mesh->base->variants;
    } else if (mesh->geometry != NULL) {
        sulfur_graphics_geometry_release_idle(mesh->geometry);
    }
    if (mesh->image_owner != NULL) --mesh->image_owner->variants;
    if (mesh->base == NULL && mesh->image_owner == NULL && mesh->images != NULL) {
        for (uint32_t i = 0; i < mesh->image_count; ++i) {
            sulfur_graphics_mesh *owner = mesh->image_sources != NULL ? mesh->image_sources[i] : NULL;
            if (owner != NULL) {
                if (owner != mesh) --owner->variants;
            } else if (mesh->image_entries != NULL && mesh->image_entries[i] != NULL) {
                sulfur_cache_release(mesh->image_entries[i]);
            } else if (mesh->images[i] != NULL) {
                sulfur_graphics_texture_release_idle(mesh->images[i]);
            }
        }
    }
    free(mesh->image_entries);
    free(mesh->image_sources);
    for (uint32_t i = 0U; i < mesh->reflection_count; ++i) {
        (void)sulfur_graphics_environment_destroy(mesh->reflections[i].environment);
    }
    free(mesh->reflections);
    for (uint32_t i = 0; mesh->source_image_ids != NULL && i < mesh->image_count; ++i) {
        sulfur_image_destroy(mesh->source_image_ids[i]);
    }
    free(mesh->source_image_ids);
    free(mesh->sections);
    free(mesh->backs);
    free(mesh->order);
    if (mesh->base == NULL && mesh->image_owner == NULL) free(mesh->images);
    free(mesh);
}

enum { MESH_IMAGE_MIPS = 1, MESH_IMAGE_NUMERIC_MIPS = 2 };

static uint8_t *mesh_image_mip_requirements(const sulfur_mesh_asset *asset)
{
    uint8_t *requirements = calloc(asset->image_count, sizeof(*requirements));
    if (requirements == NULL) return NULL;
    for (uint32_t i = 0; i < asset->image_count; ++i) {
        if (asset->images[i].material_mipmaps) requirements[i] = MESH_IMAGE_MIPS;
    }
    for (uint32_t i = 0; i < asset->material_count; ++i) {
        const sulfur_mesh_material *m = &asset->materials[i];
        const sulfur_mesh_map *color[] = {&m->diffuse_map, &m->emissive_map, &m->ambient_map,
            &m->specular_map, &m->pbr.emissive_map};
        const sulfur_mesh_map *numeric[] = {&m->bump_map, &m->normal_map, &m->opacity_map,
            &m->shininess_map, &m->pbr.normal_map, &m->pbr.occlusion_map, &m->pbr.roughness_map,
            &m->pbr.metallic_map};
        for (size_t j = 0; j < SULFUR_PBR_LAYER_MAP_COUNT; ++j) {
            const sulfur_mesh_map *map = &m->pbr.layer_maps[j];
            if (map->enabled && map->image < asset->image_count && map->sampler.mipmapped) {
                requirements[map->image] |= MESH_IMAGE_MIPS;
                if (sulfur_pbr_layer_map_uses_data(j)) requirements[map->image] |= MESH_IMAGE_NUMERIC_MIPS;
            }
        }
        for (size_t j = 0; j < sizeof(color) / sizeof(*color); ++j) {
            if (color[j]->image < asset->image_count && color[j]->sampler.mipmapped) {
                requirements[color[j]->image] |= MESH_IMAGE_MIPS;
            }
        }
        for (size_t j = 0; j < sizeof(numeric) / sizeof(*numeric); ++j) {
            if (numeric[j]->image < asset->image_count && numeric[j]->sampler.mipmapped) {
                requirements[numeric[j]->image] |= MESH_IMAGE_MIPS | MESH_IMAGE_NUMERIC_MIPS;
            }
        }
    }
    for (uint32_t i = 0; i < asset->image_count; ++i) {
        for (uint32_t j = 0; j < i; ++j) {
            if (asset->images[i].image == asset->images[j].image) {
                requirements[i] |= requirements[j];
                requirements[j] = requirements[i];
            }
        }
    }
    return requirements;
}

static const uint8_t *mesh_image_requirements_cached(sulfur_graphics_context *context, const sulfur_mesh_asset *asset)
{
    if (context != NULL && context->mesh_image_requirements != NULL &&
        context->mesh_image_requirement_images == asset->images &&
        context->mesh_image_requirement_materials == asset->materials &&
        context->mesh_image_requirement_image_count == asset->image_count &&
        context->mesh_image_requirement_material_count == asset->material_count) {
        return context->mesh_image_requirements;
    }
    uint8_t *requirements = mesh_image_mip_requirements(asset);
    if (requirements == NULL || context == NULL) return requirements;
    free(context->mesh_image_requirements);
    context->mesh_image_requirements = requirements;
    context->mesh_image_requirement_images = asset->images;
    context->mesh_image_requirement_materials = asset->materials;
    context->mesh_image_requirement_image_count = asset->image_count;
    context->mesh_image_requirement_material_count = asset->material_count;
    return requirements;
}

static bool image_matches_mip_requirements(const sulfur_graphics_texture *texture, uint8_t requirements)
{
    if (texture == NULL) return false;
    if (texture->authored_levels && (!texture->compressed_variant || texture->mip_levels > 1)) return true;
    if ((requirements & MESH_IMAGE_MIPS) == 0 || (texture->width == 1 && texture->height == 1)) return true;
    if (texture->mip_levels <= 1) return false;
    return (requirements & MESH_IMAGE_NUMERIC_MIPS) == 0 || texture->upload_format != VK_FORMAT_R8G8B8A8_SRGB ||
        (texture->numeric_mips != NULL && texture->numeric_mips->mip_levels > 1);
}

struct material_image_request {
    sulfur_graphics_context *context;
    const sulfur_image *image;
    uint8_t requirements;
};

struct material_image_resource {
    sulfur_image *image;
    sulfur_graphics_texture *texture;
    uint32_t allocations;
};

static sulfur_status create_material_image(void *user, void **object, size_t *bytes)
{
    const struct material_image_request *request = user;
    struct material_image_resource *resource = calloc(1, sizeof(*resource));
    if (resource == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const uint32_t count = request->context->texture_count;
    sulfur_status status = sulfur_image_retain(request->image, &resource->image);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_texture_create_material(request->context, request->image,
            (request->requirements & MESH_IMAGE_MIPS) != 0, (request->requirements & MESH_IMAGE_NUMERIC_MIPS) != 0,
            &resource->texture);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(resource->image);
        free(resource);
        return status;
    }
    resource->allocations = request->context->texture_count - count;
    request->context->cached_texture_count += resource->allocations;
    *object = resource;
    *bytes = sizeof(*resource);
    for (const sulfur_graphics_texture *texture = resource->texture; texture != NULL; texture = texture->numeric_mips) {
        *bytes = texture->allocated_size <= SIZE_MAX - *bytes ? *bytes + (size_t)texture->allocated_size : SIZE_MAX;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status destroy_material_image(void *object)
{
    struct material_image_resource *resource = object;
    sulfur_graphics_texture *texture = resource->texture;
    if (texture->frame_references != 0U ||
        (texture->numeric_mips != NULL && texture->numeric_mips->frame_references != 0U)) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    sulfur_graphics_context *context = texture->context;
    const VkResult result = sulfur_device_queue_wait_idle(context->device);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(result);
    }
    graphics_texture_invalidate(texture);
    sulfur_graphics_texture_release_idle(texture);
    context->cached_texture_count -= resource->allocations;
    sulfur_image_destroy(resource->image);
    free(resource);
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_graphics_mesh_images_match(const sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset)
{
    if (mesh->image_count != asset->image_count || (asset->image_count != 0U && asset->images == NULL)) return false;
    while (mesh->image_owner != NULL || mesh->base != NULL) {
        mesh = mesh->base != NULL ? mesh->base : mesh->image_owner;
    }
    if (asset->image_count == 0U) return true;
    sulfur_graphics_context *context = mesh->context;
    const bool cached = context != NULL;
    const uint8_t *requirements = cached ? mesh_image_requirements_cached(context, asset) :
        mesh_image_mip_requirements(asset);
    if (requirements == NULL) return false;
    bool matches = true;
    for (uint32_t i = 0U; i < asset->image_count && matches; ++i) {
        matches = mesh->source_image_ids[i] == asset->images[i].image &&
            (asset->images[i].backdrop_only || image_matches_mip_requirements(mesh->images[i], requirements[i]));
    }
    if (!cached) free((void *)requirements);
    return matches;
}

static sulfur_status upload_images(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    sulfur_graphics_mesh *const *candidates, uint32_t candidate_count)
{
    if (mesh->image_count == 0U) return SULFUR_STATUS_SUCCESS;
    uint8_t *requirements = mesh_image_mip_requirements(asset);
    if (requirements == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < mesh->image_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_image *image = asset->images[i].image;
        if (image != NULL) {
            status = sulfur_image_retain(image, &mesh->source_image_ids[i]);
            if (status != SULFUR_STATUS_SUCCESS) {
                break;
            }
        }
        if (asset->images[i].backdrop_only) continue;
        for (uint32_t j = 0U; j < i; ++j) {
            if (mesh->source_image_ids[j] == image && image_matches_mip_requirements(mesh->images[j], requirements[i])) {
                mesh->images[i] = mesh->images[j];
                mesh->image_sources[i] = mesh;
                break;
            }
        }
        for (uint32_t j = 0U; j < candidate_count && mesh->images[i] == NULL; ++j) {
            sulfur_graphics_mesh *candidate = candidates[j];
            if (candidate == NULL || candidate->source_image_ids == NULL || candidate->variants == UINT32_MAX) continue;
            for (uint32_t k = 0U; k < candidate->image_count; ++k) {
                if (candidate->source_image_ids[k] == image &&
                    image_matches_mip_requirements(candidate->images[k], requirements[i])) {
                    mesh->images[i] = candidate->images[k];
                    mesh->image_sources[i] = candidate;
                    ++candidate->variants;
                    break;
                }
            }
        }
        if (mesh->images[i] == NULL) {
            struct material_image_request input = {mesh->context, image, requirements[i]};
            const struct graphics_resource_request request = {&input, create_material_image, destroy_material_image};
            char key[64];
            snprintf(key, sizeof(key), "material-image:%p:%u", (const void *)image, (unsigned)requirements[i]);
            status = graphics_resource_acquire(mesh->context, key, &request, &mesh->image_entries[i]);
            if (status == SULFUR_STATUS_SUCCESS) {
                const struct material_image_resource *resource = graphics_resource_object(mesh->image_entries[i]);
                mesh->images[i] = resource->texture;
            }
        }
    }
    free(requirements);
    return status;
}

static sulfur_status prepare_mesh_sections(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset)
{
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < mesh->section_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const sulfur_mesh_section *source = &asset->sections[i];
        const sulfur_graphics_topology topologies[] = {
            SULFUR_GRAPHICS_TRIANGLES, SULFUR_GRAPHICS_LINES, SULFUR_GRAPHICS_POINTS,
        };
        if (!sulfur_mesh_section_valid(asset,source)) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
            break;
        }
        const uint32_t *indices = asset->indices + source->first_index;
        sulfur_vec3f min = asset->positions[indices[0]], max = min;
        bool transparency = false;
        for (uint32_t j = 0; j < source->index_count; ++j) {
            sulfur_vec3f point = asset->positions[indices[j]];
            min = (sulfur_vec3f){fminf(min.x, point.x), fminf(min.y, point.y), fminf(min.z, point.z)};
            max = (sulfur_vec3f){fmaxf(max.x, point.x), fmaxf(max.y, point.y), fmaxf(max.z, point.z)};
            transparency |= asset->colors != NULL && asset->colors[indices[j]].w < 1.f;
        }
        graphics_mesh_section *section = &mesh->sections[i];
        section->topology = topologies[source->topology];
        section->first_index = source->first_index;
        section->index_count = source->index_count;
        section->center = sulfur_vec3f_add(sulfur_vec3f_scale(min, .5f), sulfur_vec3f_scale(max, .5f));
        section->transparent_vertices = transparency;
        const sulfur_mesh_material *material = source->material != UINT32_MAX ? &asset->materials[source->material] : NULL;
        const sulfur_scene_material_coverage coverage = {0};
        status = section_material(mesh, asset, source, material, transparency, coverage, NULL, &section->material);
        section->single_sided = source->single_sided ||
            (source->material_sidedness && !section->material.surface.double_sided);
        section->source_material = material;
        mesh->transmission_count += graphics_material_transmits(&section->material);
        mesh->blended_count += section->material.surface.coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED;
        if (status == SULFUR_STATUS_SUCCESS && source->has_back_material) {
            status = prepare_back(mesh, asset, i, &asset->materials[source->back_material], 0, coverage, NULL, NULL);
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && mesh->blended_count + mesh->transmission_count != 0U) {
        mesh->order = calloc(mesh->blended_count + mesh->transmission_count, sizeof(*mesh->order));
        if (mesh->order == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    return status;
}

struct mesh_geometry_request {
    sulfur_graphics_context *context;
    const sulfur_mesh_asset *asset;
    const sulfur_scene *scene;
};

struct mesh_geometry_resource {
    sulfur_graphics_geometry *geometry;
    sulfur_scene *scene;
};

static sulfur_status create_mesh_geometry(void *user, void **object, size_t *bytes)
{
    const struct mesh_geometry_request *request = user;
    struct mesh_geometry_resource *resource = calloc(1, sizeof(*resource));
    if (resource == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_status status = sulfur_scene_retain(request->scene, &resource->scene);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_geometry_create_mesh(request->context, request->asset, NULL, &resource->geometry);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_scene_destroy(resource->scene);
        free(resource);
        return status;
    }
    ++request->context->cached_geometry_count;
    const sulfur_graphics_geometry *geometry = resource->geometry;
    const sulfur_buffer *buffers[] = {geometry->vertices, geometry->indices,
        geometry->fog_depths, geometry->material_attributes};
    *bytes = sizeof(*resource) + sizeof(*geometry);
    for (size_t i = 0; i < sizeof(buffers) / sizeof(*buffers); ++i) {
        if (buffers[i] != NULL) {
            const uint64_t allocation = buffers[i]->allocated_size;
            *bytes = allocation <= SIZE_MAX - *bytes ? *bytes + (size_t)allocation : SIZE_MAX;
        }
    }
    *object = resource;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status destroy_mesh_geometry(void *object)
{
    struct mesh_geometry_resource *resource = object;
    sulfur_graphics_context *context = resource->geometry->context;
    const VkResult idle = sulfur_device_queue_wait_idle(context->device);
    if (idle != VK_SUCCESS && idle != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(idle);
    }
    sulfur_graphics_geometry_release_idle(resource->geometry);
    --context->cached_geometry_count;
    sulfur_scene_destroy(resource->scene);
    free(resource);
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status acquire_mesh_geometry(sulfur_graphics_context *context, const sulfur_mesh_asset *asset,
    const sulfur_scene *scene, uint32_t index, sulfur_graphics_geometry **out)
{
    if (context->geometry_count == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    struct mesh_geometry_request input = {context, asset, scene};
    const struct graphics_resource_request request = {&input, create_mesh_geometry, destroy_mesh_geometry};
    char key[64];
    snprintf(key, sizeof(key), "scene-mesh:%p:%u", (const void *)scene, index);
    sulfur_cache_entry *entry;
    const sulfur_status status = graphics_resource_acquire(context, key, &request, &entry);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    sulfur_graphics_geometry *geometry = malloc(sizeof(*geometry));
    if (geometry == NULL || context->geometry_count == UINT32_MAX) {
        free(geometry);
        sulfur_cache_release(entry);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    const struct mesh_geometry_resource *resource = graphics_resource_object(entry);
    *geometry = *resource->geometry;
    geometry->resident = entry;
    geometry->revision = ++context->resource_revision;
    ++context->geometry_count;
    *out = geometry;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status mesh_create(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh *image_owner, sulfur_graphics_mesh *const *candidates,
    uint32_t candidate_count, const sulfur_graphics_geometry_buffers *buffers, const sulfur_scene *owner,
    uint32_t index, sulfur_graphics_mesh **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if ((image_owner != NULL && (asset == NULL || !sulfur_graphics_mesh_images_match(image_owner,asset) ||
        image_owner->variants == UINT32_MAX)) || context == NULL || asset == NULL || asset->positions == NULL || asset->vertex_count == 0 ||
        asset->indices == NULL || asset->index_count == 0 ||
        asset->sections == NULL || asset->section_count == 0 ||
        (asset->material_count != 0 && asset->materials == NULL) ||
        (asset->image_count != 0 && asset->images == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_mesh *mesh = calloc(1, sizeof(*mesh));
    if (mesh == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    mesh->context = context;
    mesh->source_positions = asset->positions;
    mesh->source_indices = asset->indices;
    mesh->section_count = asset->section_count;
    mesh->image_count = asset->image_count;
    mesh->sections = calloc(mesh->section_count, sizeof(*mesh->sections));
    if (image_owner != NULL) {
        mesh->image_owner = image_owner;
        mesh->images = image_owner->images;
        ++image_owner->variants;
    } else if (mesh->image_count != 0) {
        mesh->images = calloc(mesh->image_count, sizeof(*mesh->images));
    }
    if (mesh->sections == NULL || (mesh->image_count != 0 && mesh->images == NULL)) {
        release_mesh(mesh);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (image_owner == NULL && mesh->image_count != 0U) {
        mesh->source_image_ids = calloc(mesh->image_count,sizeof(*mesh->source_image_ids));
        mesh->image_sources = calloc(mesh->image_count,sizeof(*mesh->image_sources));
        mesh->image_entries = calloc(mesh->image_count, sizeof(*mesh->image_entries));
        if (mesh->source_image_ids == NULL || mesh->image_sources == NULL || mesh->image_entries == NULL) {
            release_mesh(mesh);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    sulfur_status status = owner != NULL ? acquire_mesh_geometry(context, asset, owner, index, &mesh->geometry) :
        sulfur_graphics_geometry_create_mesh(context, asset, buffers, &mesh->geometry);
    if (status == SULFUR_STATUS_SUCCESS && image_owner == NULL) {
        status = upload_images(mesh,asset,candidates,candidate_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) status = prepare_mesh_sections(mesh, asset);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_mesh(mesh);
        return status;
    }
    *out = mesh;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_create(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh **out)
{
    return mesh_create(context,asset,NULL,NULL,0U,NULL,NULL,0U,out);
}

sulfur_status sulfur_graphics_mesh_create_from_buffers(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, const sulfur_graphics_geometry_buffers *buffers, sulfur_graphics_mesh **out)
{
    if (buffers == NULL) {
        if (out != NULL) {
            *out = NULL;
        }
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return mesh_create(context, asset, NULL, NULL, 0U, buffers, NULL, 0U, out);
}

sulfur_status sulfur_graphics_mesh_set_geometry_buffers(sulfur_graphics_mesh *mesh,
    const sulfur_graphics_geometry_buffers *buffers)
{
    if (mesh == NULL || buffers == NULL || mesh->base != NULL || buffers->indirect != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_geometry *geometry = mesh->geometry;
    if (mesh->deformers != 0U || geometry->frame_references != 0U) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    if (buffers->vertex_count != geometry->vertex_count || buffers->index_count != geometry->index_count ||
        buffers->topology != geometry->topology || buffers->has_normals != geometry->has_normals ||
        buffers->has_texcoords != geometry->has_texcoords) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_geometry *replacement = NULL;
    sulfur_status status = sulfur_graphics_geometry_create_from_buffers(mesh->context, buffers, &replacement);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    VkResult idle = sulfur_device_queue_wait_idle(mesh->context->device);
    if (idle != VK_SUCCESS) {
        sulfur_graphics_geometry_release_idle(replacement);
        return sulfur_vk_status(idle);
    }
    if (geometry->resident != NULL && !geometry->shared_buffers) {
        replacement->vertices = NULL;
        replacement->indices = NULL;
    } else {
        replacement->vertices = geometry->vertices;
        replacement->indices = geometry->indices;
        replacement->shared_buffers = geometry->shared_buffers;
    }
    geometry->vertices = buffers->vertices;
    geometry->indices = buffers->indices;
    geometry->vertex_offset = buffers->vertex_offset;
    geometry->index_offset = buffers->index_offset;
    geometry->shared_buffers = true;
    geometry->revision = replacement->revision;
    memcpy(geometry->bounds_min, replacement->bounds_min, sizeof geometry->bounds_min);
    memcpy(geometry->bounds_max, replacement->bounds_max, sizeof geometry->bounds_max);
    sulfur_graphics_geometry_release_idle(replacement);
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_create_from_primitive(sulfur_graphics_context *context,
    const sulfur_primitive_mesh *primitive, sulfur_graphics_mesh **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if (context == NULL || primitive == NULL || primitive->section_count == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_mesh_section *sections = calloc(primitive->section_count, sizeof(*sections));
    if (sections == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    sulfur_mesh_asset asset;
    sulfur_status status = sulfur_mesh_asset_from_primitive(primitive, sections, primitive->section_count, &asset);
    if (status == SULFUR_STATUS_SUCCESS) {
        status = sulfur_graphics_mesh_create(context, &asset, out);
    }
    free(sections);
    return status;
}

sulfur_status sulfur_graphics_mesh_create_with_shared_images(sulfur_graphics_mesh *owner, const sulfur_mesh_asset *asset,
    sulfur_graphics_mesh **out)
{
    if (owner == NULL) {
        if (out != NULL) *out = NULL;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return mesh_create(owner->context,asset,owner,NULL,0U,NULL,NULL,0U,out);
}

sulfur_status sulfur_graphics_mesh_create_reusing_images(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh *const *candidates, uint32_t count, sulfur_graphics_mesh **out)
{
    return mesh_create(context,asset,NULL,candidates,count,NULL,NULL,0U,out);
}

sulfur_status sulfur_graphics_mesh_create_scene_resource(sulfur_graphics_context *context, const sulfur_mesh_asset *asset,
    const sulfur_scene *owner, uint32_t index, sulfur_graphics_mesh *image_owner, sulfur_graphics_mesh *const *candidates,
    uint32_t candidate_count, sulfur_graphics_mesh **out)
{
    return mesh_create(context, asset, image_owner, candidates, candidate_count, NULL, owner, index, out);
}

static void release_mesh_sections(sulfur_graphics_mesh *mesh)
{
    for (uint32_t i = 0; i < mesh->reflection_count; ++i)
        (void)sulfur_graphics_environment_destroy(mesh->reflections[i].environment);
    free(mesh->reflections);
    free(mesh->sections);
    free(mesh->backs);
    free(mesh->order);
}

sulfur_status sulfur_graphics_mesh_update_attributes(sulfur_graphics_mesh *mesh,const sulfur_mesh_asset *asset,
    bool replace_geometry)
{
    sulfur_graphics_geometry *geometry = mesh->geometry;
    if (geometry->frame_references != 0) return SULFUR_STATUS_RESOURCE_BUSY;
    const bool layout_changed = asset->section_count != mesh->section_count;
    if (layout_changed && !replace_geometry) return SULFUR_STATUS_INVALID_ARGUMENT;
    replace_geometry |= geometry->resident != NULL && !geometry->shared_buffers;
    if (replace_geometry) {
        sulfur_graphics_geometry *replacement = NULL;
        sulfur_status status = sulfur_graphics_geometry_create_mesh(mesh->context,asset,NULL,&replacement);
        sulfur_graphics_mesh sections = {.context = mesh->context, .images = mesh->images,
            .image_count = mesh->image_count, .section_count = asset->section_count};
        if (status == SULFUR_STATUS_SUCCESS && layout_changed) {
            sections.sections = calloc(asset->section_count, sizeof(*sections.sections));
            status = sections.sections != NULL ? prepare_mesh_sections(&sections, asset) : SULFUR_STATUS_ALLOCATION_FAILED;
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_graphics_geometry_destroy(geometry);
        if (status != SULFUR_STATUS_SUCCESS) {
            if (replacement != NULL) (void)sulfur_graphics_geometry_destroy(replacement);
            release_mesh_sections(&sections);
            return status;
        }
        geometry = mesh->geometry = replacement;
        mesh->source_indices = asset->indices;
        if (layout_changed) {
            release_section_shaders(mesh);
            release_mesh_sections(mesh);
            mesh->sections = sections.sections;
            mesh->section_count = sections.section_count;
            mesh->backs = sections.backs;
            mesh->back_count = sections.back_count;
            mesh->blended_count = sections.blended_count;
            mesh->transmission_count = sections.transmission_count;
            mesh->order = sections.order;
            mesh->reflections = sections.reflections;
            mesh->reflection_count = sections.reflection_count;
            mesh->reflection_capacity = sections.reflection_capacity;
        }
    } else if (!geometry->shared_buffers) {
        if (asset->vertex_count != geometry->vertex_count || asset->indices != mesh->source_indices ||
            (asset->normals != NULL) != geometry->has_normals) return SULFUR_STATUS_UNSUPPORTED;
        const size_t stride = (geometry->has_normals ? SULFUR_GRAPHICS_VERTEX_STRIDE :
            SULFUR_GRAPHICS_VERTEX_STRIDE_WITHOUT_NORMALS)/sizeof(float);
        const size_t bytes = stride*asset->vertex_count*sizeof(float);
        float *storage = malloc(bytes);
        if (storage == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        sulfur_status status = sulfur_buffer_read(geometry->vertices,0,storage,bytes);
        for (uint32_t i = 0; i < asset->vertex_count && status == SULFUR_STATUS_SUCCESS; ++i) {
            float *vertex = storage+i*stride;
            const sulfur_vec3f p = asset->positions[i];
            memcpy(vertex,(float[]){p.x,p.y,p.z},3*sizeof(float));
            if (geometry->has_normals) {
                const sulfur_vec3f n = asset->normals[i];
                memcpy(vertex+SULFUR_GRAPHICS_VERTEX_NORMAL_OFFSET/sizeof(float),(float[]){n.x,n.y,n.z},3*sizeof(float));
            }
        }
        if (status == SULFUR_STATUS_SUCCESS) status = sulfur_buffer_write(geometry->vertices,0,storage,bytes);
        free(storage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    geometry->revision = ++mesh->context->resource_revision;
    mesh->source_positions = asset->positions;
    const sulfur_aabbf bounds = asset->bounds.box;
    memcpy(geometry->bounds_min,(float[]){bounds.min.x,bounds.min.y,bounds.min.z},3*sizeof(float));
    memcpy(geometry->bounds_max,(float[]){bounds.max.x,bounds.max.y,bounds.max.z},3*sizeof(float));
    for (uint32_t i = 0; i < mesh->section_count; ++i) {
        const sulfur_mesh_section *section = &asset->sections[i];
        const uint32_t *indices = asset->indices+section->first_index;
        sulfur_vec3f min = asset->positions[indices[0]], max = min;
        for (uint32_t j = 1; j < section->index_count; ++j) {
            const sulfur_vec3f p = asset->positions[indices[j]];
            min = (sulfur_vec3f){fminf(min.x,p.x),fminf(min.y,p.y),fminf(min.z,p.z)};
            max = (sulfur_vec3f){fmaxf(max.x,p.x),fmaxf(max.y,p.y),fmaxf(max.z,p.z)};
        }
        mesh->sections[i].center = sulfur_vec3f_add(sulfur_vec3f_scale(min,.5f),sulfur_vec3f_scale(max,.5f));
        mesh->sections[i].first_index = section->first_index;
        mesh->sections[i].index_count = section->index_count;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status prepare_variant(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const uint32_t *materials, const sulfur_scene_instance *instance, uint32_t occurrence,
    const sulfur_graphics_mesh *previous, sulfur_graphics_mesh *variant)
{
    variant->sections = calloc(mesh->section_count, sizeof(*variant->sections));
    if (variant->sections == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    variant->context = mesh->context;
    variant->base = mesh;
    variant->geometry = mesh->geometry;
    variant->images = mesh->images;
    variant->image_count = mesh->image_count;
    variant->source_positions = mesh->source_positions;
    variant->source_indices = mesh->source_indices;
    variant->section_count = mesh->section_count;
    variant->instance = instance;
    variant->occurrence = occurrence;
    variant->material_revision = sulfur_scene_instance_material_revision(instance);
    variant->texture_revision = sulfur_scene_instance_texture_revision(instance,occurrence);
    if (variant->texture_revision != 0 || (previous != NULL && previous->texture_revision != 0)) previous = NULL;
    sulfur_scene_material_coverage coverage = {0};
    const sulfur_scene_node *appearance = NULL;
    sulfur_scene_node effective_appearance;
    if (instance != NULL) {
        const sulfur_status status = sulfur_scene_instance_get_material_coverage(instance, occurrence, &coverage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        effective_appearance = sulfur_scene_instance_get_asset(instance)->nodes[occurrence];
        effective_appearance.appearance_texture_transform = sulfur_scene_instance_texture_transform(instance,occurrence);
        appearance = &effective_appearance;
        if (appearance->appearance_texture_transform != NULL) {
            variant->has_texture_transform = true;
            variant->texture_transform = *appearance->appearance_texture_transform;
        }
    }
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        const sulfur_mesh_section *section = &asset->sections[i];
        const uint32_t authored = section->material;
        const uint32_t binding = materials != NULL ? materials[i] : authored;
        if ((authored != UINT32_MAX && authored >= asset->material_count) ||
            (binding != UINT32_MAX && binding >= asset->material_count)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        const sulfur_mesh_material *original = authored != UINT32_MAX ? &asset->materials[authored] : NULL;
        const sulfur_mesh_material *source = binding != UINT32_MAX ? &asset->materials[binding] : NULL;
        uint64_t revision = 0U;
        if (instance != NULL) {
            const sulfur_status status =
                sulfur_scene_instance_resolve_material_at_revision(instance,occurrence,i,NULL,&source,&revision);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        graphics_mesh_section *prepared = &variant->sections[i];
        if (previous != NULL && previous->has_texture_transform == variant->has_texture_transform &&
            (!variant->has_texture_transform || memcmp(&previous->texture_transform,&variant->texture_transform,
                sizeof(variant->texture_transform)) == 0) && previous->sections[i].source_revision == revision &&
            (revision != 0U || previous->sections[i].source_material == source)) {
            *prepared = previous->sections[i];
        } else {
            *prepared = mesh->sections[i];
            if (source != original || revision != 0U || instance == NULL || coverage.enabled || variant->texture_revision != 0 ||
                (appearance != NULL && (appearance->appearance_texture.enabled ||
                    appearance->appearance_texture_transform != NULL))) {
                const sulfur_status status = section_material(variant,asset,section,source,
                    prepared->transparent_vertices,coverage,appearance,&prepared->material);
                if (status != SULFUR_STATUS_SUCCESS) return status;
            }
            prepared->source_material = source;
            prepared->source_revision = revision;
        }
        prepared->single_sided = section->single_sided ||
            (section->material_sidedness && !prepared->material.surface.double_sided);
        variant->transmission_count += graphics_material_transmits(&prepared->material);
        variant->blended_count += prepared->material.surface.coverage == SULFUR_COVERAGE_BLENDED;
        const sulfur_mesh_material *back = NULL;
        uint64_t back_revision = 0;
        if (instance != NULL) {
            const sulfur_status status = sulfur_scene_instance_resolve_back_material_at_revision(
                instance, occurrence, i, NULL, &back, &back_revision);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        } else if (section->has_back_material) {
            if (section->back_material >= asset->material_count) return SULFUR_STATUS_INVALID_ARGUMENT;
            back = &asset->materials[section->back_material];
        }
        const sulfur_status status = prepare_back(variant, asset, i, back, back_revision, coverage, appearance,
            previous != NULL ? sulfur_graphics_mesh_back(previous, i) : NULL);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    if (variant->blended_count + variant->transmission_count != 0U) {
        variant->order = calloc(variant->blended_count + variant->transmission_count, sizeof(*variant->order));
        if (variant->order == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool variant_compatible(const sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset)
{
    return mesh != NULL && asset != NULL && asset->sections != NULL &&
        asset->section_count == mesh->section_count && asset->image_count == mesh->image_count &&
        asset->positions == mesh->source_positions && asset->indices == mesh->source_indices &&
        sulfur_graphics_mesh_images_match(mesh,asset) &&
        (asset->material_count == 0U || asset->materials != NULL);
}

static sulfur_status create_variant(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const uint32_t *materials, const sulfur_scene_instance *instance, uint32_t occurrence, sulfur_graphics_mesh **out)
{
    if (mesh->variants == UINT32_MAX) return SULFUR_STATUS_INVALID_RANGE;
    sulfur_graphics_mesh *variant = calloc(1U, sizeof(*variant));
    if (variant == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    const sulfur_status status = prepare_variant(mesh, asset, materials, instance, occurrence, NULL, variant);
    if (status != SULFUR_STATUS_SUCCESS) {
        release_replacement_textures(variant);
        free(variant->sections);
        free(variant->backs);
        free(variant->order);
        free(variant);
        return status;
    }
    ++mesh->variants;
    *out = variant;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_create_material_variant(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const uint32_t *section_materials, uint32_t count, sulfur_graphics_mesh **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (section_materials == NULL || !variant_compatible(mesh, asset) || count != mesh->section_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return create_variant(mesh, asset, section_materials, NULL, UINT32_MAX, out);
}

sulfur_status sulfur_graphics_mesh_create_occurrence_variant(sulfur_graphics_mesh *mesh,
    const sulfur_scene_instance *instance, uint32_t occurrence, sulfur_graphics_mesh **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    const sulfur_scene_mesh *scene_mesh = sulfur_scene_node_mesh(instance, occurrence);
    if (scene_mesh == NULL || !variant_compatible(mesh, &scene_mesh->geometry) || mesh->base != NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_asset *asset = &scene_mesh->geometry;
    sulfur_scene_material_coverage coverage;
    sulfur_status status = sulfur_scene_instance_get_material_coverage(instance, occurrence, &coverage);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    const sulfur_scene_node *node = &sulfur_scene_instance_get_asset(instance)->nodes[occurrence];
    if (coverage.enabled || node->appearance_texture.enabled ||
        sulfur_scene_instance_texture_revision(instance,occurrence) != 0 ||
        sulfur_scene_instance_texture_transform(instance,occurrence) != NULL) {
        return create_variant(mesh, asset, NULL, instance, occurrence, out);
    }
    for (uint32_t i = 0U; i < asset->section_count; ++i) {
        const sulfur_mesh_material *effective;
        status = sulfur_scene_instance_resolve_material(instance, occurrence, i, NULL, &effective);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        const uint32_t authored = asset->sections[i].material;
        if (authored != UINT32_MAX && authored >= asset->material_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (effective != (authored != UINT32_MAX ? &asset->materials[authored] : NULL)) {
            return create_variant(mesh, asset, NULL, instance, occurrence, out);
        }
        if (mesh->sections[i].material.surface.double_sided) {
            status = sulfur_scene_instance_resolve_back_material_at_revision(instance, occurrence, i, NULL, &effective, NULL);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            const graphics_mesh_section *back = sulfur_graphics_mesh_back(mesh, i);
            if (effective != (back != NULL ? back->source_material : NULL)) {
                return create_variant(mesh, asset, NULL, instance, occurrence, out);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_update_occurrence_variant(sulfur_graphics_mesh *variant,
    const sulfur_scene_instance *instance, uint32_t occurrence)
{
    if (variant == NULL || variant->base == NULL || variant->instance != instance || variant->occurrence != occurrence) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (variant->material_revision == sulfur_scene_instance_material_revision(instance)) return SULFUR_STATUS_SUCCESS;
    const sulfur_scene_mesh *source = sulfur_scene_node_mesh(instance, occurrence);
    if (source == NULL || !variant_compatible(variant->base, &source->geometry)) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_texture_transform *transform = sulfur_scene_instance_texture_transform(instance,occurrence);
    bool changed = variant->texture_revision != sulfur_scene_instance_texture_revision(instance,occurrence) ||
        variant->has_texture_transform != (transform != NULL) ||
        (transform != NULL && memcmp(&variant->texture_transform,transform,sizeof(*transform)) != 0);
    for (uint32_t i = 0U; i < variant->section_count && !changed; ++i) {
        const sulfur_mesh_material *description;
        uint64_t revision;
        sulfur_status status =
            sulfur_scene_instance_resolve_material_at_revision(instance,occurrence,i,NULL,&description,&revision);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        changed = variant->sections[i].source_revision != revision ||
            (revision == 0U && variant->sections[i].source_material != description);
        if (!changed && variant->sections[i].material.surface.double_sided) {
            status = sulfur_scene_instance_resolve_back_material_at_revision(
                instance, occurrence, i, NULL, &description, &revision);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            const graphics_mesh_section *back = sulfur_graphics_mesh_back(variant, i);
            changed = back == NULL ? description != NULL :
                back->source_revision != revision || (revision == 0U && back->source_material != description);
        }
    }
    if (!changed) {
        variant->material_revision = sulfur_scene_instance_material_revision(instance);
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_graphics_mesh updated = {0};
    const sulfur_status status = prepare_variant(variant->base, &source->geometry, NULL, instance, occurrence, variant, &updated);
    if (status == SULFUR_STATUS_SUCCESS) {
        release_replacement_textures(variant);
        variant->replacement_references = updated.replacement_references;
        variant->texture_revision = updated.texture_revision;
        free(variant->sections);
        free(variant->backs);
        free(variant->order);
        variant->sections = updated.sections;
        variant->backs = updated.backs;
        variant->order = updated.order;
        variant->blended_count = updated.blended_count;
        variant->transmission_count = updated.transmission_count;
        variant->back_count = updated.back_count;
        variant->material_revision = updated.material_revision;
        variant->has_texture_transform = updated.has_texture_transform;
        variant->texture_transform = updated.texture_transform;
    } else {
        release_replacement_textures(&updated);
        free(updated.sections);
        free(updated.backs);
        free(updated.order);
    }
    return status;
}

sulfur_status sulfur_graphics_mesh_get_material(const sulfur_graphics_mesh *mesh, uint32_t section,
    sulfur_graphics_lit_material *material)
{
    if (mesh == NULL || material == NULL || section >= mesh->section_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    *material = mesh->sections[section].material;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_set_section_shader(sulfur_graphics_mesh *mesh, uint32_t section,
    const sulfur_graphics_shader_material *material)
{
    if (mesh == NULL || section >= mesh->section_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (material == NULL) {
        if (mesh->section_shaders != NULL) {
            graphics_shader_release_material(&mesh->section_shaders[section]);
            mesh->section_shaders[section] = (sulfur_graphics_shader_material){0};
        }
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_status status = graphics_shader_retain_material(mesh->context, material);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (mesh->section_shaders == NULL) {
        mesh->section_shaders = calloc(mesh->section_count, sizeof(*mesh->section_shaders));
        if (mesh->section_shaders == NULL) {
            graphics_shader_release_material(material);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
    graphics_shader_release_material(&mesh->section_shaders[section]);
    mesh->section_shaders[section] = *material;
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_graphics_shader_material *section_shader(const sulfur_graphics_mesh *mesh, uint32_t section)
{
    for (; mesh != NULL && section < mesh->section_count; mesh = mesh->base) {
        if (mesh->section_shaders != NULL && mesh->section_shaders[section].shader != NULL) {
            return &mesh->section_shaders[section];
        }
    }
    return NULL;
}

static int compare_depth(const void *left, const void *right)
{
    const graphics_mesh_order *a = left, *b = right;
    if (a->depth != b->depth) {
        return (a->depth > b->depth) - (a->depth < b->depth);
    }
    if (a->index != b->index) return (a->index > b->index) - (a->index < b->index);
    return (int)b->back - (int)a->back;
}

static sulfur_status draw_section(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const graphics_mesh_section *section, const sulfur_graphics_shader_material *shader,
    const sulfur_graphics_mesh_draw *draw, bool split, bool back, bool blend)
{
    sulfur_graphics_lit_material lit_material = section->material;
    sulfur_graphics_material *material = &lit_material.surface;
    const uint32_t disabled = draw->disabled_maps;
    const sulfur_graphics_material_map empty = {0};
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_COLORS) != 0U) {
        material->diffuse_map = material->emissive_map = empty;
        if (material->shading != SULFUR_GRAPHICS_SHADING_PBR) {
            material->properties.traditional.ambient_map = material->properties.traditional.specular_map = empty;
        } else {
            lit_material.layer_maps[SULFUR_PBR_SPECULAR_COLOR] = empty;
            lit_material.layer_maps[SULFUR_PBR_SHEEN_COLOR] = empty;
        }
    }
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_OPACITY) != 0U) material->opacity_map = empty;
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_NORMALS) != 0U) {
        material->bump_map = lit_material.normal_map = empty;
        lit_material.layer_maps[SULFUR_PBR_CLEARCOAT_NORMAL] = empty;
        if (material->shading != SULFUR_GRAPHICS_SHADING_PBR) material->properties.traditional.normal_map = empty;
    }
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_SURFACE) != 0U) {
        lit_material.roughness_map = lit_material.metallic_map = lit_material.occlusion_map = empty;
        if (material->shading != SULFUR_GRAPHICS_SHADING_PBR) {
            material->properties.traditional.shininess_map = material->properties.traditional.occlusion_map = empty;
        } else {
            lit_material.layer_maps[SULFUR_PBR_SPECULAR_STRENGTH] = empty;
            lit_material.layer_maps[SULFUR_PBR_CLEARCOAT] = empty;
            lit_material.layer_maps[SULFUR_PBR_CLEARCOAT_ROUGHNESS] = empty;
            lit_material.layer_maps[SULFUR_PBR_SHEEN_ROUGHNESS] = empty;
            lit_material.layer_maps[SULFUR_PBR_ANISOTROPY] = empty;
            for (size_t i = SULFUR_PBR_TRANSMISSION; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
                lit_material.layer_maps[i] = empty;
            }
        }
    }
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_REFLECTION) != 0U) material->reflection_environment = NULL;
    sulfur_graphics_depth_state depth = draw->depth;
    if (split) {
        if (!back && depth.cull == SULFUR_GRAPHICS_CULL_FRONT) return SULFUR_STATUS_SUCCESS;
        depth.cull = back ? SULFUR_GRAPHICS_CULL_FRONT : SULFUR_GRAPHICS_CULL_BACK;
    } else if (section->single_sided) {
        if (depth.cull == SULFUR_GRAPHICS_CULL_FRONT) return SULFUR_STATUS_SUCCESS;
        depth.cull = SULFUR_GRAPHICS_CULL_BACK;
    } else if (depth.cull == SULFUR_GRAPHICS_CULL_BACK && material->double_sided) {
        depth.cull = SULFUR_GRAPHICS_CULL_NONE;
    }
    if (draw->unlit) {
        material->shading = SULFUR_GRAPHICS_SHADING_UNLIT;
    }
    if (blend) {
        material->coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    }
    if (material->coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED) {
        depth.write = false;
    }
    const size_t first_draw = target->draw_count;
    sulfur_status status;
    if (shader != NULL) {
        status = graphics_draw_shader_range(target, geometry, shader, draw->model, draw->view, draw->projection,
            depth, section->topology, section->first_index, section->index_count);
    } else if ((material->shading != SULFUR_GRAPHICS_SHADING_UNLIT &&
        (material->shading == SULFUR_GRAPHICS_SHADING_PBR || draw->lighting != NULL)) ||
        (draw->lighting != NULL && draw->lighting->fog != NULL)) {
        const sulfur_graphics_lighting lighting = {
            .lights = draw->lights, .light_count = draw->light_count,
            .exposure_ev = draw->exposure_ev, .tone_map = draw->tone_map,
        };
        lit_material.receive_shadows &= !draw->ignore_shadows;
        status = sulfur_graphics_draw_lit_range(target, geometry, &lit_material,
            draw->lighting != NULL ? draw->lighting : &lighting,
            draw->model, draw->view, draw->projection, depth, section->topology, section->first_index, section->index_count);
    } else {
        status = sulfur_graphics_draw_material_range(target, geometry, material,
            draw->lights, draw->light_count, draw->model, draw->view, draw->projection, depth,
            section->topology, section->first_index, section->index_count);
    }
    if (status == SULFUR_STATUS_SUCCESS) {
        for (size_t i = first_draw; i < target->draw_count; ++i) target->draws[i].line_width = draw->line_width;
        status = graphics_apply_soft_fade(target, first_draw, &draw->soft, draw->projection);
    }
    return status;
}

sulfur_status sulfur_graphics_mesh_draw_section(sulfur_graphics_target *target, const sulfur_graphics_mesh *mesh,
    uint32_t section, bool back, const sulfur_graphics_shader_material *shader, const sulfur_graphics_mesh_draw *draw,
    bool blend)
{
    sulfur_graphics_geometry *geometry = draw->deformer == NULL ? mesh->geometry :
        sulfur_deformer_draw_geometry(draw->deformer,mesh);
    const graphics_mesh_section *inside = sulfur_graphics_mesh_back(mesh, section);
    const graphics_mesh_section *surface = back ? inside : &mesh->sections[section];
    if (geometry == NULL || surface == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    if (shader == NULL) shader = section_shader(mesh, section);
    return draw_section(target, geometry, surface, shader, draw, inside != NULL, back, blend);
}

sulfur_graphics_depth_state sulfur_graphics_mesh_transform_depth(sulfur_mat4f model, sulfur_graphics_depth_state depth)
{
    const float *m = model.m;
    const sulfur_vec3f x = {m[0], m[4], m[8]}, y = {m[1], m[5], m[9]}, z = {m[2], m[6], m[10]};
    depth.clockwise_front ^= sulfur_vec3f_dot(x, sulfur_vec3f_cross(y, z)) < 0.f;
    return depth;
}

sulfur_status sulfur_graphics_mesh_shadow_casters(const sulfur_graphics_mesh *mesh,
    sulfur_mat4f model, sulfur_graphics_depth_state depth,
    sulfur_graphics_shadow_caster *casters, size_t capacity, size_t *count)
{
    if (mesh == NULL || count == NULL || (casters == NULL && capacity != 0U) ||
        depth.cull < SULFUR_GRAPHICS_CULL_NONE || depth.cull > SULFUR_GRAPHICS_CULL_BACK) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = 0U;
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        const graphics_mesh_section *sides[] = {&mesh->sections[i], sulfur_graphics_mesh_back(mesh, i)};
        for (unsigned side = 0; side < 2 && sides[side] != NULL; ++side) {
            const graphics_mesh_section *section = sides[side];
            const bool split = sides[1] != NULL;
            if (section->topology != SULFUR_GRAPHICS_TRIANGLES ||
                section->material.surface.coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED ||
                (graphics_material_transmits(&section->material) && section->material.layers.optics.transmission == 1.f &&
                    section->material.metallic == 0.f && section->material.layer_maps[SULFUR_PBR_TRANSMISSION].texture == NULL) ||
                ((split || section->single_sided) && side == 0 && depth.cull == SULFUR_GRAPHICS_CULL_FRONT)) continue;
            if (casters != NULL && *count < capacity) {
                casters[*count] = (sulfur_graphics_shadow_caster){.geometry = mesh->geometry, .model = model,
                    .cull = side != 0 ? SULFUR_GRAPHICS_CULL_FRONT :
                        split || section->single_sided ? SULFUR_GRAPHICS_CULL_BACK : depth.cull,
                    .cull_explicit = split, .clockwise_front = depth.clockwise_front,
                    .material = &section->material.surface, .first_index = section->first_index,
                    .index_count = section->index_count};
            }
            ++*count;
        }
    }
    if (casters != NULL && *count > capacity) return SULFUR_STATUS_INVALID_RANGE;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_mesh(sulfur_graphics_target *target,
    const sulfur_graphics_mesh *mesh, const sulfur_graphics_mesh_draw *draw)
{
    if (target == NULL || mesh == NULL || draw == NULL || mesh->context != target->context) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_geometry *geometry = draw->deformer == NULL ? mesh->geometry :
        sulfur_deformer_draw_geometry(draw->deformer, mesh);
    if (geometry == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const bool optical_order = mesh->transmission_count != 0U && !draw->unlit;
    const sulfur_mat4f model_view = sulfur_transform_compose_f32(draw->view, draw->model);
    const sulfur_mat4f model_clip = sulfur_transform_compose_f32(draw->projection, model_view);
    const size_t first_draw = target->draw_count, first_aux = target->aux_count;
    size_t ordered = 0U;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < mesh->section_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const graphics_mesh_section *sides[] = {&mesh->sections[i], sulfur_graphics_mesh_back(mesh, i)};
        const sulfur_graphics_shader_material *shader = section_shader(mesh, i);
        for (unsigned side = 0U; side < 2U && sides[side] != NULL && status == SULFUR_STATUS_SUCCESS; ++side) {
            const graphics_mesh_section *section = sides[side];
            if (section->material.surface.coverage == SULFUR_COVERAGE_BLENDED ||
                (optical_order && shader == NULL && graphics_material_transmits(&section->material))) {
                float depth = 0.f;
                if (optical_order) {
                    depth = graphics_mesh_projected_depth(model_clip, section->center);
                } else {
                    sulfur_vec3f point;
                    status = sulfur_transform_point_f32(model_view, section->center, &point);
                    if (status != SULFUR_STATUS_SUCCESS) {
                        break;
                    }
                    depth = point.z;
                }
                mesh->order[ordered++] = (graphics_mesh_order){i, depth, side != 0U};
            } else {
                status = draw_section(target, geometry, section, shader, draw, sides[1] != NULL, side != 0U, false);
            }
        }
    }
    if (ordered > 1U) {
        qsort(mesh->order, ordered, sizeof(*mesh->order), compare_depth);
    }
    for (size_t i = 0U; i < ordered && status == SULFUR_STATUS_SUCCESS; ++i) {
        const graphics_mesh_order item = mesh->order[i];
        const graphics_mesh_section *back = sulfur_graphics_mesh_back(mesh, item.index);
        status = draw_section(target, geometry, item.back ? back : &mesh->sections[item.index],
            section_shader(mesh, item.index), draw, back != NULL, item.back, false);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_release_draws_from(target, first_draw);
        target->aux_count = first_aux;
    }
    return status;
}

sulfur_status sulfur_graphics_draw_mesh_batch(sulfur_graphics_target *target,
    const sulfur_graphics_mesh_batch_item *items, size_t item_count)
{
    if (target == NULL || (item_count != 0U && items == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0U; i < item_count; ++i) {
        if (items[i].mesh == NULL || items[i].draw == NULL) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        sulfur_status status = sulfur_graphics_draw_mesh(target, items[i].mesh, items[i].draw);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_draw_mesh_instances(sulfur_graphics_target *target, const sulfur_graphics_mesh *mesh,
    const sulfur_graphics_mesh_draw *draw, const sulfur_mat4f *models, uint32_t count)
{
    if (target == NULL || mesh == NULL || draw == NULL || (count != 0 && models == NULL)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (mesh->blended_count != 0) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const size_t first_draw = target->draw_count, first_aux = target->aux_count;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    bool custom_shader = false;
    for (uint32_t i = 0; !custom_shader && i < mesh->section_count; ++i) {
        custom_shader = section_shader(mesh, i) != NULL;
    }
    uint32_t first = 0;
    while (first < count && status == SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_mesh_draw instance = *draw;
        instance.model = models[first];
        instance.depth = sulfur_graphics_mesh_transform_depth(instance.model, draw->depth);
        uint32_t end = first + 1;
        while (!custom_shader && (draw->unlit || mesh->transmission_count == 0U) && end < count && sulfur_graphics_mesh_transform_depth(models[end], draw->depth).clockwise_front ==
            instance.depth.clockwise_front) {
            ++end;
        }
        const size_t batch_start = target->draw_count;
        status = sulfur_graphics_draw_mesh(target, mesh, &instance);
        if (status == SULFUR_STATUS_SUCCESS && end > first + 1U) {
            status = sulfur_graphics_draw_instances(target, batch_start, models + first, NULL, end - first,
                draw->view, draw->projection, SULFUR_COVERAGE_BLENDED);
        }
        first = end;
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        sulfur_graphics_release_draws_from(target, first_draw);
        target->aux_count = first_aux;
    }
    return status;
}

sulfur_status sulfur_graphics_draw_scene_mesh(sulfur_graphics_target *target,
    const sulfur_graphics_mesh *mesh, const sulfur_scene_instance *instance, uint32_t occurrence,
    sulfur_vec3d origin, const sulfur_graphics_mesh_draw *draw)
{
    if (target == NULL || mesh == NULL || draw == NULL || mesh->context != target->context) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    bool visible;
    sulfur_status status = sulfur_scene_instance_get_visible(instance, occurrence, &visible);
    if (status != SULFUR_STATUS_SUCCESS || !visible) {
        return status;
    }
    sulfur_graphics_mesh_draw resolved = *draw;
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(instance);
    if (resolved.line_width == 0) resolved.line_width = asset->nodes[occurrence].line_width;
    status = sulfur_scene_instance_get_render_transform(instance, occurrence, origin, &resolved.model);
    if (status == SULFUR_STATUS_SUCCESS) {
        resolved.depth = sulfur_graphics_mesh_transform_depth(resolved.model,resolved.depth);
        status = sulfur_graphics_draw_mesh(target, mesh, &resolved);
    }
    return status;
}

sulfur_status sulfur_graphics_mesh_get_allocation(const sulfur_graphics_mesh *mesh, uint64_t *bytes)
{
    if (mesh == NULL || bytes == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    uint64_t total = 0U;
    if (mesh->base == NULL) {
        total = mesh->geometry->vertices->allocated_size + mesh->geometry->indices->allocated_size;
        if (mesh->geometry->fog_depths != NULL) total += mesh->geometry->fog_depths->allocated_size;
        if (mesh->geometry->material_attributes != NULL) total += mesh->geometry->material_attributes->allocated_size;
        for (uint32_t i = 0; mesh->image_owner == NULL && i < mesh->image_count; ++i) {
            if (mesh->image_sources[i] == NULL && mesh->images[i] != NULL) {
                total += mesh->images[i]->allocated_size;
                if (mesh->images[i]->numeric_mips != NULL) total += mesh->images[i]->numeric_mips->allocated_size;
            }
        }
    }
    for (uint32_t i = 0U; i < mesh->reflection_count; ++i) {
        sulfur_graphics_environment_stats stats;
        if (sulfur_graphics_environment_get_stats(mesh->reflections[i].environment,&stats) == SULFUR_STATUS_SUCCESS) {
            total += stats.image_bytes;
        }
    }
    *bytes = total;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_graphics_mesh_destroy(sulfur_graphics_mesh *mesh)
{
    if (mesh == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (mesh->deformers != 0U || mesh->variants != 0U || mesh->geometry->frame_references != 0) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    for (uint32_t i = 0; i < mesh->image_count; ++i) {
        if (mesh->images[i] != NULL && mesh->images[i]->frame_references != 0) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    VkResult result = sulfur_device_queue_wait_idle(mesh->context->device);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(result);
    }
    release_mesh(mesh);
    return sulfur_vk_status(result);
}
