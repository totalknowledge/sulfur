#include <sulfur/scene_acoustics.h>
#include <sulfur/scheduler_native.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MAXIMUM_CROSSINGS = 64 };

static const double surface_tolerance = 1e-9;

struct sulfur_scene_acoustic_geometry {
    const sulfur_scene_instance *instance;
    sulfur_audio_acoustic_material fallback;
    sulfur_audio_acoustic_material *materials;
    bool *bound;
    uint32_t material_count;
};

void sulfur_scene_acoustic_geometry_destroy(sulfur_scene_acoustic_geometry *geometry)
{
    if (geometry == NULL) {
        return;
    }
    free(geometry->materials);
    free(geometry->bound);
    free(geometry);
}

sulfur_status sulfur_scene_acoustic_geometry_create(const sulfur_scene_instance *instance,
                                                    const sulfur_audio_acoustic_material *fallback,
                                                    sulfur_scene_acoustic_geometry **geometry)
{
    if (geometry != NULL) {
        *geometry = NULL;
    }
    if (geometry == NULL || instance == NULL ||
        (fallback != NULL && sulfur_audio_acoustic_material_validate(fallback) != SULFUR_STATUS_SUCCESS)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_scene_acoustic_geometry *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->instance = instance;
    created->fallback = fallback != NULL ? *fallback : sulfur_audio_acoustic_material_default();
    *geometry = created;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_set_material(sulfur_scene_acoustic_geometry *geometry, uint32_t material,
                                                          const sulfur_audio_acoustic_material *acoustic)
{
    if (geometry == NULL || material == UINT32_MAX ||
        (acoustic != NULL && sulfur_audio_acoustic_material_validate(acoustic) != SULFUR_STATUS_SUCCESS)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (material >= geometry->material_count) {
        if (acoustic == NULL) {
            return SULFUR_STATUS_SUCCESS;
        }
        uint32_t count = material + 1U;
        sulfur_audio_acoustic_material *materials = realloc(geometry->materials, count * sizeof(*materials));
        if (materials == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        geometry->materials = materials;
        bool *bound = realloc(geometry->bound, count * sizeof(*bound));
        if (bound == NULL) {
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        geometry->bound = bound;
        memset(bound + geometry->material_count, 0, (count - geometry->material_count) * sizeof(*bound));
        geometry->material_count = count;
    }
    geometry->bound[material] = acoustic != NULL;
    if (acoustic != NULL) {
        geometry->materials[material] = *acoustic;
    }
    return SULFUR_STATUS_SUCCESS;
}

static const sulfur_audio_acoustic_material *acoustic_material(const sulfur_scene_acoustic_geometry *geometry,
                                                               uint32_t material)
{
    return material < geometry->material_count && geometry->bound[material] ? &geometry->materials[material]
                                                                           : &geometry->fallback;
}

sulfur_status sulfur_scene_acoustic_geometry_get_material(const sulfur_scene_acoustic_geometry *geometry,
                                                          uint32_t material,
                                                          sulfur_audio_acoustic_material *acoustic)
{
    if (geometry == NULL || acoustic == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *acoustic = *acoustic_material(geometry, material);
    return SULFUR_STATUS_SUCCESS;
}

static double meters_per_unit(const sulfur_scene_acoustic_geometry *geometry)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(geometry->instance);
    return asset != NULL && isfinite(asset->unit_meters) && asset->unit_meters > 0.0 ? asset->unit_meters : 1.0;
}

static bool finite_point(sulfur_vec3d point)
{
    return isfinite(point.x) && isfinite(point.y) && isfinite(point.z);
}

static uint32_t surface_material(const sulfur_scene_acoustic_geometry *geometry, uint32_t occurrence,
                                 uint32_t section)
{
    uint32_t shared = UINT32_MAX;
    const sulfur_mesh_material *value = NULL;
    if (sulfur_scene_instance_resolve_material(geometry->instance, occurrence, section, &shared, &value) !=
        SULFUR_STATUS_SUCCESS) {
        return UINT32_MAX;
    }
    return shared;
}

static sulfur_status nearest_surface(const sulfur_scene_acoustic_geometry *geometry, sulfur_rayd ray,
                                     double max_distance, sulfur_scene_acoustic_hit *hit, bool *found)
{
    sulfur_scene_pick_hit nearest;
    size_t count = 0U;
    sulfur_status status =
        sulfur_scene_instance_intersect(geometry->instance, ray, max_distance, &nearest, 1U, &count);
    *found = status == SULFUR_STATUS_SUCCESS && count == 1U;
    if (!*found) {
        return status;
    }
    sulfur_vec3d normal = nearest.normal;
    if (sulfur_vec3d_dot(normal, ray.direction) > 0.0) {
        normal = sulfur_vec3d_scale(normal, -1.0);
    }
    uint32_t material = surface_material(geometry, nearest.occurrence, nearest.section);
    *hit = (sulfur_scene_acoustic_hit){.distance = nearest.distance,
                                       .point = nearest.position,
                                       .normal = normal,
                                       .occurrence = nearest.occurrence,
                                       .material = material,
                                       .acoustic = *acoustic_material(geometry, material)};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_trace(const sulfur_scene_acoustic_geometry *geometry,
                                                   sulfur_vec3d origin, sulfur_vec3d direction, double max_distance,
                                                   sulfur_scene_acoustic_hit *hit, bool *found)
{
    sulfur_vec3d unit;
    if (geometry == NULL || hit == NULL || found == NULL || !finite_point(origin) || !finite_point(direction) ||
        sulfur_vec3d_normalize(direction, &unit) != SULFUR_STATUS_SUCCESS || isnan(max_distance) ||
        max_distance <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return nearest_surface(geometry, (sulfur_rayd){origin, unit}, fmin(max_distance, DBL_MAX), hit, found);
}

static sulfur_status segment_crossings(const sulfur_scene_acoustic_geometry *geometry, sulfur_vec3d from,
                                       sulfur_vec3d to, sulfur_scene_pick_hit crossings[MAXIMUM_CROSSINGS],
                                       size_t *count)
{
    *count = 0U;
    sulfur_vec3d offset = sulfur_vec3d_sub(to, from);
    double span = sulfur_vec3d_length(offset);
    if (span <= surface_tolerance) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_rayd ray = {from, sulfur_vec3d_scale(offset, 1.0 / span)};
    return sulfur_scene_instance_intersect(geometry->instance, ray, span - surface_tolerance, crossings,
                                           MAXIMUM_CROSSINGS, count);
}

static bool path_blocked(const sulfur_scene_acoustic_geometry *geometry, sulfur_vec3d from, sulfur_vec3d to)
{
    sulfur_vec3d offset = sulfur_vec3d_sub(to, from);
    double span = sulfur_vec3d_length(offset);
    if (span <= 2.0 * surface_tolerance) {
        return false;
    }
    sulfur_scene_pick_hit nearest;
    size_t count = 0U;
    sulfur_rayd ray = {from, sulfur_vec3d_scale(offset, 1.0 / span)};
    return sulfur_scene_instance_intersect(geometry->instance, ray, span - surface_tolerance, &nearest, 1U, &count) ==
               SULFUR_STATUS_SUCCESS &&
           count != 0U;
}

sulfur_status sulfur_scene_acoustic_geometry_transmission(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d from, sulfur_vec3d to,
                                                          float gains[SULFUR_AUDIO_ACOUSTIC_BANDS])
{
    if (geometry == NULL || gains == NULL || !finite_point(from) || !finite_point(to)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        gains[band] = 1.0f;
    }
    sulfur_scene_pick_hit crossings[MAXIMUM_CROSSINGS];
    size_t count = 0U;
    sulfur_status status = segment_crossings(geometry, from, to, crossings, &count);
    double previous = -INFINITY;
    for (size_t index = 0U; index < count && status == SULFUR_STATUS_SUCCESS; index++) {
        double distance = crossings[index].distance;
        if (distance - previous <= surface_tolerance * fmax(1.0, distance)) {
            continue;
        }
        previous = distance;
        const sulfur_audio_acoustic_material *material =
            acoustic_material(geometry, surface_material(geometry, crossings[index].occurrence,
                                                         crossings[index].section));
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            gains[band] *= sqrtf(material->transmission[band]);
        }
    }
    return status;
}

sulfur_scene_acoustic_occlusion_desc sulfur_scene_acoustic_occlusion_desc_default(void)
{
    return (sulfur_scene_acoustic_occlusion_desc){
        .probe_count = 8U,
        .probe_radius = 1.0,
        .detour_gain = {1.0f, 0.8f, 0.6f, 0.45f, 0.3f, 0.2f},
    };
}

static void perpendicular_basis(sulfur_vec3d axis, sulfur_vec3d *first, sulfur_vec3d *second)
{
    sulfur_vec3d helper = fabs(axis.x) < 0.9 ? (sulfur_vec3d){1.0, 0.0, 0.0} : (sulfur_vec3d){0.0, 1.0, 0.0};
    sulfur_vec3d_normalize(sulfur_vec3d_cross(axis, helper), first);
    *second = sulfur_vec3d_cross(axis, *first);
}

static bool valid_occlusion_desc(const sulfur_scene_acoustic_occlusion_desc *desc)
{
    if (desc->probe_count == 0U || desc->probe_count > SULFUR_SCENE_ACOUSTIC_MAX_PROBES ||
        !isfinite(desc->probe_radius) || desc->probe_radius <= 0.0) {
        return false;
    }
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        if (!isfinite(desc->detour_gain[band]) || desc->detour_gain[band] < 0.0f || desc->detour_gain[band] > 1.0f) {
            return false;
        }
    }
    return true;
}

sulfur_status sulfur_scene_acoustic_geometry_occlusion(const sulfur_scene_acoustic_geometry *geometry,
                                                       sulfur_vec3d source, sulfur_vec3d listener,
                                                       const sulfur_scene_acoustic_occlusion_desc *desc,
                                                       sulfur_scene_acoustic_occlusion *occlusion)
{
    if (geometry == NULL || desc == NULL || occlusion == NULL || !valid_occlusion_desc(desc)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = sulfur_scene_acoustic_geometry_transmission(geometry, listener, source,
                                                                       occlusion->transmission);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    occlusion->obstruction = 0.0f;
    occlusion->occlusion = 0.0f;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        occlusion->gains[band] = 1.0f;
    }
    if (!path_blocked(geometry, listener, source)) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_vec3d axis;
    sulfur_vec3d first = {0.0, 0.0, 0.0};
    sulfur_vec3d second = {0.0, 0.0, 0.0};
    if (sulfur_vec3d_normalize(sulfur_vec3d_sub(source, listener), &axis) == SULFUR_STATUS_SUCCESS) {
        perpendicular_basis(axis, &first, &second);
    }
    double radius = desc->probe_radius / meters_per_unit(geometry);
    uint32_t open = 0U;
    for (uint32_t probe = 0U; probe < desc->probe_count; probe++) {
        double angle = 2.0 * SULFUR_MATH_PI_F64 * (double)probe / (double)desc->probe_count;
        sulfur_vec3d offset = sulfur_vec3d_add(sulfur_vec3d_scale(first, radius * cos(angle)),
                                               sulfur_vec3d_scale(second, radius * sin(angle)));
        sulfur_vec3d detour = sulfur_vec3d_add(source, offset);
        if (!path_blocked(geometry, listener, detour) && !path_blocked(geometry, detour, source)) {
            open++;
        }
    }
    float open_share = (float)open / (float)desc->probe_count;
    occlusion->obstruction = 1.0f;
    occlusion->occlusion = 1.0f - open_share;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        float through = occlusion->transmission[band];
        occlusion->gains[band] = through + (1.0f - through) * open_share * desc->detour_gain[band];
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_scene_acoustic_ray_desc sulfur_scene_acoustic_ray_desc_default(void)
{
    return (sulfur_scene_acoustic_ray_desc){.ray_count = 4096U,
                                            .max_order = 32U,
                                            .listener_radius = 0.5,
                                            .speed_of_sound = 343.0,
                                            .bin_seconds = 0.01,
                                            .bin_count = 200U};
}

static bool valid_ray_desc(const sulfur_scene_acoustic_ray_desc *desc)
{
    return desc->ray_count > 0U && isfinite(desc->listener_radius) && desc->listener_radius > 0.0 &&
           isfinite(desc->speed_of_sound) && desc->speed_of_sound > 0.0 && isfinite(desc->bin_seconds) &&
           desc->bin_seconds > 0.0 && desc->bin_count > 0U &&
           desc->bin_count <= SIZE_MAX / (SULFUR_AUDIO_ACOUSTIC_BANDS * sizeof(float));
}

typedef struct energy_trace {
    const sulfur_scene_acoustic_geometry *geometry;
    const sulfur_scene_acoustic_ray_desc *desc;
    sulfur_vec3d source;
    sulfur_vec3d listener;
    double radius;
    double seconds_per_unit;
    float *histograms[SULFUR_SCHEDULER_NATIVE_MAX_WORKERS];
    bool failed[SULFUR_SCHEDULER_NATIVE_MAX_WORKERS];
} energy_trace;

static void deposit(const energy_trace *trace, float *energies, double path,
                    const float energy[SULFUR_AUDIO_ACOUSTIC_BANDS], double scale)
{
    double bin = floor(path * trace->seconds_per_unit / trace->desc->bin_seconds);
    if (bin < 0.0 || bin >= (double)trace->desc->bin_count) {
        return;
    }
    float *slot = &energies[(size_t)bin * SULFUR_AUDIO_ACOUSTIC_BANDS];
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        slot[band] += (float)(energy[band] * scale);
    }
}

static void trace_ray(const energy_trace *trace, uint32_t ray, float *energies)
{
    const sulfur_scene_acoustic_ray_desc *desc = trace->desc;
    double radius_squared = trace->radius * trace->radius;
    double golden_angle = SULFUR_MATH_PI_F64 * (3.0 - sqrt(5.0));
    double height = 1.0 - 2.0 * ((double)ray + 0.5) / (double)desc->ray_count;
    double ring = sqrt(fmax(0.0, 1.0 - height * height));
    sulfur_vec3d direction = {ring * cos(golden_angle * ray), height, ring * sin(golden_angle * ray)};
    sulfur_vec3d origin = trace->source;
    float energy[SULFUR_AUDIO_ACOUSTIC_BANDS];
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        energy[band] = 1.0f / (float)desc->ray_count;
    }
    double travelled = 0.0;
    for (uint32_t order = 0U; order <= desc->max_order; order++) {
        sulfur_scene_acoustic_hit hit;
        bool found = false;
        nearest_surface(trace->geometry, (sulfur_rayd){origin, direction}, DBL_MAX, &hit, &found);
        if (order > 0U) {
            sulfur_vec3d toward = sulfur_vec3d_sub(trace->listener, origin);
            double along = sulfur_vec3d_dot(toward, direction);
            double limit = found ? hit.distance : INFINITY;
            if (along > 0.0 && along < limit && sulfur_vec3d_length_sq(toward) - along * along <= radius_squared) {
                deposit(trace, energies, travelled + along, energy, 1.0);
            }
        }
        if (!found) {
            return;
        }
        travelled += hit.distance;
        sulfur_vec3d offset = sulfur_vec3d_sub(trace->listener, hit.point);
        double distance = sulfur_vec3d_length(offset);
        double facing = distance > 0.0 ? sulfur_vec3d_dot(offset, hit.normal) / distance : 0.0;
        bool visible = facing > 0.0 && !path_blocked(trace->geometry, hit.point, trace->listener);
        float diffuse[SULFUR_AUDIO_ACOUSTIC_BANDS];
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            float reflected = energy[band] * (1.0f - hit.acoustic.absorption[band]);
            diffuse[band] = reflected * hit.acoustic.scattering[band];
            energy[band] = reflected - diffuse[band];
        }
        if (visible) {
            double share = distance > trace->radius ? facing * radius_squared / (distance * distance) : 1.0;
            deposit(trace, energies, travelled + distance, diffuse, share);
        }
        direction = sulfur_vec3d_sub(direction,
                                     sulfur_vec3d_scale(hit.normal, 2.0 * sulfur_vec3d_dot(direction, hit.normal)));
        origin = hit.point;
    }
}

static void trace_rays(void *user, uint64_t first, uint64_t end, uint32_t worker)
{
    energy_trace *trace = user;
    if (trace->histograms[worker] == NULL) {
        trace->histograms[worker] = calloc(trace->desc->bin_count * SULFUR_AUDIO_ACOUSTIC_BANDS, sizeof(float));
    }
    if (trace->histograms[worker] == NULL) {
        trace->failed[worker] = true;
        return;
    }
    for (uint64_t ray = first; ray < end; ray++) {
        trace_ray(trace, (uint32_t)ray, trace->histograms[worker]);
    }
}

sulfur_status sulfur_scene_acoustic_geometry_trace_energy(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d source, sulfur_vec3d listener,
                                                          const sulfur_scene_acoustic_ray_desc *desc,
                                                          float *energies)
{
    if (geometry == NULL || desc == NULL || energies == NULL || !valid_ray_desc(desc) || !finite_point(source) ||
        !finite_point(listener) || !sulfur_scene_instance_is_evaluated(geometry->instance)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t values = desc->bin_count * SULFUR_AUDIO_ACOUSTIC_BANDS;
    memset(energies, 0, values * sizeof(float));
    double meters = meters_per_unit(geometry);
    energy_trace trace = {.geometry = geometry,
                          .desc = desc,
                          .source = source,
                          .listener = listener,
                          .radius = desc->listener_radius / meters,
                          .seconds_per_unit = meters / desc->speed_of_sound};
    double direct = sulfur_vec3d_length(sulfur_vec3d_sub(listener, source));
    if (!path_blocked(geometry, source, listener)) {
        const float unit[SULFUR_AUDIO_ACOUSTIC_BANDS] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
        double share = direct > trace.radius ? trace.radius * trace.radius / (4.0 * direct * direct) : 1.0;
        deposit(&trace, energies, direct, unit, share);
    }
    uint32_t workers = sulfur_scheduler_run_native(desc->ray_count, 4096.0 * desc->ray_count * (desc->max_order + 1U),
                                                   trace_rays, &trace);
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t worker = 0U; worker < workers; worker++) {
        if (trace.failed[worker]) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
        for (size_t index = 0U; trace.histograms[worker] != NULL && index < values; index++) {
            energies[index] += trace.histograms[worker][index];
        }
        free(trace.histograms[worker]);
    }
    return status;
}

static sulfur_vec3d world_vertex(sulfur_mat4d world, sulfur_vec3f position)
{
    sulfur_vec3d point = {position.x, position.y, position.z};
    sulfur_transform_point_f64(world, point, &point);
    return point;
}

typedef struct acoustic_region {
    const sulfur_sdf_primitived *shape;
    sulfur_mat4d world_to_shape;
} acoustic_region;

static bool inside_region(const acoustic_region *region, sulfur_vec3d a, sulfur_vec3d b, sulfur_vec3d c)
{
    if (region == NULL) {
        return true;
    }
    sulfur_vec3d centroid = sulfur_vec3d_scale(sulfur_vec3d_add(sulfur_vec3d_add(a, b), c), 1.0 / 3.0);
    sulfur_vec3d local = centroid;
    sulfur_transform_point_f64(region->world_to_shape, centroid, &local);
    double tolerance = 1e-5 * (1.0 + sulfur_vec3d_length(local));
    return sulfur_sdf_eval_point_f64(local, region->shape, 1U) <= tolerance;
}

static sulfur_status measure_room(const sulfur_scene_acoustic_geometry *geometry, const acoustic_region *region,
                                  sulfur_audio_acoustic_surface *surfaces, size_t surface_capacity,
                                  sulfur_scene_acoustic_room *room)
{
    if (geometry == NULL || room == NULL || (surfaces == NULL && surface_capacity > 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(geometry->instance);
    if (asset == NULL || !sulfur_scene_instance_is_evaluated(geometry->instance)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    size_t fallback = asset->material_count;
    if (surface_capacity <= fallback) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t index = 0U; index <= fallback; index++) {
        surfaces[index] = (sulfur_audio_acoustic_surface){.material = *acoustic_material(geometry, (uint32_t)index),
                                                          .area = 0.0};
    }
    surfaces[fallback].material = geometry->fallback;
    double meters = meters_per_unit(geometry);
    double volume = 0.0;
    double area = 0.0;
    for (uint32_t occurrence = 0U; occurrence < asset->node_count; occurrence++) {
        const sulfur_scene_mesh *mesh = sulfur_scene_node_mesh(geometry->instance, occurrence);
        bool visible = false;
        sulfur_mat4d world;
        if (mesh == NULL || mesh->geometry.positions == NULL || mesh->geometry.indices == NULL ||
            sulfur_scene_instance_get_visible(geometry->instance, occurrence, &visible) != SULFUR_STATUS_SUCCESS ||
            !visible ||
            sulfur_scene_instance_get_world_f64(geometry->instance, occurrence, NULL, &world) != SULFUR_STATUS_SUCCESS) {
            continue;
        }
        const sulfur_mesh_asset *shape = &mesh->geometry;
        for (uint32_t section = 0U; section < shape->section_count; section++) {
            const sulfur_mesh_section *part = &shape->sections[section];
            if (part->topology != SULFUR_MESH_TRIANGLES || part->first_index > shape->index_count ||
                shape->index_count - part->first_index < part->index_count) {
                continue;
            }
            uint32_t material = surface_material(geometry, occurrence, section);
            size_t slot = material < fallback ? material : fallback;
            const uint32_t *indices = shape->indices + part->first_index;
            for (uint32_t corner = 0U; corner + 2U < part->index_count; corner += 3U) {
                if (indices[corner] >= shape->vertex_count || indices[corner + 1U] >= shape->vertex_count ||
                    indices[corner + 2U] >= shape->vertex_count) {
                    continue;
                }
                sulfur_vec3d a = world_vertex(world, shape->positions[indices[corner]]);
                sulfur_vec3d b = world_vertex(world, shape->positions[indices[corner + 1U]]);
                sulfur_vec3d c = world_vertex(world, shape->positions[indices[corner + 2U]]);
                if (!inside_region(region, a, b, c)) {
                    continue;
                }
                double triangle_area =
                    0.5 * sulfur_vec3d_length(sulfur_vec3d_cross(sulfur_vec3d_sub(b, a), sulfur_vec3d_sub(c, a))) *
                    meters * meters;
                volume += sulfur_vec3d_dot(a, sulfur_vec3d_cross(b, c)) / 6.0;
                area += triangle_area;
                surfaces[slot].area += triangle_area;
            }
        }
    }
    *room = (sulfur_scene_acoustic_room){.volume = fabs(volume) * meters * meters * meters,
                                         .area = area,
                                         .surface_count = fallback + 1U};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_room(const sulfur_scene_acoustic_geometry *geometry,
                                                  sulfur_audio_acoustic_surface *surfaces, size_t surface_capacity,
                                                  sulfur_scene_acoustic_room *room)
{
    return measure_room(geometry, NULL, surfaces, surface_capacity, room);
}

static double shape_volume(const sulfur_sdf_primitived *shape)
{
    double sphere = 4.0 / 3.0 * SULFUR_MATH_PI_F64 * shape->radius * shape->radius * shape->radius;
    if (shape->type == SULFUR_SDF_BOX) {
        return 8.0 * shape->p1.x * shape->p1.y * shape->p1.z;
    }
    if (shape->type == SULFUR_SDF_CAPSULE) {
        return sphere + SULFUR_MATH_PI_F64 * shape->radius * shape->radius *
                            sulfur_vec3d_distance(shape->p0, shape->p1);
    }
    return sphere;
}

sulfur_status sulfur_scene_acoustic_geometry_room_within(const sulfur_scene_acoustic_geometry *geometry,
                                                         uint32_t occurrence, const sulfur_sdf_primitived *shape,
                                                         sulfur_audio_acoustic_surface *surfaces,
                                                         size_t surface_capacity, sulfur_scene_acoustic_room *room)
{
    sulfur_mat4d world = sulfur_mat4d_identity();
    if (geometry == NULL || shape == NULL || isnan(sulfur_sdf_eval_point_f64((sulfur_vec3d){0.0, 0.0, 0.0}, shape, 1U)) ||
        (occurrence != UINT32_MAX &&
         sulfur_scene_instance_get_world_f64(geometry->instance, occurrence, &world, NULL) != SULFUR_STATUS_SUCCESS)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    acoustic_region region = {.shape = shape};
    if (sulfur_transform_inverse_f64(world, &region.world_to_shape) != SULFUR_STATUS_SUCCESS) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = measure_room(geometry, &region, surfaces, surface_capacity, room);
    if (status == SULFUR_STATUS_SUCCESS) {
        double meters = meters_per_unit(geometry);
        room->volume = shape_volume(shape) * fabs(sulfur_mat4d_determinant(world)) * meters * meters * meters;
    }
    return status;
}
