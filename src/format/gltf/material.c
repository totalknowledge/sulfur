#include "gltf_internal.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int gltf_texcoord(const cgltf_texture_view *view)
{
    return view->has_transform && view->transform.has_texcoord ? view->transform.texcoord : view->texcoord;
}

static sulfur_texture_wrap wrap_mode(cgltf_wrap_mode wrap)
{
    switch (wrap) {
    case cgltf_wrap_mode_clamp_to_edge: return SULFUR_TEXTURE_WRAP_CLAMP;
    case cgltf_wrap_mode_repeat: return SULFUR_TEXTURE_WRAP_REPEAT;
    case cgltf_wrap_mode_mirrored_repeat: return SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT;
    default: return SULFUR_TEXTURE_WRAP_DEFAULT;
    }
}

static sulfur_status sampler_from_gltf(const cgltf_sampler *source, sulfur_texture_sampler *sampler)
{
    *sampler = (sulfur_texture_sampler){.wrap_u = SULFUR_TEXTURE_WRAP_REPEAT,
        .wrap_v = SULFUR_TEXTURE_WRAP_REPEAT, .mipmapped = true};
    if (source == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    sampler->wrap_u = wrap_mode(source->wrap_s);
    sampler->wrap_v = wrap_mode(source->wrap_t);
    if (sampler->wrap_u == SULFUR_TEXTURE_WRAP_DEFAULT || sampler->wrap_v == SULFUR_TEXTURE_WRAP_DEFAULT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (source->mag_filter) {
    case cgltf_filter_type_undefined: break;
    case cgltf_filter_type_nearest: sampler->magnification = SULFUR_TEXTURE_FILTER_NEAREST; break;
    case cgltf_filter_type_linear: sampler->magnification = SULFUR_TEXTURE_FILTER_LINEAR; break;
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    switch (source->min_filter) {
    case cgltf_filter_type_undefined: break;
    case cgltf_filter_type_nearest:
    case cgltf_filter_type_linear:
        sampler->mipmapped = false;
        sampler->minification = source->min_filter == cgltf_filter_type_nearest ?
            SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
        break;
    case cgltf_filter_type_nearest_mipmap_nearest:
    case cgltf_filter_type_linear_mipmap_nearest:
    case cgltf_filter_type_nearest_mipmap_linear:
    case cgltf_filter_type_linear_mipmap_linear:
        sampler->minification = source->min_filter == cgltf_filter_type_nearest_mipmap_nearest ||
            source->min_filter == cgltf_filter_type_nearest_mipmap_linear ?
            SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
        sampler->mipmap = source->min_filter == cgltf_filter_type_nearest_mipmap_nearest ||
            source->min_filter == cgltf_filter_type_linear_mipmap_nearest ?
            SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
        break;
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status gltf_load_textures(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    const cgltf_data *data = document->parsed;
    for (size_t i = 0; i < data->samplers_count; ++i) {
        sulfur_status status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        sulfur_texture_sampler sampler;
        status = sampler_from_gltf(&data->samplers[i], &sampler);
        if (status != SULFUR_STATUS_SUCCESS) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, i, "samplers",
                SULFUR_ASSET_FAILURE_NONE, status, "Invalid sampler wrapping or filtering");
        }
    }
    if (data->textures_count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (document->images == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, SULFUR_GLTF_NO_INDEX, "textures",
            SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_ARGUMENT, "Textures require at least one image");
    }
    asset_budget *budget = &document->budget;
    const size_t count = data->textures_count;
    if (count > SIZE_MAX / sizeof(sulfur_texture_resource) ||
        !asset_charge(&budget->retained, count * sizeof(sulfur_texture_resource), budget->limits.max_retained_bytes)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "textures",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Texture table exceeds retained byte limit");
    }
    document->images->textures = calloc(count, sizeof(sulfur_texture_resource));
    if (document->images->textures == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "textures",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate texture table");
    }
    for (size_t i = 0; i < count; ++i) {
        sulfur_status status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const cgltf_texture *texture = &data->textures[i];
        if ((texture->has_webp && texture->webp_image == NULL) || (texture->has_basisu && texture->basisu_image == NULL) ||
            (texture->image == NULL && texture->basisu_image == NULL && texture->webp_image == NULL)) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, i, "textures",
                SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_INVALID_ARGUMENT, "Texture requires an image");
        }
        sulfur_texture_resource *resource = &document->images->textures[i];
        resource->image = texture->basisu_image != NULL ?
            document->images->locations[texture->basisu_image - data->images].index : UINT32_MAX;
        if (resource->image == UINT32_MAX && texture->webp_image != NULL) {
            resource->image = document->images->locations[texture->webp_image - data->images].index;
        }
        if (resource->image == UINT32_MAX && texture->image != NULL) {
            resource->image = document->images->locations[texture->image - data->images].index;
        }
        if (resource->image == UINT32_MAX) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, i, "textures",
                SULFUR_ASSET_INVALID_RESPONSE, SULFUR_STATUS_UNSUPPORTED, "No supported texture source could be loaded");
        }
        (void)sampler_from_gltf(texture->sampler, &resource->sampler);
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status binding(const sulfur_gltf_document *document, const cgltf_texture_view *view, sulfur_mesh_map *map)
{
    if (view->texture == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const cgltf_texture *texture = view->texture;
    if (view->texcoord < 0 || gltf_texcoord(view) < 0) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const sulfur_texture_resource *resource = &document->images->textures[texture - document->parsed->textures];
    if (resource->image == UINT32_MAX) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    const sulfur_status status = sulfur_mesh_map_set_texture(map, resource);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    map->texcoord_set = (uint32_t)gltf_texcoord(view);
    if (view->has_transform) {
        const cgltf_texture_transform *transform = &view->transform;
        map->offset = (sulfur_vec2f){transform->offset[0], transform->offset[1]};
        map->scale = (sulfur_vec2f){transform->scale[0], transform->scale[1]};
        map->rotation = transform->rotation;
    }
    return SULFUR_STATUS_SUCCESS;
}

static void layer_texture_views(const cgltf_material *material, const cgltf_texture_view **views)
{
    views[SULFUR_PBR_SPECULAR_STRENGTH] = &material->specular.specular_texture;
    views[SULFUR_PBR_SPECULAR_COLOR] = &material->specular.specular_color_texture;
    views[SULFUR_PBR_CLEARCOAT] = &material->clearcoat.clearcoat_texture;
    views[SULFUR_PBR_CLEARCOAT_ROUGHNESS] = &material->clearcoat.clearcoat_roughness_texture;
    views[SULFUR_PBR_CLEARCOAT_NORMAL] = &material->clearcoat.clearcoat_normal_texture;
    views[SULFUR_PBR_SHEEN_COLOR] = &material->sheen.sheen_color_texture;
    views[SULFUR_PBR_SHEEN_ROUGHNESS] = &material->sheen.sheen_roughness_texture;
    views[SULFUR_PBR_ANISOTROPY] = &material->anisotropy.anisotropy_texture;
    views[SULFUR_PBR_TRANSMISSION] = &material->transmission.transmission_texture;
    views[SULFUR_PBR_THICKNESS] = &material->volume.thickness_texture;
    views[SULFUR_PBR_IRIDESCENCE] = &material->iridescence.iridescence_texture;
    views[SULFUR_PBR_IRIDESCENCE_THICKNESS] = &material->iridescence.iridescence_thickness_texture;
    views[SULFUR_PBR_DIFFUSE_TRANSMISSION] = &material->diffuse_transmission.diffuse_transmission_texture;
    views[SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR] = &material->diffuse_transmission.diffuse_transmission_color_texture;
}

static bool unit_factor(float value)
{
    return value >= 0.f && value <= 1.f;
}

static sulfur_status specular_glossiness_material(const sulfur_gltf_document *document, const cgltf_material *source,
    sulfur_mesh_material *out)
{
    *out = sulfur_mesh_material_default(SULFUR_SHADING_TRADITIONAL);
    out->color_encoding = SULFUR_COLOR_LINEAR;
    const cgltf_pbr_specular_glossiness *spec = &source->pbr_specular_glossiness;
    for (size_t i = 0; i < 4; ++i) {
        if (!unit_factor(spec->diffuse_factor[i])) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (!unit_factor(spec->specular_factor[i]) || !unit_factor(source->emissive_factor[i])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    if (!unit_factor(spec->glossiness_factor) || !isfinite(source->alpha_cutoff) || source->alpha_cutoff < 0.f) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    float emissive_strength = 1.f;
    if (source->has_emissive_strength) {
        emissive_strength = source->emissive_strength.emissive_strength;
        if (!isfinite(emissive_strength) || emissive_strength < 0.f) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    out->diffuse = (sulfur_vec3f){spec->diffuse_factor[0], spec->diffuse_factor[1], spec->diffuse_factor[2]};
    out->opacity = spec->diffuse_factor[3];
    out->specular = (sulfur_vec3f){spec->specular_factor[0], spec->specular_factor[1], spec->specular_factor[2]};
    out->normalized_shininess = spec->glossiness_factor;
    out->normalized_shininess_explicit = true;
    out->alpha_cutoff = source->alpha_cutoff;
    out->double_sided = source->double_sided;
    switch (source->alpha_mode) {
    case cgltf_alpha_mode_opaque: break;
    case cgltf_alpha_mode_mask: out->coverage = SULFUR_COVERAGE_MASKED; break;
    case cgltf_alpha_mode_blend: out->coverage = SULFUR_COVERAGE_BLENDED; break;
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    out->emissive = (sulfur_vec3f){source->emissive_factor[0] * emissive_strength,
        source->emissive_factor[1] * emissive_strength, source->emissive_factor[2] * emissive_strength};
    sulfur_status status = binding(document, &spec->diffuse_texture, &out->diffuse_map);
    if (status == SULFUR_STATUS_SUCCESS) status = binding(document, &spec->specular_glossiness_texture, &out->specular_map);
    if (status == SULFUR_STATUS_SUCCESS && out->specular_map.enabled) {
        out->shininess_map = out->specular_map;
        out->shininess_map.channel = SULFUR_TEXTURE_ALPHA;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = binding(document, &source->emissive_texture, &out->emissive_map);
    if (status == SULFUR_STATUS_SUCCESS) status = binding(document, &source->normal_texture, &out->normal_map);
    if (status == SULFUR_STATUS_SUCCESS && out->normal_map.enabled) {
        if (!isfinite(source->normal_texture.scale)) return SULFUR_STATUS_INVALID_ARGUMENT;
        out->normal_map.strength = source->normal_texture.scale;
        out->normal_map.options |= SULFUR_MESH_MAP_STRENGTH;
    }
    if (status == SULFUR_STATUS_SUCCESS) status = binding(document, &source->occlusion_texture, &out->pbr.occlusion_map);
    if (status == SULFUR_STATUS_SUCCESS && out->pbr.occlusion_map.enabled) {
        const float strength = source->occlusion_texture.scale;
        if (!unit_factor(strength)) return SULFUR_STATUS_INVALID_ARGUMENT;
        out->pbr.occlusion_map.channel = SULFUR_MESH_MAP_RED;
        out->pbr.occlusion_map.options |= SULFUR_MESH_MAP_VALUE_RANGE;
        out->pbr.occlusion_map.value_base = 1.f - strength;
        out->pbr.occlusion_map.value_gain = strength;
    }
    return status;
}

static sulfur_status material_from_gltf(const sulfur_gltf_document *document, const cgltf_material *source,
    sulfur_mesh_material *out)
{
    if (source != NULL && source->has_pbr_specular_glossiness) {
        return specular_glossiness_material(document, source, out);
    }
    *out = sulfur_mesh_material_default(source != NULL && source->unlit ? SULFUR_SHADING_UNLIT : SULFUR_SHADING_PBR);
    out->color_encoding = SULFUR_COLOR_LINEAR;
    out->pbr.metallic = 1.f;
    if (source == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const cgltf_pbr_metallic_roughness *pbr = &source->pbr_metallic_roughness;
    for (size_t i = 0; i < 4; ++i) {
        if (!(pbr->base_color_factor[i] >= 0.f && pbr->base_color_factor[i] <= 1.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    out->diffuse = (sulfur_vec3f){pbr->base_color_factor[0], pbr->base_color_factor[1], pbr->base_color_factor[2]};
    out->opacity = pbr->base_color_factor[3];
    out->alpha_cutoff = source->alpha_cutoff;
    out->double_sided = source->double_sided && source->volume.thickness_factor == 0.f;
    switch (source->alpha_mode) {
    case cgltf_alpha_mode_opaque: break;
    case cgltf_alpha_mode_mask: out->coverage = SULFUR_COVERAGE_MASKED; break;
    case cgltf_alpha_mode_blend: out->coverage = SULFUR_COVERAGE_BLENDED; break;
    default: return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = binding(document, &pbr->base_color_texture, &out->diffuse_map);
    if (status != SULFUR_STATUS_SUCCESS || source->unlit) {
        return status;
    }

    out->pbr.metallic = pbr->metallic_factor;
    out->pbr.roughness = pbr->roughness_factor;
    if (source->has_ior) {
        const double ior = source->ior.ior;
        const double ratio = ior == 0. ? 1. : (ior - 1.) / (ior + 1.);
        out->pbr.specular_reflectance = (float)(ratio * ratio);
    }
    if (source->has_emissive_strength) {
        out->pbr.emissive_intensity = source->emissive_strength.emissive_strength;
    }
    for (size_t i = 0; i < 3; ++i) {
        if (!(source->emissive_factor[i] >= 0.f && source->emissive_factor[i] <= 1.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    out->emissive = (sulfur_vec3f){source->emissive_factor[0], source->emissive_factor[1], source->emissive_factor[2]};
    const cgltf_texture_view *views[] = {&pbr->metallic_roughness_texture, &source->normal_texture,
        &source->occlusion_texture, &source->emissive_texture};
    sulfur_mesh_map *maps[] = {&out->pbr.metallic_map, &out->pbr.normal_map,
        &out->pbr.occlusion_map, &out->pbr.emissive_map};
    for (size_t i = 0; i < sizeof(views) / sizeof(*views); ++i) {
        status = binding(document, views[i], maps[i]);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
    }
    const cgltf_texture_view *layer_views[SULFUR_PBR_LAYER_MAP_COUNT];
    layer_texture_views(source, layer_views);
    const float *specular = source->specular.specular_color_factor;
    const float *sheen = source->sheen.sheen_color_factor;
    const sulfur_texture_channel channels[SULFUR_PBR_LAYER_MAP_COUNT] = {
        [SULFUR_PBR_SPECULAR_STRENGTH] = SULFUR_TEXTURE_ALPHA,
        [SULFUR_PBR_CLEARCOAT] = SULFUR_TEXTURE_RED,
        [SULFUR_PBR_CLEARCOAT_ROUGHNESS] = SULFUR_TEXTURE_GREEN,
        [SULFUR_PBR_SHEEN_ROUGHNESS] = SULFUR_TEXTURE_ALPHA,
        [SULFUR_PBR_TRANSMISSION] = SULFUR_TEXTURE_RED,
        [SULFUR_PBR_THICKNESS] = SULFUR_TEXTURE_GREEN,
        [SULFUR_PBR_IRIDESCENCE] = SULFUR_TEXTURE_RED,
        [SULFUR_PBR_IRIDESCENCE_THICKNESS] = SULFUR_TEXTURE_GREEN,
        [SULFUR_PBR_DIFFUSE_TRANSMISSION] = SULFUR_TEXTURE_ALPHA,
        [SULFUR_PBR_DIFFUSE_TRANSMISSION_COLOR] = SULFUR_TEXTURE_RED,
    };
    const sulfur_pbr_optics defaults = out->pbr.layers.optics;
    out->pbr.layers = (sulfur_pbr_layers){
        .specular_enabled = source->has_specular,
        .specular_color = {specular[0], specular[1], specular[2]},
        .specular_strength = source->specular.specular_factor,
        .clearcoat = source->clearcoat.clearcoat_factor,
        .clearcoat_roughness = source->clearcoat.clearcoat_roughness_factor,
        .clearcoat_normal_strength = source->clearcoat.clearcoat_normal_texture.texture != NULL ?
            source->clearcoat.clearcoat_normal_texture.scale : 1.f,
        .sheen_color = {sheen[0], sheen[1], sheen[2]},
        .sheen_roughness = source->sheen.sheen_roughness_factor,
        .anisotropy = source->anisotropy.anisotropy_strength,
        .anisotropy_rotation = source->anisotropy.anisotropy_rotation,
        .optics = {
            .transmission = source->transmission.transmission_factor,
            .ior = source->has_ior ? (float)fmin(source->ior.ior, FLT_MAX) : 0.f,
            .thickness = source->volume.thickness_factor,
            .attenuation_distance = source->has_volume ? source->volume.attenuation_distance : 0.f,
            .attenuation_color = {source->volume.attenuation_color[0], source->volume.attenuation_color[1],
                source->volume.attenuation_color[2]},
            .iridescence = source->iridescence.iridescence_factor,
            .iridescence_ior = source->has_iridescence ? source->iridescence.iridescence_ior : defaults.iridescence_ior,
            .iridescence_thickness_min_nm = source->has_iridescence ? source->iridescence.iridescence_thickness_min :
                defaults.iridescence_thickness_min_nm,
            .iridescence_thickness_max_nm = source->has_iridescence ? source->iridescence.iridescence_thickness_max :
                defaults.iridescence_thickness_max_nm,
            .dispersion = source->dispersion.dispersion,
        },
    };
    if (source->has_diffuse_transmission) {
        const cgltf_diffuse_transmission *transmission = &source->diffuse_transmission;
        const float *color = transmission->diffuse_transmission_color_factor;
        if (!unit_factor(transmission->diffuse_transmission_factor) || !unit_factor(color[0]) ||
            !unit_factor(color[1]) || !unit_factor(color[2])) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        out->pbr.layers.optics.diffuse_transmission = transmission->diffuse_transmission_factor;
        out->pbr.layers.optics.diffuse_transmission_color = (sulfur_vec3f){color[0], color[1], color[2]};
    }
    bool scatter = false;
    float scatter_strength = 0.f, scatter_anisotropy = 0.f;
    sulfur_vec3f scatter_color = {1.f, 1.f, 1.f};
    status = gltf_material_scatter(source, &scatter, &scatter_strength, &scatter_color, &scatter_anisotropy);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (scatter) {
        out->pbr.layers.optics.scatter_strength = scatter_strength;
        out->pbr.layers.optics.scatter_color = scatter_color;
        out->pbr.layers.optics.scatter_anisotropy = scatter_anisotropy;
    }
    for (size_t i = 0; i < SULFUR_PBR_LAYER_MAP_COUNT; ++i) {
        status = binding(document, layer_views[i], &out->pbr.layer_maps[i]);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        out->pbr.layer_maps[i].channel = channels[i];
    }
    out->pbr.roughness_map = out->pbr.metallic_map;
    out->pbr.metallic_map.channel = SULFUR_MESH_MAP_BLUE;
    out->pbr.roughness_map.channel = SULFUR_MESH_MAP_GREEN;
    if (out->pbr.normal_map.enabled) {
        out->pbr.normal_strength = source->normal_texture.scale;
    }
    if (out->pbr.occlusion_map.enabled) {
        const float strength = source->occlusion_texture.scale;
        if (!(strength >= 0.f && strength <= 1.f)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        out->pbr.occlusion_map.channel = SULFUR_MESH_MAP_RED;
        out->pbr.occlusion_map.options |= SULFUR_MESH_MAP_VALUE_RANGE;
        out->pbr.occlusion_map.value_base = 1.f - strength;
        out->pbr.occlusion_map.value_gain = strength;
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status validate_primitive_material(const cgltf_primitive *primitive, const cgltf_material *material)
{
    if (material == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (material->normal_texture.texture == NULL &&
        (material->has_anisotropy || material->clearcoat.clearcoat_normal_texture.texture != NULL)) {
        bool normal = false, tangent = false;
        for (size_t i = 0; i < primitive->attributes_count; ++i) {
            normal |= primitive->attributes[i].type == cgltf_attribute_type_normal;
            tangent |= primitive->attributes[i].type == cgltf_attribute_type_tangent;
        }
        if (!normal || !tangent) return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const cgltf_pbr_metallic_roughness *pbr = &material->pbr_metallic_roughness;
    const cgltf_pbr_specular_glossiness *spec = &material->pbr_specular_glossiness;
    const cgltf_texture_view *views[] = {
        material->has_pbr_specular_glossiness ? &spec->diffuse_texture : &pbr->base_color_texture,
        material->has_pbr_specular_glossiness ? &spec->specular_glossiness_texture : &pbr->metallic_roughness_texture,
        &material->normal_texture, &material->occlusion_texture, &material->emissive_texture,
        [4 + SULFUR_PBR_LAYER_MAP_COUNT] = NULL};
    layer_texture_views(material, views + 5);
    const size_t count = material->unlit && !material->has_pbr_specular_glossiness ? 1 : sizeof(views) / sizeof(*views);
    for (size_t i = 0; i < count; ++i) {
        if (views[i]->texture == NULL) {
            continue;
        }
        const int set = gltf_texcoord(views[i]);
        bool found = false;
        for (size_t j = 0; j < primitive->attributes_count; ++j) {
            const cgltf_attribute *attribute = &primitive->attributes[j];
            found |= attribute->type == cgltf_attribute_type_texcoord && attribute->index == set;
        }
        if (!found) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status gltf_validate_primitive_textures(const cgltf_primitive *primitive)
{
    sulfur_status status = validate_primitive_material(primitive, primitive->material);
    for (size_t i = 0; i < primitive->mappings_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = validate_primitive_material(primitive, primitive->mappings[i].material);
    }
    return status;
}

sulfur_status gltf_load_materials(sulfur_gltf_document *document, sulfur_gltf_diagnostic *diagnostic)
{
    gltf_images *resources = document->images;
    if (resources == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    const cgltf_data *data = document->parsed;
    asset_budget *budget = &document->budget;
    const size_t limit = budget->limits.max_retained_bytes;
    if (data->materials_count >= UINT32_MAX || (data->materials_count + 1) > (limit - budget->retained) /
        sizeof(sulfur_mesh_material)) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "materials",
            SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Material definitions exceed retained memory limit");
    }
    const size_t count = data->materials_count + 1;
    budget->retained += count * sizeof(sulfur_mesh_material);
    resources->materials = calloc(count, sizeof(*resources->materials));
    if (resources->materials == NULL) {
        return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, SULFUR_GLTF_NO_INDEX, "materials",
            SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate material definitions");
    }
    resources->material_count = (uint32_t)count;
    for (size_t i = 0; i < count; ++i) {
        sulfur_status status = gltf_checkpoint(document, diagnostic);
        if (status != SULFUR_STATUS_SUCCESS) {
            return status;
        }
        const cgltf_material *source = i < data->materials_count ? &data->materials[i] : NULL;
        if (source != NULL && source->unlit && source->has_pbr_specular_glossiness) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_pbrSpecularGlossiness",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                "Specular-glossiness cannot be combined with KHR_materials_unlit");
        }
        if (source != NULL && (source->unlit || source->has_pbr_specular_glossiness)) {
            const char *extension = source->has_specular ? "KHR_materials_specular" :
                source->has_clearcoat ? "KHR_materials_clearcoat" :
                source->has_sheen ? "KHR_materials_sheen" :
                source->has_anisotropy ? "KHR_materials_anisotropy" :
                source->has_transmission ? "KHR_materials_transmission" :
                source->has_volume ? "KHR_materials_volume" :
                source->has_iridescence ? "KHR_materials_iridescence" :
                source->has_dispersion ? "KHR_materials_dispersion" :
                source->has_diffuse_transmission ? "KHR_materials_diffuse_transmission" : NULL;
            if (extension == NULL) {
                for (size_t extension_index = 0; extension_index < source->extensions_count; ++extension_index) {
                    const char *name = source->extensions[extension_index].name;
                    if (name != NULL && strcmp(name, "KHR_materials_scatter") == 0) {
                        extension = "KHR_materials_scatter";
                        break;
                    }
                }
            }
            if (extension != NULL) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, extension,
                    SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                    "PBR material layers require a metallic-roughness material");
            }
        }
        if (source != NULL && source->has_ior) {
            const double ior = source->ior.ior;
            if (source->unlit || source->has_pbr_specular_glossiness) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_ior",
                    SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                    "Index of refraction requires a metallic-roughness material");
            }
            if (!isfinite(ior) || (ior != 0. && ior < 1.)) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_ior",
                    SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                    "Index of refraction must be zero or a finite number of at least one");
            }
        }
        if (source != NULL && source->has_emissive_strength) {
            const float strength = source->emissive_strength.emissive_strength;
            if (source->unlit || !isfinite(strength) || strength < 0.f) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_emissive_strength",
                    SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                    source->unlit ? "Emissive strength cannot be combined with KHR_materials_unlit" :
                        "Emissive strength must be finite and nonnegative");
            }
        }
        if (source != NULL && source->has_volume &&
            (!(source->volume.attenuation_distance > 0.f) ||
                (!source->has_transmission && !source->has_diffuse_transmission))) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_volume",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                "Volume requires a transmissive material and a positive attenuation distance");
        }
        if (source != NULL && source->has_iridescence && !(source->iridescence.iridescence_ior >= 1.f)) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_iridescence",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT,
                "Index of refraction must be at least one");
        }
        if (source != NULL && source->has_dispersion && !source->has_volume) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_EXTENSION, i, "KHR_materials_dispersion",
                SULFUR_ASSET_FAILURE_NONE, SULFUR_STATUS_INVALID_ARGUMENT, "Dispersion requires volume properties");
        }
        sulfur_mesh_material *material = &resources->materials[i];
        status = material_from_gltf(document, source, material);
        if (status == SULFUR_STATUS_SUCCESS) {
            status = sulfur_mesh_material_validate(material, resources->count);
        }
        if (status != SULFUR_STATUS_SUCCESS) {
            return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_CONVERSION, i, "materials",
                SULFUR_ASSET_FAILURE_NONE, status, "Invalid or unsupported material texture binding or factor");
        }
        if (source != NULL && source->name != NULL) {
            const size_t size = strlen(source->name) + 1;
            if (!asset_charge(&budget->retained, size, limit)) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, i, "materials.name",
                    SULFUR_ASSET_AGGREGATE_LIMIT, SULFUR_STATUS_INVALID_RANGE, "Material name exceeds retained memory limit");
            }
            char *name = malloc(size);
            if (name == NULL) {
                return gltf_failure(diagnostic, SULFUR_GLTF_DIAGNOSTIC_RESOURCE, i, "materials.name",
                    SULFUR_ASSET_ALLOCATION_FAILED, SULFUR_STATUS_ALLOCATION_FAILED, "Cannot allocate material name");
            }
            memcpy(name, source->name, size);
            material->name = name;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}
