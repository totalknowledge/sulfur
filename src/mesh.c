#include <sulfur/mesh.h>

#include <math.h>

sulfur_mesh_map sulfur_mesh_map_default(void)
{
    return (sulfur_mesh_map){
        .image = UINT32_MAX, .scale = {1, 1}, .value_gain = 1.f, .strength = 1.f, .depth_scale = 1.f};
}

sulfur_mesh_material sulfur_mesh_material_default(sulfur_shading_model shading)
{
    const sulfur_mesh_map empty = sulfur_mesh_map_default();
    sulfur_mesh_material material = {
        .shading = shading, .diffuse = {1.f, 1.f, 1.f}, .opacity = 1.f,
        .coverage_explicit = true, .double_sided_explicit = true, .alpha_cutoff = .5f,
        .diffuse_map = empty, .opacity_map = empty, .bump_map = empty,
        .ambient_map = empty, .specular_map = empty, .shininess_map = empty,
        .emissive_map = empty, .normal_map = empty, .displacement_map = empty,
        .pbr = {.roughness = 1.f, .specular_reflectance = .04f, .emissive_intensity = 1.f,
            .occlusion = 1.f, .normal_strength = 1.f, .alpha_cutoff = .5f,
            .metallic_map = empty, .roughness_map = empty, .occlusion_map = empty,
            .emissive_map = empty, .normal_map = empty},
    };
    for (size_t i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        material.reflection_maps[i] = empty;
    }
    return material;
}

static bool unit_interval(float value)
{
    return value >= 0.f && value <= 1.f;
}

static sulfur_status validate_map(const sulfur_mesh_map *map, uint32_t image_count)
{
    if (map->image == UINT32_MAX) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (map->image >= image_count || map->channel < SULFUR_TEXTURE_LUMINANCE ||
        (unsigned)map->wrap_u > SULFUR_TEXTURE_WRAP_REPEAT || (unsigned)map->wrap_v > SULFUR_TEXTURE_WRAP_REPEAT ||
        map->channel > SULFUR_TEXTURE_ALPHA || !sulfur_texture_transform_valid(map->uv_transform) ||
        ((map->options & SULFUR_MESH_MAP_VALUE_RANGE) != 0U &&
            (!isfinite(map->value_base) || !isfinite(map->value_gain))) ||
        ((map->options & SULFUR_MESH_MAP_STRENGTH) != 0U && !isfinite(map->strength))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return map->texcoord_set == 0U ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
}

sulfur_status sulfur_mesh_material_validate(const sulfur_mesh_material *material, uint32_t image_count)
{
    if (material == NULL || material->shading < SULFUR_SHADING_UNLIT || material->shading > SULFUR_SHADING_PBR ||
        material->color_encoding < SULFUR_COLOR_SRGB || material->color_encoding > SULFUR_COLOR_LINEAR ||
        !sulfur_appearance_color_valid(material->ambient) || !sulfur_appearance_color_valid(material->diffuse) ||
        !sulfur_appearance_color_valid(material->specular) || !sulfur_appearance_color_valid(material->emissive) ||
        !isfinite(material->shininess) || material->shininess < 0.f || !unit_interval(material->opacity) ||
        (material->ambient_intensity_explicit && !unit_interval(material->ambient_intensity)) ||
        (material->normalized_shininess_explicit && !unit_interval(material->normalized_shininess))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool pbr = material->shading == SULFUR_SHADING_PBR;
    const sulfur_coverage coverage = material->coverage_explicit ? material->coverage : material->pbr.coverage;
    const float cutoff = material->coverage_explicit ? material->alpha_cutoff : material->pbr.alpha_cutoff;
    if ((pbr || material->coverage_explicit) &&
        (!unit_interval(cutoff) || coverage < SULFUR_COVERAGE_OPAQUE || coverage > SULFUR_COVERAGE_BLENDED)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_pbr_material *properties = &material->pbr;
    if (pbr && (!unit_interval(properties->metallic) || !unit_interval(properties->roughness) ||
        !unit_interval(properties->specular_reflectance) || !unit_interval(properties->occlusion) ||
        !isfinite(properties->emissive_intensity) || properties->emissive_intensity < 0.f ||
        !isfinite(properties->normal_strength) || properties->normal_strength < 0.f)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_mesh_map *maps[] = {&material->diffuse_map, &material->opacity_map, &material->bump_map,
        &properties->metallic_map, &properties->roughness_map, &properties->occlusion_map,
        &properties->emissive_map, &properties->normal_map,
        &material->ambient_map, &material->specular_map, &material->shininess_map,
        &material->emissive_map, &material->normal_map, &material->displacement_map};
    for (size_t i = 0U; i < sizeof(maps) / sizeof(maps[0]); ++i) {
        const sulfur_mesh_map *map = maps[i];
        if ((i >= 3U && i < 8U && !pbr) ||
            ((i == 2U || i >= 8U) && !map->enabled && map->path == NULL)) {
            continue;
        }
        const sulfur_status status = validate_map(map, image_count);
        if (status != SULFUR_STATUS_SUCCESS && (i != 13U || status != SULFUR_STATUS_UNSUPPORTED)) {
            return status;
        }
    }
    for (size_t i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        const sulfur_mesh_map *map = &material->reflection_maps[i];
        if ((map->enabled || map->path != NULL) && map->image != UINT32_MAX && map->image >= image_count) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
