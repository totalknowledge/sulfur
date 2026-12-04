#include <sulfur/scene_acoustics.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

static const double surface_tolerance = 1e-9;

typedef struct acoustic_triangle {
    sulfur_triangled corners;
    sulfur_vec3d normal;
    double area;
    uint32_t material;
} acoustic_triangle;

struct sulfur_scene_acoustic_geometry {
    sulfur_audio_acoustic_material *materials;
    size_t material_count;
    acoustic_triangle *triangles;
    size_t triangle_count;
    size_t triangle_capacity;
};

void sulfur_scene_acoustic_geometry_destroy(sulfur_scene_acoustic_geometry *geometry)
{
    if (geometry == NULL) {
        return;
    }
    free(geometry->triangles);
    free(geometry->materials);
    free(geometry);
}

sulfur_status sulfur_scene_acoustic_geometry_create(const sulfur_audio_acoustic_material *materials,
                                                    size_t material_count, size_t triangle_capacity,
                                                    sulfur_scene_acoustic_geometry **geometry)
{
    if (geometry != NULL) {
        *geometry = NULL;
    }
    if (geometry == NULL || materials == NULL || material_count == 0U || material_count > UINT32_MAX ||
        triangle_capacity == 0U) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < material_count; index++) {
        if (sulfur_audio_acoustic_material_validate(&materials[index]) != SULFUR_STATUS_SUCCESS) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    sulfur_scene_acoustic_geometry *created = calloc(1, sizeof(*created));
    if (created == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    created->materials = calloc(material_count, sizeof(*created->materials));
    created->triangles = calloc(triangle_capacity, sizeof(*created->triangles));
    if (created->materials == NULL || created->triangles == NULL) {
        sulfur_scene_acoustic_geometry_destroy(created);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    memcpy(created->materials, materials, material_count * sizeof(*materials));
    created->material_count = material_count;
    created->triangle_capacity = triangle_capacity;
    *geometry = created;
    return SULFUR_STATUS_SUCCESS;
}

static bool finite_point(sulfur_vec3d point)
{
    return isfinite(point.x) && isfinite(point.y) && isfinite(point.z);
}

sulfur_status sulfur_scene_acoustic_geometry_add_mesh(sulfur_scene_acoustic_geometry *geometry,
                                                      const sulfur_scene_acoustic_mesh *mesh,
                                                      const sulfur_mat4d *transform)
{
    if (geometry == NULL || mesh == NULL || mesh->positions == NULL || mesh->indices == NULL ||
        mesh->index_count % 3U != 0U || mesh->material >= geometry->material_count) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t index = 0U; index < mesh->index_count; index++) {
        if (mesh->indices[index] >= mesh->position_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    size_t added = mesh->index_count / 3U;
    if (added > geometry->triangle_capacity - geometry->triangle_count) {
        return SULFUR_STATUS_RESOURCE_BUSY;
    }
    size_t first = geometry->triangle_count;
    for (size_t triangle = 0U; triangle < added; triangle++) {
        sulfur_vec3d corners[3];
        for (size_t corner = 0U; corner < 3U; corner++) {
            corners[corner] = mesh->positions[mesh->indices[triangle * 3U + corner]];
            if (transform != NULL &&
                sulfur_transform_point_f64(*transform, corners[corner], &corners[corner]) != SULFUR_STATUS_SUCCESS) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            if (!finite_point(corners[corner])) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        sulfur_vec3d cross = sulfur_vec3d_cross(sulfur_vec3d_sub(corners[1], corners[0]),
                                                sulfur_vec3d_sub(corners[2], corners[0]));
        double length = sulfur_vec3d_length(cross);
        acoustic_triangle *stored = &geometry->triangles[first + triangle];
        stored->corners = (sulfur_triangled){corners[0], corners[1], corners[2]};
        stored->area = 0.5 * length;
        stored->normal = length > 0.0 ? sulfur_vec3d_scale(cross, 1.0 / length) : (sulfur_vec3d){0.0, 0.0, 0.0};
        stored->material = mesh->material;
    }
    geometry->triangle_count += added;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_clear(sulfur_scene_acoustic_geometry *geometry)
{
    if (geometry == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    geometry->triangle_count = 0U;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_triangle_count(const sulfur_scene_acoustic_geometry *geometry,
                                                            size_t *count)
{
    if (geometry == NULL || count == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *count = geometry->triangle_count;
    return SULFUR_STATUS_SUCCESS;
}

static bool unit_direction(sulfur_vec3d direction, sulfur_vec3d *unit)
{
    return finite_point(direction) && sulfur_vec3d_normalize(direction, unit) == SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_trace(const sulfur_scene_acoustic_geometry *geometry,
                                                   sulfur_vec3d origin, sulfur_vec3d direction, double max_distance,
                                                   sulfur_scene_acoustic_hit *hit, bool *found)
{
    sulfur_vec3d unit;
    if (geometry == NULL || hit == NULL || found == NULL || !finite_point(origin) ||
        !unit_direction(direction, &unit) || isnan(max_distance) || max_distance <= 0.0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *found = false;
    sulfur_rayd ray = {origin, unit};
    double nearest = max_distance;
    for (size_t index = 0U; index < geometry->triangle_count; index++) {
        const acoustic_triangle *triangle = &geometry->triangles[index];
        double distance = 0.0;
        if (sulfur_ray_intersect_triangle_f64(ray, triangle->corners, &distance, NULL, NULL) &&
            distance > surface_tolerance && distance <= nearest) {
            nearest = distance;
            *found = true;
            sulfur_vec3d normal = triangle->normal;
            if (sulfur_vec3d_dot(normal, unit) > 0.0) {
                normal = sulfur_vec3d_scale(normal, -1.0);
            }
            *hit = (sulfur_scene_acoustic_hit){.distance = distance,
                                               .point = sulfur_vec3d_add(origin, sulfur_vec3d_scale(unit, distance)),
                                               .normal = normal,
                                               .material = triangle->material,
                                               .triangle = index};
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool crossed_earlier(const sulfur_scene_acoustic_geometry *geometry, sulfur_rayd ray, size_t before,
                            double distance)
{
    for (size_t index = 0U; index < before; index++) {
        double earlier = 0.0;
        if (sulfur_ray_intersect_triangle_f64(ray, geometry->triangles[index].corners, &earlier, NULL, NULL) &&
            fabs(earlier - distance) <= surface_tolerance * fmax(1.0, distance)) {
            return true;
        }
    }
    return false;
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
    sulfur_vec3d offset = sulfur_vec3d_sub(to, from);
    double span = sulfur_vec3d_length(offset);
    if (span <= surface_tolerance) {
        return SULFUR_STATUS_SUCCESS;
    }
    sulfur_rayd ray = {from, sulfur_vec3d_scale(offset, 1.0 / span)};
    for (size_t index = 0U; index < geometry->triangle_count; index++) {
        const acoustic_triangle *triangle = &geometry->triangles[index];
        double distance = 0.0;
        if (sulfur_ray_intersect_triangle_f64(ray, triangle->corners, &distance, NULL, NULL) &&
            distance > surface_tolerance && distance < span - surface_tolerance &&
            !crossed_earlier(geometry, ray, index, distance)) {
            const sulfur_audio_acoustic_material *material = &geometry->materials[triangle->material];
            for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
                gains[band] *= sqrtf(material->transmission[band]);
            }
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_scene_acoustic_occlusion_desc sulfur_scene_acoustic_occlusion_desc_default(void)
{
    return (sulfur_scene_acoustic_occlusion_desc){
        .probe_count = 8U,
        .probe_radius = 1.0,
        .detour_gain = {1.0f, 0.8f, 0.6f, 0.45f, 0.3f, 0.2f},
    };
}

static bool path_blocked(const sulfur_scene_acoustic_geometry *geometry, sulfur_vec3d from, sulfur_vec3d to)
{
    sulfur_vec3d offset = sulfur_vec3d_sub(to, from);
    double span = sulfur_vec3d_length(offset);
    if (span <= surface_tolerance) {
        return false;
    }
    sulfur_rayd ray = {from, sulfur_vec3d_scale(offset, 1.0 / span)};
    for (size_t index = 0U; index < geometry->triangle_count; index++) {
        double distance = 0.0;
        if (sulfur_ray_intersect_triangle_f64(ray, geometry->triangles[index].corners, &distance, NULL, NULL) &&
            distance > surface_tolerance && distance < span - surface_tolerance) {
            return true;
        }
    }
    return false;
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
    uint32_t open = 0U;
    for (uint32_t probe = 0U; probe < desc->probe_count; probe++) {
        double angle = 2.0 * SULFUR_MATH_PI_F64 * (double)probe / (double)desc->probe_count;
        sulfur_vec3d offset = sulfur_vec3d_add(sulfur_vec3d_scale(first, desc->probe_radius * cos(angle)),
                                               sulfur_vec3d_scale(second, desc->probe_radius * sin(angle)));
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

static void deposit(const sulfur_scene_acoustic_ray_desc *desc, float *energies, double path,
                    const float energy[SULFUR_AUDIO_ACOUSTIC_BANDS], double scale)
{
    double bin = floor(path / desc->speed_of_sound / desc->bin_seconds);
    if (bin < 0.0 || bin >= (double)desc->bin_count) {
        return;
    }
    float *slot = &energies[(size_t)bin * SULFUR_AUDIO_ACOUSTIC_BANDS];
    for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
        slot[band] += (float)(energy[band] * scale);
    }
}

static bool valid_ray_desc(const sulfur_scene_acoustic_ray_desc *desc)
{
    return desc->ray_count > 0U && isfinite(desc->listener_radius) && desc->listener_radius > 0.0 &&
           isfinite(desc->speed_of_sound) && desc->speed_of_sound > 0.0 && isfinite(desc->bin_seconds) &&
           desc->bin_seconds > 0.0 && desc->bin_count > 0U;
}

sulfur_status sulfur_scene_acoustic_geometry_trace_energy(const sulfur_scene_acoustic_geometry *geometry,
                                                          sulfur_vec3d source, sulfur_vec3d listener,
                                                          const sulfur_scene_acoustic_ray_desc *desc,
                                                          float *energies)
{
    if (geometry == NULL || desc == NULL || energies == NULL || !valid_ray_desc(desc) || !finite_point(source) ||
        !finite_point(listener)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    memset(energies, 0, desc->bin_count * SULFUR_AUDIO_ACOUSTIC_BANDS * sizeof(float));
    double radius_squared = desc->listener_radius * desc->listener_radius;
    double direct = sulfur_vec3d_length(sulfur_vec3d_sub(listener, source));
    const float unit[SULFUR_AUDIO_ACOUSTIC_BANDS] = {1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f};
    if (!path_blocked(geometry, source, listener)) {
        double share = direct > desc->listener_radius ? radius_squared / (4.0 * direct * direct) : 1.0;
        deposit(desc, energies, direct, unit, share);
    }
    double golden_angle = SULFUR_MATH_PI_F64 * (3.0 - sqrt(5.0));
    for (uint32_t ray = 0U; ray < desc->ray_count; ray++) {
        double height = 1.0 - 2.0 * ((double)ray + 0.5) / (double)desc->ray_count;
        double ring = sqrt(fmax(0.0, 1.0 - height * height));
        sulfur_vec3d direction = {ring * cos(golden_angle * ray), height, ring * sin(golden_angle * ray)};
        sulfur_vec3d origin = source;
        float energy[SULFUR_AUDIO_ACOUSTIC_BANDS];
        for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
            energy[band] = 1.0f / (float)desc->ray_count;
        }
        double travelled = 0.0;
        for (uint32_t order = 0U; order <= desc->max_order; order++) {
            sulfur_scene_acoustic_hit hit;
            bool found = false;
            sulfur_scene_acoustic_geometry_trace(geometry, origin, direction, INFINITY, &hit, &found);
            if (order > 0U) {
                sulfur_vec3d toward = sulfur_vec3d_sub(listener, origin);
                double along = sulfur_vec3d_dot(toward, direction);
                double limit = found ? hit.distance : INFINITY;
                if (along > 0.0 && along < limit &&
                    sulfur_vec3d_length_sq(toward) - along * along <= radius_squared) {
                    deposit(desc, energies, travelled + along, energy, 1.0);
                }
            }
            if (!found) {
                break;
            }
            travelled += hit.distance;
            const sulfur_audio_acoustic_material *material = &geometry->materials[hit.material];
            sulfur_vec3d offset = sulfur_vec3d_sub(listener, hit.point);
            double distance = sulfur_vec3d_length(offset);
            double facing = distance > 0.0 ? sulfur_vec3d_dot(offset, hit.normal) / distance : 0.0;
            bool visible = facing > 0.0 && !path_blocked(geometry, hit.point, listener);
            float diffuse[SULFUR_AUDIO_ACOUSTIC_BANDS];
            for (uint32_t band = 0U; band < SULFUR_AUDIO_ACOUSTIC_BANDS; band++) {
                float reflected = energy[band] * (1.0f - material->absorption[band]);
                diffuse[band] = reflected * material->scattering[band];
                energy[band] = reflected - diffuse[band];
            }
            if (visible) {
                double share = distance > desc->listener_radius ? facing * radius_squared / (distance * distance)
                                                                 : 1.0;
                deposit(desc, energies, travelled + distance, diffuse, share);
            }
            direction = sulfur_vec3d_sub(direction,
                                         sulfur_vec3d_scale(hit.normal, 2.0 * sulfur_vec3d_dot(direction, hit.normal)));
            origin = hit.point;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status sulfur_scene_acoustic_geometry_room(const sulfur_scene_acoustic_geometry *geometry,
                                                  sulfur_audio_acoustic_surface *surfaces, size_t surface_capacity,
                                                  sulfur_scene_acoustic_room *room)
{
    if (geometry == NULL || room == NULL || (surfaces == NULL && surface_capacity > 0U)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (surface_capacity < geometry->material_count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    for (size_t index = 0U; index < geometry->material_count; index++) {
        surfaces[index] = (sulfur_audio_acoustic_surface){.material = geometry->materials[index], .area = 0.0};
    }
    double volume = 0.0;
    double area = 0.0;
    for (size_t index = 0U; index < geometry->triangle_count; index++) {
        const acoustic_triangle *triangle = &geometry->triangles[index];
        volume += sulfur_vec3d_dot(triangle->corners.v0,
                                   sulfur_vec3d_cross(triangle->corners.v1, triangle->corners.v2)) /
                  6.0;
        area += triangle->area;
        surfaces[triangle->material].area += triangle->area;
    }
    *room = (sulfur_scene_acoustic_room){.volume = fabs(volume),
                                         .area = area,
                                         .surface_count = geometry->material_count};
    return SULFUR_STATUS_SUCCESS;
}
