#include <sulfur/graphics_mesh.h>

#include "graphics/mesh_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static sulfur_vec3f clamp_color(sulfur_vec3f color)
{
    return (sulfur_vec3f){fminf(color.x, 1.f), fminf(color.y, 1.f), fminf(color.z, 1.f)};
}

static bool valid_color(sulfur_vec3f color)
{
    return isfinite(color.x) && isfinite(color.y) && isfinite(color.z) &&
           color.x >= 0.f && color.y >= 0.f && color.z >= 0.f;
}

static sulfur_graphics_map_sampling mesh_sampling(const sulfur_mesh_map *map)
{
    return (sulfur_graphics_map_sampling){
        .scale = map->scale, .offset = map->offset, .transform = true,
        .flip_v = map->flip_v, .repeat = !map->clamp,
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

static sulfur_status mesh_apply_map(const sulfur_graphics_mesh *mesh, const sulfur_mesh_map *source,
    sulfur_graphics_material_map *map, sulfur_graphics_map_sampling *sampling)
{
    if (source->image == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    if (source->image >= mesh->image_count) return SULFUR_STATUS_INVALID_ARGUMENT;
    *map = (sulfur_graphics_material_map){mesh->images[source->image],SULFUR_GRAPHICS_FILTER_LINEAR};
    *sampling = mesh_sampling(source);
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
            (a->options & render_options) != (b->options & render_options) ||
            ((a->options & SULFUR_MESH_MAP_VALUE_RANGE) != 0U &&
                (a->value_base != b->value_base || a->value_gain != b->value_gain))) return false;
    }
    return true;
}

static sulfur_status mesh_reflection(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    uint32_t material, sulfur_graphics_environment **out)
{
    const sulfur_mesh_map *maps = asset->materials[material].reflection_maps;
    if (mesh->reflections != NULL && mesh->reflections[material].environment != NULL) {
        *out = mesh->reflections[material].environment;
        return SULFUR_STATUS_SUCCESS;
    }
    bool cube = true;
    for (unsigned i = 0U; i < SULFUR_MESH_REFLECTION_COUNT; ++i) {
        if (mesh_map_enabled(&maps[i]) && maps[i].image >= asset->image_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (i != SULFUR_MESH_REFLECTION_SPHERE) cube &= mesh_map_enabled(&maps[i]);
    }
    if (!cube && !mesh_map_enabled(&maps[SULFUR_MESH_REFLECTION_SPHERE])) return SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < mesh->reflection_count; ++i) {
        const graphics_mesh_reflection cached = mesh->reflections[i];
        if (cached.owned && matching_reflections(maps,asset->materials[i].reflection_maps)) {
            mesh->reflections[material].environment = cached.environment;
            *out = cached.environment;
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
            sulfur_image_info info;
            sulfur_status status = sulfur_image_get_info(image,&info);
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
            if ((uint64_t)face_bytes*6U+192U > device.limits.maxStorageBufferRange) return SULFUR_STATUS_INVALID_RANGE;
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
    if (mesh->reflections == NULL) {
        mesh->reflections = calloc(asset->material_count,sizeof(*mesh->reflections));
        if (mesh->reflections == NULL) {
            free(pixels);
            return SULFUR_STATUS_ALLOCATION_FAILED;
        }
        mesh->reflection_count = asset->material_count;
    }
    uint32_t face_size = 32U;
    while (face_size < size && face_size < 256U) face_size *= 2U;
    const sulfur_graphics_environment_quality quality = {.face_size=face_size,.diffuse_size=4U,
        .diffuse_samples=16U,.specular_samples=96U};
    graphics_mesh_reflection *reflection = &mesh->reflections[material];
    sulfur_status status = sulfur_graphics_environment_create(mesh->context,&source,&quality,&reflection->environment);
    free(pixels);
    if (status == SULFUR_STATUS_UNSUPPORTED) return SULFUR_STATUS_SUCCESS;
    if (status == SULFUR_STATUS_SUCCESS) {
        reflection->owned = true;
        *out = reflection->environment;
    }
    return status;
}

static sulfur_status section_material(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const sulfur_mesh_section *section, bool transparent, sulfur_graphics_lit_material *lit_material)
{
    const sulfur_mesh_material *source = section->material == UINT32_MAX ? NULL :
        &asset->materials[section->material];
    bool lit = section->topology == SULFUR_MESH_TRIANGLES && asset->normals != NULL &&
               (source == NULL || source->shading != SULFUR_MESH_SHADING_UNLIT);
    bool pbr = lit && source != NULL && source->shading == SULFUR_MESH_SHADING_PBR;
    if (pbr && !lit) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_material *material = &lit_material->surface;
    sulfur_status status = sulfur_graphics_lit_material_init(lit_material, pbr ? SULFUR_GRAPHICS_SHADING_PBR :
        lit ? SULFUR_GRAPHICS_SHADING_TRADITIONAL : SULFUR_GRAPHICS_SHADING_UNLIT);
    if (status != SULFUR_STATUS_SUCCESS) {
        return status;
    }
    if (source != NULL) {
        if (!valid_color(source->ambient) || !valid_color(source->diffuse) ||
            !valid_color(source->specular) || !valid_color(source->emissive) ||
            !isfinite(source->shininess) || source->shininess < 0.f ||
            source->shading < SULFUR_MESH_SHADING_UNLIT || source->shading > SULFUR_MESH_SHADING_PBR) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        material->diffuse = pbr ? source->diffuse : clamp_color(source->diffuse);
        material->emissive = pbr ? source->emissive : clamp_color(source->emissive);
        material->opacity = source->opacity;
        if (lit && !pbr) {
            sulfur_graphics_traditional_material *traditional = &material->properties.traditional;
            traditional->ambient_color = clamp_color(source->ambient);
            traditional->use_ambient_color = true;
            if (source->shading == SULFUR_MESH_SHADING_SPECULAR) {
                traditional->specular = clamp_color(source->specular);
                traditional->specular_exponent = fmaxf(1.f, source->shininess);
            }
        }
        uint32_t diffuse = source->diffuse_map.image;
        uint32_t opacity = source->opacity_map.image;
        if (pbr && asset->texcoords == NULL && (diffuse != UINT32_MAX || opacity != UINT32_MAX)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (asset->texcoords != NULL) {
            if (diffuse != UINT32_MAX) {
                if (diffuse >= asset->image_count) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                material->diffuse_map = (sulfur_graphics_material_map){
                    mesh->images[diffuse], SULFUR_GRAPHICS_FILTER_LINEAR,
                };
                material->diffuse_sampling = mesh_sampling(&source->diffuse_map);
                transparent |= asset->images[diffuse].has_transparency;
            }
            if (opacity != UINT32_MAX) {
                if (opacity >= asset->image_count) {
                    return SULFUR_STATUS_INVALID_ARGUMENT;
                }
                material->opacity_map = (sulfur_graphics_material_map){
                    mesh->images[opacity], SULFUR_GRAPHICS_FILTER_LINEAR,
                };
                material->opacity_sampling = mesh_sampling(&source->opacity_map);
                material->opacity_channel = (sulfur_graphics_opacity_channel)source->opacity_map.channel;
                transparent = true;
            }
        }
        if (asset->texcoords != NULL && mesh_map_enabled(&source->emissive_map)) {
            status = mesh_apply_map(mesh,&source->emissive_map,&material->emissive_map,
                pbr ? &lit_material->emissive_sampling : &material->emissive_sampling);
        }
        if (status == SULFUR_STATUS_SUCCESS && lit && asset->texcoords != NULL && mesh_map_enabled(&source->bump_map)) {
            status = mesh_apply_map(mesh,&source->bump_map,&material->bump_map,&material->bump_sampling);
            material->bump_strength = (source->bump_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U ?
                source->bump_map.strength : 1.f;
            material->bump_channel = (sulfur_graphics_opacity_channel)source->bump_map.channel;
        }
        if (status == SULFUR_STATUS_SUCCESS && lit && !pbr && asset->texcoords != NULL) {
            sulfur_graphics_traditional_material *trad = &material->properties.traditional;
            const sulfur_mesh_map *inputs[] = {&source->ambient_map,&source->specular_map,&source->shininess_map,&source->normal_map};
            sulfur_graphics_material_map *outputs[] = {&trad->ambient_map,&trad->specular_map,&trad->shininess_map,&trad->normal_map};
            sulfur_graphics_map_sampling *samplers[] = {&trad->ambient_sampling,&trad->specular_sampling,&trad->shininess_sampling,&trad->normal_sampling};
            for (unsigned i = 0U; i < 4U && status == SULFUR_STATUS_SUCCESS; ++i) {
                if (mesh_map_enabled(inputs[i])) status = mesh_apply_map(mesh,inputs[i],outputs[i],samplers[i]);
            }
            if (trad->shininess_map.texture != NULL) {
                trad->shininess_channel = (sulfur_graphics_opacity_channel)source->shininess_map.channel;
                trad->shininess_channel_set = true;
            }
            if ((source->normal_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U) trad->normal_strength = source->normal_map.strength;
        }
        if (status == SULFUR_STATUS_SUCCESS && lit) {
            status = mesh_reflection(mesh,asset,section->material,&material->reflection_environment);
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        transparent |= material->opacity < 1.f;
    }
    if (pbr) {
        const sulfur_mesh_pbr_material *properties = &source->pbr;
        switch (properties->coverage) {
        case SULFUR_MESH_COVERAGE_OPAQUE: material->coverage = SULFUR_GRAPHICS_COVERAGE_OPAQUE; break;
        case SULFUR_MESH_COVERAGE_MASKED: material->coverage = SULFUR_GRAPHICS_COVERAGE_MASKED; break;
        case SULFUR_MESH_COVERAGE_BLENDED: material->coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED; break;
        default: return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        material->alpha_cutoff = properties->alpha_cutoff;
        material->double_sided = properties->double_sided;
        lit_material->metallic = properties->metallic;
        lit_material->roughness = properties->roughness;
        lit_material->specular_reflectance = properties->specular_reflectance;
        lit_material->emissive_intensity = properties->emissive_intensity;
        lit_material->occlusion = properties->occlusion;
        lit_material->normal_strength = properties->normal_strength;
        lit_material->metallic_channel = (sulfur_graphics_opacity_channel)properties->metallic_map.channel;
        lit_material->roughness_channel = (sulfur_graphics_opacity_channel)properties->roughness_map.channel;
        lit_material->occlusion_channel = (sulfur_graphics_opacity_channel)properties->occlusion_map.channel;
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
            if (map->image == UINT32_MAX) {
                continue;
            }
            if (asset->texcoords == NULL || map->image >= asset->image_count) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
            *destination[i] = (sulfur_graphics_material_map){mesh->images[map->image], SULFUR_GRAPHICS_FILTER_LINEAR};
            *sampling[i] = mesh_sampling(map);
        }
        if (lit_material->normal_map.texture == NULL && asset->texcoords != NULL && mesh_map_enabled(&source->normal_map)) {
            status = mesh_apply_map(mesh,&source->normal_map,&lit_material->normal_map,&lit_material->normal_sampling);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            if ((source->normal_map.options & SULFUR_MESH_MAP_STRENGTH) != 0U) lit_material->normal_strength = source->normal_map.strength;
        }
        return sulfur_graphics_lit_material_validate(lit_material);
    }
    if (transparent) {
        material->coverage = SULFUR_GRAPHICS_COVERAGE_BLENDED;
    }
    return sulfur_graphics_material_validate(material);
}

static void release_mesh(sulfur_graphics_mesh *mesh)
{
    if (mesh->base != NULL) {
        --mesh->base->variants;
    } else if (mesh->geometry != NULL) {
        sulfur_graphics_geometry_release_idle(mesh->geometry);
    }
    if (mesh->image_owner != NULL) --mesh->image_owner->variants;
    if (mesh->base == NULL && mesh->image_owner == NULL && mesh->images != NULL) {
        for (uint32_t i = 0; i < mesh->image_count; ++i) {
            if (mesh->images[i] != NULL) {
                sulfur_graphics_texture_release_idle(mesh->images[i]);
            }
        }
    }
    for (uint32_t i = 0U; i < mesh->reflection_count; ++i) {
        if (mesh->reflections[i].owned) (void)sulfur_graphics_environment_destroy(mesh->reflections[i].environment);
    }
    free(mesh->reflections);
    free(mesh->sections);
    free(mesh->order);
    if (mesh->base == NULL && mesh->image_owner == NULL) free(mesh->images);
    free(mesh);
}

static sulfur_status mesh_create(sulfur_graphics_context *context,
    const sulfur_mesh_asset *asset, sulfur_graphics_mesh *image_owner, sulfur_graphics_mesh **out)
{
    if (out == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *out = NULL;
    if ((image_owner != NULL && (asset == NULL || image_owner->image_count != asset->image_count ||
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
    sulfur_status status = sulfur_graphics_geometry_create_mesh(context, asset, &mesh->geometry);
    for (uint32_t i = 0; image_owner == NULL && i < mesh->image_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_graphics_texture_create_from_image(context, asset->images[i].image, &mesh->images[i]);
    }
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
        status = section_material(mesh, asset, source, transparency, &section->material);
        mesh->blended_count += section->material.surface.coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED;
    }
    if (status == SULFUR_STATUS_SUCCESS && mesh->blended_count != 0) {
        mesh->order = calloc(mesh->blended_count, sizeof(*mesh->order));
        if (mesh->order == NULL) {
            status = SULFUR_STATUS_ALLOCATION_FAILED;
        }
    }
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
    return mesh_create(context, asset, NULL, out);
}

sulfur_status sulfur_graphics_mesh_create_with_shared_images(sulfur_graphics_mesh *owner, const sulfur_mesh_asset *asset,
    sulfur_graphics_mesh **out)
{
    if (owner == NULL) {
        if (out != NULL) *out = NULL;
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return mesh_create(owner->context, asset, owner, out);
}

sulfur_status sulfur_graphics_mesh_create_material_variant(sulfur_graphics_mesh *mesh, const sulfur_mesh_asset *asset,
    const uint32_t *section_materials, uint32_t count, sulfur_graphics_mesh **out)
{
    if (out == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    *out = NULL;
    if (mesh == NULL || asset == NULL || section_materials == NULL || asset->sections == NULL ||
        count != mesh->section_count || asset->section_count != count || asset->image_count != mesh->image_count ||
        (asset->material_count != 0U && asset->materials == NULL) || mesh->variants == UINT32_MAX) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_graphics_mesh *variant = calloc(1U, sizeof(*variant));
    if (variant == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    variant->sections = calloc(count, sizeof(*variant->sections));
    if (variant->sections == NULL) {
        free(variant);
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    variant->context = mesh->context;
    variant->base = mesh;
    variant->geometry = mesh->geometry;
    variant->images = mesh->images;
    variant->image_count = mesh->image_count;
    variant->section_count = count;
    ++mesh->variants;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        sulfur_mesh_section source = asset->sections[i];
        source.material = section_materials[i];
        if (source.material != UINT32_MAX && source.material >= asset->material_count) {
            status = SULFUR_STATUS_INVALID_ARGUMENT;
        } else {
            variant->sections[i] = mesh->sections[i];
            status = section_material(variant, asset, &source, variant->sections[i].transparent_vertices,
                &variant->sections[i].material);
            variant->blended_count += variant->sections[i].material.surface.coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED;
        }
    }
    if (status == SULFUR_STATUS_SUCCESS && variant->blended_count != 0U) {
        variant->order = calloc(variant->blended_count, sizeof(*variant->order));
        if (variant->order == NULL) status = SULFUR_STATUS_ALLOCATION_FAILED;
    }
    if (status == SULFUR_STATUS_SUCCESS) *out = variant;
    else release_mesh(variant);
    return status;
}

sulfur_status sulfur_graphics_mesh_create_occurrence_variant(sulfur_graphics_mesh *mesh,
    const sulfur_scene_instance *instance, uint32_t occurrence, sulfur_graphics_mesh **variant)
{
    if (variant == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    *variant = NULL;
    const sulfur_scene_mesh *source = sulfur_scene_node_mesh(instance, occurrence);
    if (mesh == NULL || mesh->base != NULL || source == NULL || source->geometry.section_count != mesh->section_count ||
        source->geometry.sections == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const size_t count = source->geometry.section_count;
    if (count > SIZE_MAX / sizeof(uint32_t)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    uint32_t *materials = calloc(count, sizeof(*materials));
    if (materials == NULL) {
        return SULFUR_STATUS_ALLOCATION_FAILED;
    }
    bool changed = false;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0U; i < count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_get_material(instance, occurrence, i, &materials[i]);
        changed |= materials[i] != source->geometry.sections[i].material;
    }
    if (status == SULFUR_STATUS_SUCCESS && changed) {
        status = sulfur_graphics_mesh_create_material_variant(mesh, &source->geometry, materials, (uint32_t)count, variant);
    }
    free(materials);
    return status;
}

static int compare_depth(const void *left, const void *right)
{
    const graphics_mesh_order *a = left, *b = right;
    if (a->depth != b->depth) {
        return (a->depth > b->depth) - (a->depth < b->depth);
    }
    return (a->index > b->index) - (a->index < b->index);
}

static sulfur_status draw_section(sulfur_graphics_target *target, sulfur_graphics_geometry *geometry,
    const graphics_mesh_section *section, const sulfur_graphics_mesh_draw *draw)
{
    sulfur_graphics_lit_material lit_material = section->material;
    sulfur_graphics_material *material = &lit_material.surface;
    const uint32_t disabled = draw->disabled_maps;
    const sulfur_graphics_material_map empty = {0};
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_COLORS) != 0U) {
        material->diffuse_map = material->emissive_map = empty;
        if (material->shading != SULFUR_GRAPHICS_SHADING_PBR) {
            material->properties.traditional.ambient_map = material->properties.traditional.specular_map = empty;
        }
    }
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_OPACITY) != 0U) material->opacity_map = empty;
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_NORMALS) != 0U) {
        material->bump_map = lit_material.normal_map = empty;
        if (material->shading != SULFUR_GRAPHICS_SHADING_PBR) material->properties.traditional.normal_map = empty;
    }
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_SURFACE) != 0U) {
        lit_material.roughness_map = lit_material.metallic_map = lit_material.occlusion_map = empty;
        if (material->shading != SULFUR_GRAPHICS_SHADING_PBR) material->properties.traditional.shininess_map = empty;
    }
    if ((disabled & SULFUR_GRAPHICS_MESH_MAP_REFLECTION) != 0U) material->reflection_environment = NULL;
    sulfur_graphics_depth_state depth = draw->depth;
    if (draw->unlit) {
        material->shading = SULFUR_GRAPHICS_SHADING_UNLIT;
    }
    if (material->coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED) {
        depth.write = false;
    }
    if (material->shading != SULFUR_GRAPHICS_SHADING_UNLIT &&
        (material->shading == SULFUR_GRAPHICS_SHADING_PBR || draw->lighting != NULL)) {
        const sulfur_graphics_lighting lighting = {
            .lights = draw->lights, .light_count = draw->light_count,
            .exposure_ev = draw->exposure_ev, .tone_map = draw->tone_map,
        };
        lit_material.receive_shadows &= !draw->ignore_shadows;
        return sulfur_graphics_draw_lit_range(target, geometry, &lit_material,
            draw->lighting != NULL ? draw->lighting : &lighting,
            draw->model, draw->view, draw->projection, depth, section->topology, section->first_index, section->index_count);
    }
    return sulfur_graphics_draw_material_range(target, geometry, material,
        draw->lights, draw->light_count, draw->model, draw->view, draw->projection, depth,
        section->topology, section->first_index, section->index_count);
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
        const graphics_mesh_section *section = &mesh->sections[i];
        if (section->topology == SULFUR_GRAPHICS_TRIANGLES &&
            section->material.surface.coverage != SULFUR_GRAPHICS_COVERAGE_BLENDED) {
            ++*count;
        }
    }
    if (casters == NULL) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (capacity < *count) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    size_t next = 0U;
    for (uint32_t i = 0U; i < mesh->section_count; ++i) {
        const graphics_mesh_section *section = &mesh->sections[i];
        if (section->topology == SULFUR_GRAPHICS_TRIANGLES &&
            section->material.surface.coverage != SULFUR_GRAPHICS_COVERAGE_BLENDED) {
            casters[next++] = (sulfur_graphics_shadow_caster){.geometry = mesh->geometry, .model = model,
                .cull = depth.cull, .clockwise_front = depth.clockwise_front, .material = &section->material.surface,
                .first_index = section->first_index, .index_count = section->index_count};
        }
    }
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
    if (mesh->blended_count != 0) {
        sulfur_mat4f view_model = sulfur_transform_compose_f32(draw->view, draw->model);
        uint32_t blended = 0;
        for (uint32_t i = 0; i < mesh->section_count; ++i) {
            const graphics_mesh_section *section = &mesh->sections[i];
            if (section->material.surface.coverage == SULFUR_GRAPHICS_COVERAGE_BLENDED) {
                sulfur_vec3f point;
                sulfur_status status = sulfur_transform_point_f32(view_model, section->center, &point);
                if (status != SULFUR_STATUS_SUCCESS) {
                    return status;
                }
                mesh->order[blended++] = (graphics_mesh_order){i, point.z};
            }
        }
        qsort(mesh->order, mesh->blended_count, sizeof(*mesh->order), compare_depth);
    }
    size_t first_draw = target->draw_count, first_aux = target->aux_count;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < mesh->section_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        const graphics_mesh_section *section = &mesh->sections[i];
        if (section->material.surface.coverage != SULFUR_GRAPHICS_COVERAGE_BLENDED) {
            status = draw_section(target, geometry, section, draw);
        }
    }
    for (uint32_t i = 0; i < mesh->blended_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = draw_section(target, geometry, &mesh->sections[mesh->order[i].index], draw);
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
    status = sulfur_scene_instance_get_render_transform(instance, occurrence, origin, &resolved.model);
    if (status == SULFUR_STATUS_SUCCESS) {
        const float *m = resolved.model.m;
        const sulfur_vec3f x = {m[0], m[4], m[8]}, y = {m[1], m[5], m[9]}, z = {m[2], m[6], m[10]};
        resolved.depth.clockwise_front ^= sulfur_vec3f_dot(x, sulfur_vec3f_cross(y, z)) < 0.f;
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
        for (uint32_t i = 0; mesh->image_owner == NULL && i < mesh->image_count; ++i) {
            total += mesh->images[i]->allocated_size;
        }
    }
    for (uint32_t i = 0U; i < mesh->reflection_count; ++i) {
        sulfur_graphics_environment_stats stats;
        if (mesh->reflections[i].owned &&
            sulfur_graphics_environment_get_stats(mesh->reflections[i].environment,&stats) == SULFUR_STATUS_SUCCESS) {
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
        if (mesh->images[i]->frame_references != 0) {
            return SULFUR_STATUS_RESOURCE_BUSY;
        }
    }
    VkResult result = vkQueueWaitIdle(mesh->context->device->queue);
    if (result != VK_SUCCESS && result != VK_ERROR_DEVICE_LOST) {
        return sulfur_vk_status(result);
    }
    release_mesh(mesh);
    return sulfur_vk_status(result);
}
