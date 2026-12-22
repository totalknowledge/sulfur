#include <sulfur/math.h>
#include <sulfur/scene_acoustics.h>
#include <sulfur/scheduler_native.h>

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

enum { MAXIMUM_CROSSINGS = 64 };

static const double surface_tolerance = 1e-9;

typedef struct acoustic_definition {
    sulfur_audio_acoustic_material material;
    bool bound;
} acoustic_definition;

struct sulfur_scene_acoustic_geometry {
    const sulfur_scene_instance *instance;
    sulfur_audio_acoustic_material fallback;
    sulfur_audio_acoustic_material *materials;
    bool *bound;
    uint32_t material_count;
    acoustic_definition *definitions;
    uint32_t definition_count;
};

void sulfur_scene_acoustic_geometry_destroy(sulfur_scene_acoustic_geometry *geometry)
{
    if (geometry == NULL) {
        return;
    }
    free(geometry->materials);
    free(geometry->bound);
    free(geometry->definitions);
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

sulfur_status sulfur_scene_acoustic_geometry_set_definition_material(sulfur_scene_acoustic_geometry *geometry,
    uint32_t definition,const sulfur_audio_acoustic_material *acoustic)
{
    if (geometry == NULL || definition >= sulfur_scene_definition_slots(sulfur_scene_instance_get_asset(geometry->instance)) ||
        (acoustic != NULL && sulfur_audio_acoustic_material_validate(acoustic) != SULFUR_STATUS_SUCCESS)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (definition >= geometry->definition_count) {
        if (acoustic == NULL) return SULFUR_STATUS_SUCCESS;
        const uint32_t count = definition+1U;
        acoustic_definition *definitions = realloc(geometry->definitions,(size_t)count*sizeof(*definitions));
        if (definitions == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        memset(definitions+geometry->definition_count,0,(count-geometry->definition_count)*sizeof(*definitions));
        geometry->definitions = definitions;
        geometry->definition_count = count;
    }
    acoustic_definition *entry = &geometry->definitions[definition];
    entry->bound = acoustic != NULL;
    if (acoustic != NULL) entry->material = *acoustic;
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
    double units = 1.0;
    (void)sulfur_scene_instance_get_axes(geometry->instance, NULL, &units);
    return units;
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

static const sulfur_audio_acoustic_material *surface_acoustic(const sulfur_scene_acoustic_geometry *geometry,
    uint32_t occurrence,uint32_t material)
{
    uint32_t definition;
    if (geometry->definition_count != 0 &&
        sulfur_scene_get_occurrence_definition(sulfur_scene_instance_get_asset(geometry->instance),occurrence,&definition) ==
        SULFUR_STATUS_SUCCESS && definition < geometry->definition_count && geometry->definitions[definition].bound)
        return &geometry->definitions[definition].material;
    return acoustic_material(geometry,material);
}

static sulfur_scene_acoustic_hit acoustic_hit(const sulfur_scene_acoustic_geometry *geometry, sulfur_rayd ray,
                                               sulfur_vec3d point, sulfur_vec3d normal, double distance,
                                               uint32_t occurrence, uint32_t material)
{
    if (sulfur_vec3d_dot(normal, ray.direction) > 0.0) {
        normal = sulfur_vec3d_scale(normal, -1.0);
    }
    return (sulfur_scene_acoustic_hit){.distance = distance,
                                       .point = point,
                                       .normal = normal,
                                       .occurrence = occurrence,
                                       .material = material,
                                       .acoustic = *surface_acoustic(geometry, occurrence, material)};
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
    *hit = acoustic_hit(geometry, ray, nearest.position, nearest.normal, nearest.distance,
                        nearest.occurrence, surface_material(geometry, nearest.occurrence, nearest.section));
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
            surface_acoustic(geometry,crossings[index].occurrence,
                surface_material(geometry,crossings[index].occurrence,crossings[index].section));
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            gains[band] *= sqrtf(material->transmission[band]);
        }
    }
    return status;
}

sulfur_scene_acoustic_occlusion_description sulfur_scene_acoustic_occlusion_description_default(void)
{
    return (sulfur_scene_acoustic_occlusion_description){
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

static bool valid_occlusion_desc(const sulfur_scene_acoustic_occlusion_description *desc)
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
                                                       const sulfur_scene_acoustic_occlusion_description *desc,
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

sulfur_scene_acoustic_ray_description sulfur_scene_acoustic_ray_description_default(void)
{
    return (sulfur_scene_acoustic_ray_description){.ray_count = 4096U,
                                            .max_order = 32U,
                                            .listener_radius = 0.5,
                                            .speed_of_sound = 343.0,
                                            .bin_seconds = 0.01,
                                            .bin_count = 200U};
}

static bool valid_ray_desc(const sulfur_scene_acoustic_ray_description *desc)
{
    return desc->ray_count > 0U && isfinite(desc->listener_radius) && desc->listener_radius > 0.0 &&
           isfinite(desc->speed_of_sound) && desc->speed_of_sound > 0.0 && isfinite(desc->bin_seconds) &&
           desc->bin_seconds > 0.0 && desc->bin_count > 0U &&
           desc->bin_count <= SIZE_MAX / (SULFUR_AUDIO_ACOUSTIC_BANDS * sizeof(float));
}

typedef struct energy_trace {
    const sulfur_scene_acoustic_geometry *geometry;
    const sulfur_scene_acoustic_ray_description *desc;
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

typedef struct acoustic_ray_state {
    sulfur_rayd ray;
    double travelled;
    float energy[SULFUR_AUDIO_ACOUSTIC_BANDS];
} acoustic_ray_state;

static acoustic_ray_state start_ray(const energy_trace *trace, uint32_t ray)
{
    const sulfur_scene_acoustic_ray_description *desc = trace->desc;
    double golden_angle = SULFUR_MATH_PI_F64 * (3.0 - sqrt(5.0));
    double height = 1.0 - 2.0 * ((double)ray + 0.5) / (double)desc->ray_count;
    double ring = sqrt(fmax(0.0, 1.0 - height * height));
    acoustic_ray_state state = {.ray = {trace->source,
                                      {ring * cos(golden_angle * ray), height, ring * sin(golden_angle * ray)}}};
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        state.energy[band] = 1.0f / (float)desc->ray_count;
    }
    return state;
}

static void trace_bounce(const energy_trace *trace, uint64_t order, const sulfur_scene_acoustic_hit *hit,
                          acoustic_ray_state *state, float *energies)
{
    double radius_squared = trace->radius * trace->radius;
    sulfur_vec3d origin = state->ray.origin;
    sulfur_vec3d direction = state->ray.direction;
    if (order > 0U) {
        sulfur_vec3d toward = sulfur_vec3d_sub(trace->listener, origin);
        double along = sulfur_vec3d_dot(toward, direction);
        double limit = hit != NULL ? hit->distance : INFINITY;
        if (along > 0.0 && along < limit && sulfur_vec3d_length_sq(toward) - along * along <= radius_squared) {
            deposit(trace, energies, state->travelled + along, state->energy, 1.0);
        }
    }
    if (hit == NULL) {
        return;
    }
    state->travelled += hit->distance;
    sulfur_vec3d offset = sulfur_vec3d_sub(trace->listener, hit->point);
    double distance = sulfur_vec3d_length(offset);
    double facing = distance > 0.0 ? sulfur_vec3d_dot(offset, hit->normal) / distance : 0.0;
    float diffuse[SULFUR_AUDIO_ACOUSTIC_BANDS];
    bool has_diffuse = false;
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        float reflected = state->energy[band] * (1.0f - hit->acoustic.absorption[band]);
        diffuse[band] = reflected * hit->acoustic.scattering[band];
        state->energy[band] = reflected - diffuse[band];
        has_diffuse |= diffuse[band] > 0.0f;
    }
    if (has_diffuse && facing > 0.0 && !path_blocked(trace->geometry, hit->point, trace->listener)) {
        double share = distance > trace->radius ? facing * radius_squared / (distance * distance) : 1.0;
        deposit(trace, energies, state->travelled + distance, diffuse, share);
    }
    state->ray = (sulfur_rayd){hit->point, sulfur_vec3d_sub(direction,
        sulfur_vec3d_scale(hit->normal, 2.0 * sulfur_vec3d_dot(direction, hit->normal)))};
}

static void trace_ray(const energy_trace *trace, uint32_t ray, float *energies)
{
    acoustic_ray_state state = start_ray(trace, ray);
    for (uint64_t order = 0U; order <= trace->desc->max_order; order++) {
        sulfur_scene_acoustic_hit hit;
        bool found = false;
        nearest_surface(trace->geometry, state.ray, DBL_MAX, &hit, &found);
        trace_bounce(trace, order, found ? &hit : NULL, &state, energies);
        if (!found) {
            break;
        }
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

static sulfur_vec3d world_vertex(sulfur_mat4d world, sulfur_vec3f position)
{
    sulfur_vec3d point = {position.x, position.y, position.z};
    sulfur_transform_point_f64(world, point, &point);
    return point;
}

typedef bool (*acoustic_triangle_visit)(void *user, sulfur_triangled triangle, uint32_t occurrence,
                                         uint32_t material);

static bool visit_triangles(const sulfur_scene_acoustic_geometry *geometry, sulfur_vec3d origin,
                            acoustic_triangle_visit visit, void *user, bool for_rays)
{
    const sulfur_scene_asset *asset = sulfur_scene_instance_get_asset(geometry->instance);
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
        if (for_rays) {
            sulfur_mat4d inverse;
            world.m[3] -= origin.x;
            world.m[7] -= origin.y;
            world.m[11] -= origin.z;
            if (sulfur_transform_inverse_f64(world, &inverse) != SULFUR_STATUS_SUCCESS) {
                continue;
            }
        }
        const sulfur_mesh_asset *shape = &mesh->geometry;
        for (uint32_t section = 0U; section < shape->section_count; section++) {
            const sulfur_mesh_section *part = &shape->sections[section];
            if (part->topology != SULFUR_MESH_TRIANGLES || part->first_index > shape->index_count ||
                shape->index_count - part->first_index < part->index_count) {
                continue;
            }
            uint32_t material = surface_material(geometry, occurrence, section);
            const uint32_t *indices = shape->indices + part->first_index;
            for (uint32_t corner = 0U; corner + 2U < part->index_count; corner += 3U) {
                uint32_t a = indices[corner], b = indices[corner + 1U], c = indices[corner + 2U];
                if (a >= shape->vertex_count || b >= shape->vertex_count || c >= shape->vertex_count) {
                    continue;
                }
                sulfur_triangled triangle = {world_vertex(world, shape->positions[a]),
                                             world_vertex(world, shape->positions[b]),
                                             world_vertex(world, shape->positions[c])};
                if (!visit(user, triangle, occurrence, material)) {
                    return false;
                }
            }
        }
    }
    return true;
}

typedef struct acoustic_triangle_surface {
    uint32_t occurrence;
    uint32_t material;
} acoustic_triangle_surface;

typedef struct acoustic_triangle_batch {
    uint32_t count;
    sulfur_triangled *triangles;
    acoustic_triangle_surface *surfaces;
} acoustic_triangle_batch;

static bool collect_triangle(void *user, sulfur_triangled triangle, uint32_t occurrence, uint32_t material)
{
    acoustic_triangle_batch *batch = user;
    if (batch->count == UINT32_MAX) {
        return false;
    }
    if (batch->triangles != NULL) {
        batch->triangles[batch->count] = triangle;
        batch->surfaces[batch->count] = (acoustic_triangle_surface){occurrence, material};
    }
    batch->count++;
    return true;
}

static bool batch_hit(const energy_trace *trace, const acoustic_triangle_batch *batch, sulfur_rayd ray,
                      sulfur_vec3d unit_direction, sulfur_ray_hitd nearest, sulfur_scene_acoustic_hit *hit)
{
    if (nearest.hit_count == 0U) {
        return false;
    }
    if (nearest.closest_triangle < batch->count && isfinite(nearest.t) && nearest.t > 1e-8 &&
        nearest.u > 1e-12 && nearest.v > 1e-12 && nearest.u + nearest.v < 1.0 - 1e-12) {
        sulfur_triangled triangle = batch->triangles[nearest.closest_triangle];
        sulfur_vec3d normal;
        if (sulfur_vec3d_normalize(sulfur_vec3d_cross(sulfur_vec3d_sub(triangle.v1, triangle.v0),
                                                    sulfur_vec3d_sub(triangle.v2, triangle.v0)),
                                    &normal) == SULFUR_STATUS_SUCCESS) {
            acoustic_triangle_surface surface = batch->surfaces[nearest.closest_triangle];
            sulfur_vec3d point = sulfur_vec3d_add(ray.origin, sulfur_vec3d_scale(unit_direction, nearest.t));
            *hit = acoustic_hit(trace->geometry, ray, point, normal, nearest.t, surface.occurrence, surface.material);
            return true;
        }
    }
    bool found = false;
    nearest_surface(trace->geometry, ray, DBL_MAX, hit, &found);
    return found;
}

static bool trace_batched(const energy_trace *trace, const sulfur_math_executor *executor, float *energies, size_t values)
{
    acoustic_triangle_batch batch = {0};
    if (!visit_triangles(trace->geometry, trace->source, collect_triangle, &batch, true) || batch.count == 0U) {
        return false;
    }
    uint32_t ray_count = trace->desc->ray_count;
    uint32_t triangle_count = batch.count;
    batch.triangles = calloc(triangle_count, sizeof(*batch.triangles));
    batch.surfaces = calloc(triangle_count, sizeof(*batch.surfaces));
    acoustic_ray_state *states = calloc(ray_count, sizeof(*states));
    sulfur_rayd *rays = calloc(ray_count, sizeof(*rays));
    sulfur_ray_hitd *hits = calloc(ray_count, sizeof(*hits));
    float *reflected = calloc(values, sizeof(*reflected));
    bool complete = false;
    if (batch.triangles == NULL || batch.surfaces == NULL || states == NULL || rays == NULL || hits == NULL ||
        reflected == NULL) {
        goto cleanup;
    }
    batch.count = 0U;
    visit_triangles(trace->geometry, trace->source, collect_triangle, &batch, true);
    for (uint32_t index = 0U; index < ray_count; index++) {
        states[index] = start_ray(trace, index);
    }
    for (uint64_t order = 0U; order <= trace->desc->max_order && ray_count != 0U; order++) {
        for (uint32_t index = 0U; index < ray_count; index++) {
            rays[index].origin = sulfur_vec3d_sub(states[index].ray.origin, trace->source);
            if (sulfur_vec3d_normalize(states[index].ray.direction, &rays[index].direction) != SULFUR_STATUS_SUCCESS) {
                goto cleanup;
            }
        }
        if (executor->intersect_triangles_f64(executor->context, rays, ray_count, batch.triangles, triangle_count, hits) !=
            SULFUR_STATUS_SUCCESS) {
            goto cleanup;
        }
        uint32_t remaining = 0U;
        for (uint32_t index = 0U; index < ray_count; index++) {
            sulfur_scene_acoustic_hit hit;
            bool found = batch_hit(trace, &batch, states[index].ray, rays[index].direction, hits[index], &hit);
            trace_bounce(trace, order, found ? &hit : NULL, &states[index], reflected);
            if (found) {
                states[remaining++] = states[index];
            }
        }
        ray_count = remaining;
    }
    for (size_t index = 0U; index < values; index++) {
        energies[index] += reflected[index];
    }
    complete = true;

cleanup:
    free(reflected);
    free(hits);
    free(rays);
    free(states);
    free(batch.surfaces);
    free(batch.triangles);
    return complete;
}

static sulfur_status trace_energy(const sulfur_scene_acoustic_geometry *geometry,
    const sulfur_math_executor *executor, sulfur_vec3d source, sulfur_vec3d listener,
    const sulfur_scene_acoustic_ray_description *desc, float *energies, bool reflections_only)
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
    if (!reflections_only && !path_blocked(geometry, source, listener)) {
        const float unit[SULFUR_AUDIO_ACOUSTIC_BANDS] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
        double share = direct > trace.radius ? trace.radius * trace.radius / (4.0 * direct * direct) : 1.0;
        deposit(&trace, energies, direct, unit, share);
    }
    if (executor != NULL && executor->intersect_triangles_f64 != NULL &&
        trace_batched(&trace, executor, energies, values)) {
        return SULFUR_STATUS_SUCCESS;
    }
    uint32_t workers = sulfur_scheduler_run_native(desc->ray_count, 4096.0 * desc->ray_count * (desc->max_order + 1.0),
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

sulfur_status sulfur_scene_acoustic_geometry_trace_energy_accelerated(const sulfur_scene_acoustic_geometry *geometry,
                                                                     const sulfur_math_executor *executor,
                                                                     sulfur_vec3d source, sulfur_vec3d listener,
                                                                     const sulfur_scene_acoustic_ray_description *desc,
                                                                     float *energies)
{
    return trace_energy(geometry,executor,source,listener,desc,energies,false);
}

sulfur_status sulfur_scene_acoustic_geometry_trace_reflections(const sulfur_scene_acoustic_geometry *geometry,
    sulfur_vec3d source, sulfur_vec3d listener, const sulfur_scene_acoustic_ray_description *desc, float *energies)
{
    return trace_energy(geometry,NULL,source,listener,desc,energies,true);
}

sulfur_status sulfur_scene_acoustic_geometry_trace_energy(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d source, sulfur_vec3d listener,
                                                          const sulfur_scene_acoustic_ray_description *desc,
                                                          float *energies)
{
    return sulfur_scene_acoustic_geometry_trace_energy_accelerated(geometry, NULL, source, listener, desc, energies);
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

typedef struct room_measurement {
    const sulfur_scene_acoustic_geometry *geometry;
    const acoustic_region *region;
    sulfur_audio_acoustic_surface *surfaces;
    size_t fallback;
    double meters;
    double volume;
    double area;
} room_measurement;

static bool measure_triangle(void *user, sulfur_triangled triangle, uint32_t occurrence, uint32_t material)
{
    room_measurement *measurement = user;
    sulfur_vec3d a = triangle.v0;
    sulfur_vec3d b = triangle.v1;
    sulfur_vec3d c = triangle.v2;
    if (inside_region(measurement->region, a, b, c)) {
        size_t slot = material < measurement->fallback ? material : measurement->fallback;
        double area = 0.5 * sulfur_vec3d_length(sulfur_vec3d_cross(sulfur_vec3d_sub(b, a), sulfur_vec3d_sub(c, a))) *
                      measurement->meters * measurement->meters;
        measurement->volume += sulfur_vec3d_dot(a, sulfur_vec3d_cross(b, c)) / 6.0;
        measurement->area += area;
        sulfur_audio_acoustic_surface *surface = &measurement->surfaces[slot];
        if (area > 0) {
            const sulfur_audio_acoustic_material *acoustic = surface_acoustic(measurement->geometry,occurrence,material);
            const double share = area/(surface->area+area);
            for (uint32_t band = 0; band < SULFUR_AUDIO_ACOUSTIC_BANDS; ++band) {
                const double old_reflection = 1.0-surface->material.absorption[band];
                const double new_reflection = 1.0-acoustic->absorption[band];
                const double reflected = (1.0-share)*old_reflection+share*new_reflection;
                const double diffuse = (1.0-share)*old_reflection*surface->material.scattering[band] +
                    share*new_reflection*acoustic->scattering[band];
                surface->material.absorption[band] = (float)(1.0-reflected);
                surface->material.scattering[band] = reflected > 0.0 ? (float)(diffuse/reflected) : 0.f;
                surface->material.transmission[band] = (float)((1.0-share)*surface->material.transmission[band] +
                    share*acoustic->transmission[band]);
            }
            surface->area += area;
        }
    }
    return true;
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
    room_measurement measurement = {.geometry = geometry, .region = region, .surfaces = surfaces,
                                     .fallback = fallback, .meters = meters};
    visit_triangles(geometry, (sulfur_vec3d){0}, measure_triangle, &measurement, false);
    *room = (sulfur_scene_acoustic_room){.volume = fabs(measurement.volume) * meters * meters * meters,
                                         .area = measurement.area,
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
