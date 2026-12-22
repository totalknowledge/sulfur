#define _GNU_SOURCE
#include "x3d_internal.h"

static enum element material_type(const sulfur_x3d_node *node)
{
    if (node == NULL) return X3D_UNKNOWN;
    if (strcmp(node->type, "Material") == 0) return X3D_MATERIAL;
    if (strcmp(node->type, "PhysicalMaterial") == 0) return X3D_PHYSICAL;
    if (strcmp(node->type, "UnlitMaterial") == 0) return X3D_UNLIT;
    if (strcmp(node->type, "TwoSidedMaterial") == 0) return X3D_TWO_SIDED;
    return X3D_UNKNOWN;
}

static sulfur_status traditional_material(const struct conversion *conversion, const sulfur_x3d_node *node,
    bool back, sulfur_mesh_material *material)
{
    static const char *const fields[2][6] = {
        {"ambientIntensity", "diffuseColor", "emissiveColor", "specularColor", "shininess", "transparency"},
        {"backAmbientIntensity", "backDiffuseColor", "backEmissiveColor", "backSpecularColor", "backShininess", "backTransparency"},
    };
    const char *const *names = fields[back];
    const float ambient = x3d_internal_document_number(conversion, node, names[0], .2f);
    const float shininess = x3d_internal_document_number(conversion, node, names[4], .2f);
    const float transparency = x3d_internal_document_number(conversion, node, names[5], 0);
    if (ambient < 0 || ambient > 1 || shininess < 0 || shininess > 1 || transparency < 0 || transparency > 1) {
        x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_FIELD, node,
            ambient < 0 || ambient > 1 ? names[0] : shininess < 0 || shininess > 1 ? names[4] : names[5],
            "Expected a value between zero and one");
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    material->diffuse = x3d_internal_document_vector(conversion, node, names[1], (sulfur_vec3f){.8f, .8f, .8f});
    material->emissive = x3d_internal_document_vector(conversion, node, names[2], (sulfur_vec3f){0});
    material->specular = x3d_internal_document_vector(conversion, node, names[3], (sulfur_vec3f){0});
    material->ambient = sulfur_vec3f_scale(material->diffuse, ambient);
    material->ambient_intensity = ambient;
    material->ambient_intensity_explicit = true;
    material->ambient_uses_diffuse = true;
    material->normalized_shininess = shininess;
    material->normalized_shininess_explicit = true;
    material->opacity = 1 - transparency;
    return SULFUR_STATUS_SUCCESS;
}

static const struct x3d_texture_field {
    const char *field, *mapping;
    unsigned material_types;
} material_texture_fields[] = {
    {"emissiveTexture", "emissiveTextureMapping", (1U << X3D_MATERIAL) | (1U << X3D_PHYSICAL) | (1U << X3D_UNLIT)},
    {"normalTexture", "normalTextureMapping", (1U << X3D_MATERIAL) | (1U << X3D_PHYSICAL) | (1U << X3D_UNLIT)},
    {"occlusionTexture", "occlusionTextureMapping", (1U << X3D_MATERIAL) | (1U << X3D_PHYSICAL)},
    {"baseTexture", "baseTextureMapping", 1U << X3D_PHYSICAL},
    {"metallicRoughnessTexture", "metallicRoughnessTextureMapping", 1U << X3D_PHYSICAL},
    {"ambientTexture", "ambientTextureMapping", 1U << X3D_MATERIAL},
    {"diffuseTexture", "diffuseTextureMapping", 1U << X3D_MATERIAL},
    {"shininessTexture", "shininessTextureMapping", 1U << X3D_MATERIAL},
    {"specularTexture", "specularTextureMapping", 1U << X3D_MATERIAL},
};

static sulfur_status material_textures(struct conversion *conversion, const sulfur_x3d_node *node, enum element type)
{
    const sulfur_x3d_document *document = conversion->document;
    enum { TEXTURE_FIELDS = sizeof(material_texture_fields) / sizeof(*material_texture_fields) };
    const sulfur_x3d_node *sources[TEXTURE_FIELDS] = {0};
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
         child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
        unsigned i = 0;
        for (; i < TEXTURE_FIELDS; ++i) {
            const struct x3d_texture_field *field = &material_texture_fields[i];
            if ((field->material_types & (1U << type)) != 0 && child->container_field != NULL &&
                strcmp(child->container_field, field->field) == 0) break;
        }
        if (i == TEXTURE_FIELDS) {
            x3d_internal_unsupported(conversion, child, NULL, "Unsupported material child");
            continue;
        }
        if (!x3d_internal_version_four(conversion)) {
            return x3d_internal_invalid_field(conversion, child, "containerField", "Material texture fields require X3D 4.0");
        }
        if (!x3d_internal_token_in("ImageTexture PixelTexture MovieTexture ImageTexture3D PixelTexture3D "
            "ComposedTexture3D ComposedCubeMapTexture GeneratedCubeMapTexture ImageCubeMapTexture",
            child->type)) {
            return x3d_internal_invalid_field(conversion, child, "containerField", "Expected a single texture node");
        }
        if (sources[i] != NULL) {
            return x3d_internal_invalid_field(conversion, child, "containerField", "Material texture field has more than one child");
        }
        sources[i] = x3d_internal_resolved_node(conversion, child, material_texture_fields[i].field, true);
    }
    sulfur_x3d_material_texture textures[TEXTURE_FIELDS] = {0};
    uint32_t count = 0;
    for (unsigned i = 0; i < TEXTURE_FIELDS; ++i) {
        const struct x3d_texture_field *field = &material_texture_fields[i];
        if ((field->material_types & (1U << type)) == 0) continue;
        const sulfur_x3d_field *mapping = sulfur_x3d_find_field(document, node->id, field->mapping);
        if (mapping != NULL && !x3d_internal_version_four(conversion)) {
            return x3d_internal_invalid_field(conversion, node, field->mapping, "Material texture mappings require X3D 4.0");
        }
        const char *name = mapping != NULL ? mapping->value.strings[0] : "";
        if (sources[i] != NULL || *name != '\0') {
            textures[count++] = (sulfur_x3d_material_texture){field->field, name,
                sources[i] != NULL ? sources[i]->id : UINT32_MAX};
        }
    }
    if (count != 0) {
        binding->textures = calloc(count, sizeof(*binding->textures));
        if (binding->textures == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
        for (uint32_t i = 0; i < count; ++i) {
            char *mapping = strdup(textures[i].mapping);
            if (mapping == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
            binding->textures[i] = textures[i];
            binding->textures[i].mapping = mapping;
            ++binding->texture_count;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status material_from_document(struct conversion *conversion, const sulfur_x3d_node *node, bool back,
    sulfur_mesh_material *material)
{
    const enum element type = material_type(node);
    *material = sulfur_mesh_material_default(type == X3D_PHYSICAL ? SULFUR_SHADING_PBR :
        type == X3D_UNLIT || node == NULL ? SULFUR_SHADING_UNLIT : SULFUR_SHADING_TRADITIONAL);
    material->color_encoding = SULFUR_COLOR_LINEAR;
    material->coverage_explicit = false;
    if (node == NULL) return SULFUR_STATUS_SUCCESS;

    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (type == X3D_MATERIAL || type == X3D_TWO_SIDED) {
        status = traditional_material(conversion, node, back, material);
    } else {
        const float transparency = x3d_internal_document_number(conversion, node, "transparency", 0);
        if (transparency < 0 || transparency > 1) {
            return x3d_internal_invalid_field(conversion, node, "transparency", "Expected a value between zero and one");
        }
        material->opacity = 1 - transparency;
        if (type == X3D_UNLIT) {
            material->emissive = x3d_internal_document_vector(conversion, node, "emissiveColor", (sulfur_vec3f){1, 1, 1});
            material->diffuse = (sulfur_vec3f){0};
            material->ignore_shadows = true;
            material->unlit_emission_base = true;
        } else {
            material->diffuse = x3d_internal_document_vector(conversion, node, "baseColor", (sulfur_vec3f){1, 1, 1});
            material->emissive = x3d_internal_document_vector(conversion, node, "emissiveColor", (sulfur_vec3f){0});
            material->pbr.metallic = x3d_internal_document_number(conversion, node, "metallic", 1);
            material->pbr.roughness = x3d_internal_document_number(conversion, node, "roughness", 1);
            if (material->pbr.metallic < 0 || material->pbr.metallic > 1) {
                return x3d_internal_invalid_field(conversion, node, "metallic", "Expected a value between zero and one");
            }
            if (material->pbr.roughness < 0 || material->pbr.roughness > 1) {
                return x3d_internal_invalid_field(conversion, node, "roughness", "Expected a value between zero and one");
            }
        }
    }
    if (status != SULFUR_STATUS_SUCCESS) return status;
    material->coverage = material->opacity < 1.f ? SULFUR_COVERAGE_BLENDED : SULFUR_COVERAGE_OPAQUE;
    if (type != X3D_TWO_SIDED) {
        const float scale = x3d_internal_document_number(conversion, node, "normalScale", 1);
        const float occlusion = type == X3D_UNLIT ? 1 : x3d_internal_document_number(conversion, node, "occlusionStrength", 1);
        if (!x3d_internal_version_four(conversion)) {
            const sulfur_x3d_document *document = conversion->document;
            if (sulfur_x3d_find_field(document, node->id, "normalScale") != NULL ||
                sulfur_x3d_find_field(document, node->id, "occlusionStrength") != NULL) {
                return x3d_internal_invalid_field(conversion, node, NULL, "Material normalScale and occlusionStrength require X3D 4.0");
            }
        }
        if (scale < 0) return x3d_internal_invalid_field(conversion, node, "normalScale", "Expected a nonnegative value");
        if (occlusion < 0 || occlusion > 1) {
            return x3d_internal_invalid_field(conversion, node, "occlusionStrength", "Expected a value between zero and one");
        }
        material->normal_map.strength = scale;
        material->normal_map.options |= SULFUR_MESH_MAP_STRENGTH;
        material->pbr.normal_strength = scale;
        material->pbr.occlusion_map.strength = occlusion;
        material->pbr.occlusion_map.options |= SULFUR_MESH_MAP_STRENGTH;
    }
    return sulfur_mesh_material_validate(material, 0);
}

static bool supported_texture(const sulfur_x3d_node *node)
{
    return strcmp(node->type, "ImageTexture") == 0 || strcmp(node->type, "PixelTexture") == 0;
}

static void bind_texture_image(struct composition *composition, uint32_t index, bool backdrop,
    struct x3d_binding *binding)
{
    binding->texture.image = binding->published.image = index;
    binding->texture.enabled = true;
    if (!backdrop) composition->images[index].backdrop_only = false;
}

static uint32_t find_texture_path(const struct composition *composition, const char *path)
{
    for (uint32_t i = 0; path != NULL && i < composition->image_count; ++i) {
        const char *cached = composition->images[i].path;
        if (cached != NULL && strcmp(cached, path) == 0) return i;
    }
    return UINT32_MAX;
}

static sulfur_status retain_texture_image(struct composition *composition, const asset_decoded_image *decoded,
    const char *path, bool backdrop, uint32_t *index)
{
    const uint32_t match = sulfur_image_find_equivalent(decoded->image,composition->image_count,
        sulfur_mesh_image_at,composition->images);
    if (match != UINT32_MAX) {
        sulfur_image_destroy(decoded->image);
        *index = match;
        return SULFUR_STATUS_SUCCESS;
    }
    size_t retained = composition->image_bytes;
    const size_t limit = composition->config->composition.max_image_bytes;
    const size_t path_bytes = path != NULL ? strlen(path) + 1 : 0;
    if (composition->image_count >= X3D_IMAGE_COUNT ||
        !sulfur_image_charge_retention(decoded->image,path_bytes,limit,&retained)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    char *name = path != NULL ? strdup(path) : NULL;
    if (path != NULL && name == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    composition->image_bytes = retained;
    *index = composition->image_count++;
    composition->images[*index] = (sulfur_mesh_image){.path = name, .image = decoded->image,
        .has_transparency = decoded->transparent, .backdrop_only = backdrop};
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_resolve_texture_image(struct conversion *conversion, const sulfur_x3d_node *node,
    const sulfur_x3d_field *value, bool packed, bool backdrop, struct x3d_binding *binding)
{
    if (value == NULL || value->count == 0) {
        return SULFUR_STATUS_SUCCESS;
    }
    struct composition *composition = conversion->composition;
    sulfur_image_limits limits = {.max_dimension = X3D_IMAGE_DIMENSION, .max_source_bytes = X3D_IMAGE_SOURCE_BYTES,
        .max_decoded_bytes = 32U << 20, .max_temporary_bytes = 64U << 20, .max_jpeg_coefficient_bytes = 32U << 20,
        .retain_png_samples = true};
    const size_t retained_limit = composition->config->composition.max_image_bytes;
    if (retained_limit < limits.max_decoded_bytes) limits.max_decoded_bytes = retained_limit;
    if (packed) {
        const size_t available = composition->config->composition.max_image_bytes - composition->image_bytes;
        if (available < limits.max_decoded_bytes) limits.max_decoded_bytes = available;
        asset_decoded_image decoded = {0};
        uint32_t index;
        sulfur_status status = SULFUR_STATUS_INVALID_RANGE;
        if (limits.max_decoded_bytes >= 4 && composition->image_count < X3D_IMAGE_COUNT)
            status = sulfur_image_create_packed_u32(value->value.image.width,value->value.image.height,
                value->value.image.components,value->value.image.pixels,
                (size_t)value->value.image.width*value->value.image.height,true,&limits,&decoded.image);
        if (status == SULFUR_STATUS_SUCCESS)
            status = asset_image_info(decoded.image, &decoded.info, &decoded.transparent);
        if (status == SULFUR_STATUS_SUCCESS)
            status = retain_texture_image(composition, &decoded, NULL, backdrop, &index);
        if (status != SULFUR_STATUS_SUCCESS) {
            sulfur_image_destroy(decoded.image);
            if (status != SULFUR_STATUS_ALLOCATION_FAILED)
                x3d_internal_conversion_diagnostic(conversion->diagnostic, SULFUR_X3D_DIAGNOSTIC_LIMIT, node, "image",
                    "PixelTexture exceeds configured dimension or decoded image limits");
            return status;
        }
        binding->texture_components = value->value.image.components;
        bind_texture_image(composition, index, backdrop, binding);
        return SULFUR_STATUS_SUCCESS;
    }
    size_t url_offset = 0;
    for (size_t f = node->first_field; !packed && f < node->first_field + node->field_count; ++f) {
        const sulfur_x3d_field *previous = sulfur_x3d_get_field(conversion->document,f);
        if (previous == value) break;
        const size_t length = strlen(previous->name);
        if (previous->type == SULFUR_X3D_MFSTRING && (strcmp(previous->name,"url") == 0 ||
            (length > 3 && strcmp(previous->name + length - 3,"Url") == 0))) url_offset += previous->count;
    }
    sulfur_x3d_document_diagnostic attempts[8];
    size_t attempt_count = 0, omitted = 0;
    uint32_t selected = UINT32_MAX;
    for (size_t i = 0; i < value->count; ++i) {
        const char *url = value->value.strings[i];
        const bool data = strncmp(url, "data:", 5) == 0;
        const bool legacy = composition->config->resolve_relative == NULL;
        if (legacy && !data) selected = find_texture_path(composition, url);
        if (selected != UINT32_MAX) break;

        sulfur_asset_location location = {0};
        sulfur_asset_resource resource = {0};
        sulfur_status status = SULFUR_STATUS_SUCCESS;
        const char *identity = NULL;
        if (!data) {
            status = x3d_internal_composition_resource(conversion, node, url_offset + i, limits.max_source_bytes, &resource, &location);
            if (status == SULFUR_STATUS_SUCCESS && resource.size == 0) status = SULFUR_STATUS_TRANSFER_FAILED;
            if (status == SULFUR_STATUS_SUCCESS) {
                identity = location.effective != NULL ? location.effective :
                    location.resolved != NULL ? location.resolved : legacy ? url : NULL;
                selected = find_texture_path(composition, identity);
            }
        }
        const bool retrieval = status != SULFUR_STATUS_SUCCESS;
        if (!retrieval && selected == UINT32_MAX && limits.max_decoded_bytes < 4) status = SULFUR_STATUS_INVALID_RANGE;
        if (status == SULFUR_STATUS_SUCCESS && selected == UINT32_MAX) {
            asset_decoded_image decoded;
            status = asset_image_decode_resource(&resource, data ? url : NULL, NULL, false, resource.size,
                composition->config->composition.max_transfer_bytes, &composition->transfer.used.bytes, &limits,
                &composition->deadline, &decoded);
            if (status == SULFUR_STATUS_SUCCESS) {
                status = retain_texture_image(composition, &decoded, identity, backdrop, &selected);
                if (status != SULFUR_STATUS_SUCCESS) sulfur_image_destroy(decoded.image);
            }
        }
        sulfur_x3d_document_diagnostic attempt = {0};
        if (status != SULFUR_STATUS_SUCCESS && !data) x3d_internal_resource_diagnostic_url(&attempt, &location, url);
        sulfur_asset_resource_release(&resource);
        if (status == SULFUR_STATUS_SUCCESS) break;
        if (status == SULFUR_STATUS_ALLOCATION_FAILED) return status;
        const sulfur_status interruption = x3d_internal_composition_status(composition);
        if (interruption != SULFUR_STATUS_SUCCESS) return interruption;
        if (status == SULFUR_STATUS_RESOURCE_BUSY) return status;
        const char *reason = location.failure_reason[0] != '\0' ? location.failure_reason : sulfur_status_string(status);
        if (attempt_count < sizeof(attempts)/sizeof(*attempts)) {
            char effective_url[sizeof(attempt.effective_url)];
            memcpy(effective_url,attempt.effective_url,sizeof(effective_url));
            x3d_internal_conversion_diagnostic(&attempt,status == SULFUR_STATUS_INVALID_RANGE ? SULFUR_X3D_DIAGNOSTIC_LIMIT :
                retrieval ? SULFUR_X3D_DIAGNOSTIC_IO : SULFUR_X3D_DIAGNOSTIC_RESOURCE_DECODING,
                node,value->name,reason);
            snprintf(attempt.effective_url,sizeof(attempt.effective_url),"%s",data ? "data URI" : effective_url);
            const char *source = x3d_document_url_source(conversion->document, node->id, value->name, &attempt);
            if (source != NULL) snprintf(attempt.source, sizeof(attempt.source), "%s", source);
            bool duplicate = false;
            for (size_t previous = 0; previous < attempt_count; ++previous) {
                duplicate = strcmp(attempts[previous].effective_url, attempt.effective_url) == 0 &&
                    strcmp(attempts[previous].reason, attempt.reason) == 0;
                if (duplicate) break;
            }
            if (!duplicate) attempts[attempt_count++] = attempt;
        } else {
            ++omitted;
        }
    }
    sulfur_x3d_scene_information *info = &conversion->model->info;
    if (selected != UINT32_MAX) {
        binding->texture_components = asset_image_source_components(composition->images[selected].image);
        bind_texture_image(composition, selected, backdrop, binding);
    }
    for (size_t i = 0; i < attempt_count; ++i) {
        attempts[i].recovered = selected != UINT32_MAX;
        x3d_internal_record_diagnostic(conversion->model, &attempts[i]);
    }
    info->dropped_diagnostic_count += omitted;
    return SULFUR_STATUS_SUCCESS;
}

static void texture_filters(struct conversion *conversion, const sulfur_x3d_node *properties, sulfur_mesh_map *map)
{
    const char *fields[] = {"magnificationFilter", "minificationFilter"};
    sulfur_texture_filter *filters[] = {&map->sampler.magnification, &map->sampler.minification};
    map->sampler.mipmapped = x3d_internal_document_boolean(conversion, properties, "generateMipMaps");
    for (unsigned i = 0; i < 2; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(conversion->document, properties->id, fields[i]);
        if (field == NULL || strcmp(field->value.strings[0], "DEFAULT") == 0) continue;
        const char *value = field->value.strings[0];
        if (x3d_internal_token_in("NEAREST_PIXEL FASTEST", value)) {
            *filters[i] = SULFUR_TEXTURE_FILTER_NEAREST;
        } else if (x3d_internal_token_in("AVG_PIXEL NICEST", value)) {
            *filters[i] = SULFUR_TEXTURE_FILTER_LINEAR;
        } else if (i == 1 && x3d_internal_token_in("NEAREST_PIXEL_NEAREST_MIPMAP NEAREST_PIXEL_AVG_MIPMAP "
            "AVG_PIXEL_NEAREST_MIPMAP AVG_PIXEL_AVG_MIPMAP", value)) {
            *filters[i] = strncmp(value, "NEAREST", 7) == 0 ?
                SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
            map->sampler.mipmap = strstr(value, "_NEAREST_MIPMAP") != NULL ?
                SULFUR_TEXTURE_FILTER_NEAREST : SULFUR_TEXTURE_FILTER_LINEAR;
            map->sampler.mipmapped = true;
        } else {
            x3d_internal_unsupported(conversion, properties, fields[i], "Unsupported texture filter");
        }
    }
    const unsigned nearest = SULFUR_MESH_MAP_NEAREST_U | SULFUR_MESH_MAP_NEAREST_V;
    if ((map->options & nearest) == nearest && (map->sampler.magnification != SULFUR_TEXTURE_FILTER_DEFAULT ||
        map->sampler.minification != SULFUR_TEXTURE_FILTER_DEFAULT || map->sampler.mipmapped)) {
        map->options &= ~nearest;
        if (map->sampler.magnification == SULFUR_TEXTURE_FILTER_DEFAULT) {
            map->sampler.magnification = SULFUR_TEXTURE_FILTER_NEAREST;
        }
        if (map->sampler.minification == SULFUR_TEXTURE_FILTER_DEFAULT) {
            map->sampler.minification = SULFUR_TEXTURE_FILTER_NEAREST;
        }
    }
}

sulfur_status x3d_internal_resolve_texture(struct conversion *conversion, const sulfur_x3d_node *node, bool backdrop)
{
    sulfur_x3d *model = conversion->model;
    struct x3d_binding *binding = &model->bindings[node->id];
    if (binding->texture_resolved) {
        if (!backdrop && binding->texture.enabled) conversion->composition->images[binding->texture.image].backdrop_only = false;
        return SULFUR_STATUS_SUCCESS;
    }
    binding->texture_resolved = true;
    binding->texture = sulfur_mesh_map_default();
    binding->texture.flip_v = true;
    binding->texture.wrap_u = x3d_internal_document_boolean(conversion, node, "repeatS") ?
        SULFUR_TEXTURE_WRAP_REPEAT : SULFUR_TEXTURE_WRAP_CLAMP;
    binding->texture.wrap_v = x3d_internal_document_boolean(conversion, node, "repeatT") ?
        SULFUR_TEXTURE_WRAP_REPEAT : SULFUR_TEXTURE_WRAP_CLAMP;
    const sulfur_x3d_document *document = conversion->document;
    const bool packed = strcmp(node->type, "PixelTexture") == 0;
    if (packed) binding->texture.options |= SULFUR_MESH_MAP_NEAREST_U | SULFUR_MESH_MAP_NEAREST_V;
    const char *field = packed ? "image" : "url";
    x3d_internal_inspect_fields(conversion, node, packed ? "image repeatS repeatT description" : "url repeatS repeatT description load");
    const sulfur_x3d_node *properties = NULL;
    for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, node->first_child);
         child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
        if (strcmp(child->type, "TextureProperties") != 0) {
            x3d_internal_unsupported(conversion, child, NULL, "Unsupported texture child");
            continue;
        }
        const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, "textureProperties", true);
        if (resolved == NULL) continue;
        if (properties != NULL) {
            return x3d_internal_invalid_field(conversion, child, "containerField", "Texture has more than one TextureProperties node");
        }
        properties = resolved;
    }
    if (properties != NULL) {
        x3d_internal_inspect_fields(conversion, properties, "boundaryModeR boundaryModeS boundaryModeT "
            "minificationFilter magnificationFilter generateMipMaps");
        texture_filters(conversion, properties, &binding->texture);
        x3d_internal_inspect_children(conversion, properties);
        const char *names[] = {"boundaryModeS", "boundaryModeT"};
        sulfur_texture_wrap *wrap[] = {&binding->texture.wrap_u, &binding->texture.wrap_v};
        for (unsigned i = 0; i < 2; ++i) {
            const sulfur_x3d_field *mode = sulfur_x3d_find_field(document, properties->id, names[i]);
            *wrap[i] = SULFUR_TEXTURE_WRAP_REPEAT;
            if (mode == NULL || strcmp(mode->value.strings[0], "REPEAT") == 0) continue;
            if (strcmp(mode->value.strings[0], "CLAMP_TO_EDGE") == 0 ||
                strcmp(mode->value.strings[0], "CLAMP") == 0) {
                *wrap[i] = SULFUR_TEXTURE_WRAP_CLAMP;
            } else if (strcmp(mode->value.strings[0], "MIRRORED_REPEAT") == 0) {
                *wrap[i] = SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT;
            } else {
                x3d_internal_unsupported(conversion, properties, names[i], "Unsupported texture boundary mode");
            }
        }
    }
    if (!packed) {
        binding->image_binding = (sulfur_texture_resource){.image = UINT32_MAX,.sampler = binding->texture.sampler};
        binding->texture.texture = &binding->image_binding;
        binding->texture.options |= SULFUR_MESH_MAP_DYNAMIC_IMAGE;
    }
    if (!packed && !x3d_internal_document_boolean(conversion,node,"load")) return SULFUR_STATUS_SUCCESS;
    const sulfur_status status = x3d_internal_resolve_texture_image(conversion,node,
        sulfur_x3d_find_field(document,node->id,field),packed,backdrop,binding);
    if (!packed) binding->image_binding.image = binding->texture.image;
    if (status == SULFUR_STATUS_SUCCESS && binding->texture.enabled && binding->texture.sampler.mipmapped) {
        conversion->composition->images[binding->texture.image].material_mipmaps = true;
    }
    return status;
}

static sulfur_status apply_material_textures(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_mesh_material *material)
{
    sulfur_x3d *model = conversion->model;
    const bool physical = material->shading == SULFUR_SHADING_PBR;
    const char *fields[] = {"diffuseTexture", "baseTexture", "ambientTexture", "specularTexture", "shininessTexture",
        "emissiveTexture", "normalTexture", "occlusionTexture", "metallicRoughnessTexture"};
    sulfur_mesh_map *maps[] = {&material->diffuse_map, &material->diffuse_map, &material->ambient_map,
        &material->specular_map, &material->shininess_map, &material->emissive_map,
        physical ? &material->pbr.normal_map : &material->normal_map, &material->pbr.occlusion_map,
        &material->pbr.metallic_map};
    for (unsigned i = 0; i < sizeof(fields) / sizeof(*fields); ++i) {
        const sulfur_x3d_material_texture *association = sulfur_x3d_get_material_texture(model, node->id, fields[i]);
        if (association == NULL || association->texture_node == UINT32_MAX) continue;
        const sulfur_x3d_node *texture = sulfur_x3d_get_node(conversion->document, association->texture_node);
        if (!supported_texture(texture)) {
            x3d_internal_unsupported(conversion, texture, fields[i], "Unsupported material texture node");
            continue;
        }
        const sulfur_status status = x3d_internal_resolve_texture(conversion,texture,false);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        sulfur_mesh_map loaded = model->bindings[texture->id].texture;
        if (*association->mapping != '\0') loaded.texcoord_name = association->mapping;
        if (!loaded.enabled && (loaded.options & SULFUR_MESH_MAP_DYNAMIC_IMAGE) == 0) continue;
        const float strength = maps[i]->strength;
        *maps[i] = loaded;
        maps[i]->strength = strength;
        if (i == 4) maps[i]->channel = SULFUR_TEXTURE_ALPHA;
        if (i == 6 && !physical) maps[i]->options |= SULFUR_MESH_MAP_STRENGTH;
        if (i == 7) {
            maps[i]->channel = SULFUR_TEXTURE_RED;
            maps[i]->options |= SULFUR_MESH_MAP_VALUE_RANGE;
            maps[i]->value_base = 1.f - strength;
            maps[i]->value_gain = strength;
        }
        if (i == 8) {
            maps[i]->channel = SULFUR_TEXTURE_BLUE;
            material->pbr.roughness_map = loaded;
            material->pbr.roughness_map.channel = SULFUR_TEXTURE_GREEN;
        }
    }
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status add_material(struct conversion *conversion, const sulfur_mesh_material *description, uint32_t *index)
{
    sulfur_mesh_material *materials = x3d_internal_grow(conversion->materials, conversion->material_count,
        &conversion->material_capacity, sizeof(*materials));
    if (materials == NULL) return SULFUR_STATUS_ALLOCATION_FAILED;
    conversion->materials = materials;
    *index = conversion->material_count;
    materials[conversion->material_count++] = *description;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status resolve_material(struct conversion *conversion, const sulfur_x3d_node *node,
    uint32_t *material, uint32_t *back_material)
{
    sulfur_x3d_binding *binding = node == NULL ? NULL : &conversion->model->bindings[node->id].published;
    uint32_t *index = node == NULL ? &conversion->default_material : &binding->material;
    const enum element type = material_type(node);
    if (*index == UINT32_MAX) {
        if ((type == X3D_UNLIT || type == X3D_PHYSICAL) && !x3d_internal_version_four(conversion)) {
            return x3d_internal_invalid_field(conversion, node, NULL, "This material node requires X3D 4.0");
        }
        sulfur_mesh_material description, back;
        sulfur_status status = material_from_document(conversion, node, false, &description);
        if (status == SULFUR_STATUS_SUCCESS && type == X3D_TWO_SIDED) {
            status = material_from_document(conversion, node, true, &back);
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (node != NULL) {
            const char *fields = type == X3D_TWO_SIDED ?
                "ambientIntensity diffuseColor emissiveColor specularColor shininess transparency separateBackColor "
                "backAmbientIntensity backDiffuseColor backEmissiveColor backSpecularColor backShininess backTransparency" :
                type == X3D_PHYSICAL ?
                "baseColor metallic roughness emissiveColor transparency normalScale occlusionStrength baseTextureMapping "
                "metallicRoughnessTextureMapping emissiveTextureMapping normalTextureMapping occlusionTextureMapping" :
                type == X3D_UNLIT ? "emissiveColor transparency normalScale emissiveTextureMapping normalTextureMapping" :
                "ambientIntensity diffuseColor emissiveColor specularColor shininess transparency normalScale occlusionStrength "
                "ambientTextureMapping diffuseTextureMapping emissiveTextureMapping specularTextureMapping shininessTextureMapping "
                "normalTextureMapping occlusionTextureMapping";
            x3d_internal_inspect_fields(conversion, node, fields);
            status = material_textures(conversion, node, type);
            if (status == SULFUR_STATUS_SUCCESS) status = apply_material_textures(conversion, node, &description);
        }
        if (status == SULFUR_STATUS_SUCCESS) status = add_material(conversion, &description, index);
        if (status == SULFUR_STATUS_SUCCESS && type == X3D_TWO_SIDED) {
            const sulfur_x3d_field *separate = sulfur_x3d_find_field(conversion->document, node->id, "separateBackColor");
            if (separate != NULL && separate->value.boolean) {
                status = add_material(conversion, &back, &binding->back_material);
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    *material = *index;
    *back_material = binding != NULL ? binding->back_material : UINT32_MAX;
    return SULFUR_STATUS_SUCCESS;
}

static sulfur_status appearance_coverage(struct conversion *conversion, const sulfur_x3d_node *node,
    sulfur_scene_material_coverage *coverage)
{
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *mode = sulfur_x3d_find_field(document, node->id, "alphaMode");
    const sulfur_x3d_field *cutoff = sulfur_x3d_find_field(document, node->id, "alphaCutoff");
    if ((mode != NULL || cutoff != NULL) && !x3d_internal_version_four(conversion)) {
        return x3d_internal_invalid_field(conversion, node, mode != NULL ? "alphaMode" : "alphaCutoff", "Alpha coverage requires X3D 4.0");
    }
    *coverage = (sulfur_scene_material_coverage){.alpha_cutoff = x3d_internal_document_number(conversion, node, "alphaCutoff", .5f)};
    if (coverage->alpha_cutoff < 0 || coverage->alpha_cutoff > 1) {
        return x3d_internal_invalid_field(conversion, node, "alphaCutoff", "Expected a value between zero and one");
    }
    if (mode == NULL || strcmp(mode->value.strings[0], "AUTO") == 0) return SULFUR_STATUS_SUCCESS;
    const char *name = mode->value.strings[0];
    coverage->enabled = true;
    if (strcmp(name, "OPAQUE") == 0) {
        coverage->mode = SULFUR_COVERAGE_OPAQUE;
    } else if (strcmp(name, "MASK") == 0) {
        coverage->mode = SULFUR_COVERAGE_MASKED;
    } else if (strcmp(name, "BLEND") == 0) {
        coverage->mode = SULFUR_COVERAGE_BLENDED;
    } else {
        return x3d_internal_invalid_field(conversion, node, "alphaMode", "Expected AUTO, OPAQUE, MASK or BLEND");
    }
    return SULFUR_STATUS_SUCCESS;
}

static bool matching_material_textures(const struct x3d_binding *front, const struct x3d_binding *back)
{
    if (front->texture_count != back->texture_count) return false;
    for (uint32_t i = 0; i < front->texture_count; ++i) {
        const sulfur_x3d_material_texture a = front->textures[i], b = back->textures[i];
        if (strcmp(a.field, b.field) != 0 || strcmp(a.mapping, b.mapping) != 0 || a.texture_node != b.texture_node) {
            return false;
        }
    }
    return true;
}

static sulfur_status resolve_texture_transform(struct conversion *conversion, const sulfur_x3d_node *node)
{
    struct x3d_binding *binding = &conversion->model->bindings[node->id];
    if (binding->published.texture_transform == node->id) return SULFUR_STATUS_SUCCESS;
    x3d_internal_inspect_fields(conversion, node, "center rotation scale translation mapping");
    x3d_internal_inspect_children(conversion, node);
    const sulfur_x3d_document *document = conversion->document;
    if (!x3d_internal_version_four(conversion) && sulfur_x3d_find_field(document, node->id, "mapping") != NULL) {
        return x3d_internal_invalid_field(conversion, node, "mapping", "TextureTransform.mapping requires X3D 4.0");
    }
    sulfur_texture_transform transform = {.scale = {1, 1}};
    const char *fields[] = {"center", "scale", "translation"};
    sulfur_vec2f *vectors[] = {&transform.center, &transform.scale, &transform.offset};
    for (unsigned i = 0; i < 3; ++i) {
        const sulfur_x3d_field *field = sulfur_x3d_find_field(document, node->id, fields[i]);
        if (field != NULL) {
            *vectors[i] = (sulfur_vec2f){(float)field->value.numbers[0], (float)field->value.numbers[1]};
        }
    }
    const sulfur_x3d_field *rotation = sulfur_x3d_find_field(document, node->id, "rotation");
    const double radians = rotation != NULL ? rotation->value.numbers[0] * conversion->angle_unit : 0.0;
    if (!isfinite(radians) || fabs(radians) > FLT_MAX) {
        return x3d_internal_invalid_field(conversion, node, "rotation", "Texture rotation must be finite in radians");
    }
    transform.rotation = (float)radians;
    if (!sulfur_texture_transform_valid(transform)) {
        return x3d_internal_invalid_field(conversion, node, NULL, "Texture transform must have finite components");
    }
    const sulfur_mat3f matrix = sulfur_texture_transform_matrix(transform);
    if (!isfinite(matrix.m[2]) || !isfinite(matrix.m[5])) {
        return x3d_internal_invalid_field(conversion, node, NULL, "Combined texture transform exceeds the supported range");
    }
    binding->uv_transform = transform;
    binding->published.texture_transform = node->id;
    return SULFUR_STATUS_SUCCESS;
}

sulfur_status x3d_internal_resolve_appearance(struct conversion *conversion, const sulfur_x3d_node *appearance,
    sulfur_x3d_binding *target)
{
    if (appearance == NULL) {
        target->coverage.alpha_cutoff = .5f;
        return resolve_material(conversion, NULL, &target->material, &target->back_material);
    }
    struct x3d_binding *resource = &conversion->model->bindings[appearance->id];
    sulfur_x3d_binding *binding = &resource->published;
    if (binding->appearance == UINT32_MAX) {
        const sulfur_x3d_document *document = conversion->document;
        const sulfur_x3d_node *front = NULL, *back = NULL, *texture = NULL, *transform = NULL, *line = NULL, *acoustic = NULL;
        x3d_internal_inspect_fields(conversion, appearance, "alphaMode alphaCutoff");
        sulfur_status status = appearance_coverage(conversion, appearance, &binding->coverage);
        if (status != SULFUR_STATUS_SUCCESS) return status;
        for (const sulfur_x3d_node *child = sulfur_x3d_get_node(document, appearance->first_child);
             child != NULL; child = sulfur_x3d_get_node(document, child->next_sibling)) {
            if (x3d_internal_metadata_node(child)) continue;
            if (strcmp(child->type,"AcousticProperties") == 0) {
                const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion,child,"acousticProperties",true);
                if (resolved != NULL && acoustic != NULL)
                    return x3d_internal_invalid_field(conversion,child,"containerField","Appearance has more than one AcousticProperties node");
                if (resolved != NULL) acoustic = resolved;
                continue;
            }
            if (strcmp(child->type,"LineProperties") == 0) {
                const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion,child,"lineProperties",true);
                if (resolved != NULL && line != NULL)
                    return x3d_internal_invalid_field(conversion,child,"containerField","Appearance has more than one LineProperties node");
                if (resolved != NULL) line = resolved;
                continue;
            }
            if (supported_texture(child)) {
                const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, "texture", true);
                if (resolved != NULL && texture != NULL) {
                    return x3d_internal_invalid_field(conversion, child, "containerField", "Appearance has more than one texture");
                }
                if (resolved != NULL) texture = resolved;
                continue;
            }
            if (strcmp(child->type, "TextureTransform") == 0) {
                const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, "textureTransform", true);
                if (resolved != NULL && transform != NULL) {
                    return x3d_internal_invalid_field(conversion, child, "containerField", "Appearance has more than one texture transform");
                }
                if (resolved != NULL) transform = resolved;
                continue;
            }
            if (material_type(child) == X3D_UNKNOWN) {
                x3d_internal_unsupported(conversion, child, NULL, "Unsupported Appearance child");
                continue;
            }
            const bool is_back = child->container_field != NULL && strcmp(child->container_field, "backMaterial") == 0;
            const char *field = is_back ? "backMaterial" : "material";
            if (is_back && !x3d_internal_version_four(conversion)) {
                return x3d_internal_invalid_field(conversion, child, "containerField", "Appearance.backMaterial requires X3D 4.0");
            }
            const sulfur_x3d_node *resolved = x3d_internal_resolved_node(conversion, child, field, true);
            if (resolved == NULL) continue;
            const sulfur_x3d_node **slot = is_back ? &back : &front;
            if (*slot != NULL) {
                return x3d_internal_invalid_field(conversion, child, "containerField", "Appearance field has more than one material");
            }
            *slot = resolved;
        }
        if (acoustic != NULL) {
            status = x3d_internal_resolve_acoustic_properties(conversion,acoustic,resource);
            if (status != SULFUR_STATUS_SUCCESS) return status;
        }
        if (line != NULL) {
            x3d_internal_inspect_fields(conversion,line,"applied linetype linewidthScaleFactor");
            x3d_internal_inspect_children(conversion,line);
            if (x3d_internal_document_boolean(conversion,line,"applied")) {
                const sulfur_x3d_field *pattern = sulfur_x3d_find_field(document,line->id,"linetype");
                if (pattern != NULL && pattern->value.integers[0] != 1)
                    x3d_internal_unsupported(conversion,line,"linetype","Line stipple is unavailable; using solid lines");
                resource->line_width = fmaxf(0,x3d_internal_document_number(conversion,line,"linewidthScaleFactor",0));
            }
        }
        if (back != NULL && (front == NULL || material_type(front) != material_type(back) ||
            material_type(front) == X3D_TWO_SIDED)) {
            return x3d_internal_invalid_field(conversion, appearance, "backMaterial", "Back material requires a front material of the same one-sided type");
        }
        status = resolve_material(conversion, front, &binding->material, &binding->back_material);
        if (status == SULFUR_STATUS_SUCCESS && back != NULL) {
            uint32_t unused;
            status = resolve_material(conversion, back, &binding->back_material, &unused);
            if (status == SULFUR_STATUS_SUCCESS && !matching_material_textures(
                &conversion->model->bindings[front->id], &conversion->model->bindings[back->id])) {
                return x3d_internal_invalid_field(conversion, appearance, "backMaterial", "Front and back textures and mappings must match");
            }
        }
        if (status != SULFUR_STATUS_SUCCESS) return status;
        if (transform != NULL) {
            status = resolve_texture_transform(conversion, transform);
            if (status != SULFUR_STATUS_SUCCESS) return status;
            binding->texture_transform = transform->id;
        }
        resource->source_material = front != NULL ? front->id : UINT32_MAX;
        if (texture != NULL) {
            binding->texture = texture->id;
            const enum element type = material_type(front);
            const char *primary = type == X3D_PHYSICAL ? "baseTexture" :
                type == X3D_UNLIT ? "emissiveTexture" : "diffuseTexture";
            const sulfur_x3d_material_texture *dedicated = front != NULL ?
                sulfur_x3d_get_material_texture(conversion->model, front->id, primary) : NULL;
            if (dedicated == NULL || dedicated->texture_node == UINT32_MAX) {
                status = x3d_internal_resolve_texture(conversion,texture,false);
                if (status != SULFUR_STATUS_SUCCESS) return status;
                const struct x3d_binding *source = &conversion->model->bindings[texture->id];
                sulfur_mesh_map map = source->texture;
                if (!x3d_internal_version_four(conversion)) {
                    map.options |= SULFUR_MESH_MAP_REPLACE_BY_COMPONENTS;
                    if (map.enabled) {
                        map.replaces_color = source->texture_components >= 3;
                        map.replaces_alpha = (source->texture_components % 2) == 0;
                    }
                }
                resource->texture = map;
                binding->image = map.image;
            }
        }
        binding->appearance = appearance->id;
    }
    target->material = binding->material;
    target->back_material = binding->back_material;
    target->appearance = binding->appearance;
    target->coverage = binding->coverage;
    target->texture = binding->texture;
    target->image = binding->image;
    target->texture_transform = binding->texture_transform;
    return SULFUR_STATUS_SUCCESS;
}

void x3d_internal_inspect_texture_mappings(struct conversion *conversion, const sulfur_x3d_binding *shape,
    const sulfur_mesh_asset *geometry)
{
    const sulfur_x3d *model = conversion->model;
    const uint32_t material_id = model->bindings[shape->appearance].source_material;
    if (material_id == UINT32_MAX) return;
    const struct x3d_binding *material = &model->bindings[material_id];
    if (material->texture_count == 0) return;
    const sulfur_x3d_document *document = conversion->document;
    const sulfur_x3d_field *transform_mapping = sulfur_x3d_find_field(document, shape->texture_transform, "mapping");
    for (uint32_t i = 0; i < material->texture_count; ++i) {
        const sulfur_x3d_material_texture *association = &material->textures[i];
        if (*association->mapping == '\0' || association->texture_node == UINT32_MAX) continue;
        sulfur_mesh_attribute_set coordinates;
        const bool coord_match = sulfur_mesh_asset_get_named_texcoords(geometry, association->mapping, &coordinates) ==
            SULFUR_STATUS_SUCCESS;
        const bool transform_match = transform_mapping != NULL &&
            strcmp(association->mapping, transform_mapping->value.strings[0]) == 0;
        if (coord_match && transform_match) continue;
        sulfur_x3d_scene_information *info = &conversion->model->info;
        if (info->mapping_fallback_count++ == 0) {
            char reason[160];
            snprintf(reason, sizeof(reason), "Mapping '%.*s' has no matching %s. Using the default selection.",
                70, association->mapping, coord_match ? "transform" : transform_match ? "coordinates" :
                    "coordinates or transform");
            x3d_internal_conversion_diagnostic(&info->first_mapping_fallback, SULFUR_X3D_DIAGNOSTIC_REFERENCE,
                sulfur_x3d_get_node(document, material_id), association->field, reason);
        }
    }
}

sulfur_status x3d_internal_update_route_material(sulfur_x3d_runtime *runtime,uint32_t index,
    const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    struct x3d_runtime_node *state = &runtime->nodes[index];
    const uint32_t material = node->binding->published.material;
    if (material == UINT32_MAX) return SULFUR_STATUS_SUCCESS;
    const sulfur_mesh_material *old = &state->material;
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    if (runtime->mapped_model != NULL && !state->material_initialized) {
        if (material >= runtime->model->asset->material_count) return SULFUR_STATUS_INVALID_ARGUMENT;
        old = &runtime->model->asset->materials[material];
    } else if (runtime->mapped_model == NULL && (node->scope == 0 || !state->material_initialized)) {
        status = sulfur_scene_instance_get_shared_material(runtime->instance,material,&old);
        if (status != SULFUR_STATUS_SUCCESS) return status;
    }
    sulfur_mesh_material changed = *old;
    sulfur_animation_appearance_property property;
    sulfur_vec4f sample = {(float)value[0], (float)value[1], (float)value[2], 0.f};
    if (strcmp(name,"diffuseColor") == 0 || strcmp(name,"baseColor") == 0) {
        property = SULFUR_ANIMATION_MATERIAL_COLOR;
    } else if (strcmp(name,"emissiveColor") == 0) {
        property = SULFUR_ANIMATION_MATERIAL_EMISSIVE_COLOR;
    } else if (strcmp(name,"specularColor") == 0) {
        property = SULFUR_ANIMATION_MATERIAL_SPECULAR_COLOR;
    } else {
        if (!(value[0] >= 0 && value[0] <= 1)) return SULFUR_STATUS_INVALID_ARGUMENT;
        if (strcmp(name,"transparency") == 0) {
            property = SULFUR_ANIMATION_MATERIAL_OPACITY;
            sample.x = (float)(1 - value[0]);
        } else if (strcmp(name,"metallic") == 0) {
            property = SULFUR_ANIMATION_MATERIAL_METALLIC;
        } else if (strcmp(name,"roughness") == 0) {
            property = SULFUR_ANIMATION_MATERIAL_ROUGHNESS;
        } else if (strcmp(name,"ambientIntensity") == 0) {
            property = SULFUR_ANIMATION_MATERIAL_AMBIENT_INTENSITY;
        } else {
            property = SULFUR_ANIMATION_MATERIAL_NORMALIZED_SHININESS;
        }
    }
    status = sulfur_animation_apply_material_value(&changed, property, sample);
    if (status != SULFUR_STATUS_SUCCESS) return status;
    if (runtime->mapped_model == NULL && node->scope == 0) {
        return sulfur_scene_instance_set_shared_material(runtime->instance,material,&changed);
    }
    status = sulfur_scene_instance_set_definitions_material(runtime->instance, node->targets, node->target_count, &changed);
    if (status == SULFUR_STATUS_SUCCESS) {
        state->material = changed;
        state->material_initialized = true;
    }
    return status;
}

sulfur_status x3d_internal_update_route_texture(sulfur_x3d_runtime *runtime,uint32_t index,const char *name,const double *value)
{
    const struct x3d_route_node *node = &runtime->model->route_nodes[index];
    sulfur_texture_transform changed = runtime->nodes[index].texture;
    const sulfur_vec2f vector = {(float)value[0],(float)value[1]};
    if (strcmp(name,"center") == 0) changed.center = vector;
    else if (strcmp(name,"scale") == 0) changed.scale = vector;
    else if (strcmp(name,"translation") == 0) changed.offset = vector;
    else changed.rotation = (float)(value[0]*node->angle_unit);
    const sulfur_mat3f matrix = sulfur_texture_transform_matrix(changed);
    if (!sulfur_texture_transform_valid(changed) || !isfinite(matrix.m[2]) || !isfinite(matrix.m[5])) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    sulfur_status status = SULFUR_STATUS_SUCCESS;
    for (uint32_t i = 0; i < node->target_count && status == SULFUR_STATUS_SUCCESS; ++i) {
        status = sulfur_scene_instance_set_definition_texture_transform(runtime->instance,node->targets[i],&changed);
    }
    if (status == SULFUR_STATUS_SUCCESS) runtime->nodes[index].texture = changed;
    return status;
}

const sulfur_x3d_material_texture *sulfur_x3d_get_material_texture(
    const sulfur_x3d *model, uint32_t material_node, const char *field)
{
    if (model == NULL || material_node >= model->binding_count || field == NULL) return NULL;
    const uint32_t canonical = model->bindings[material_node].published.source_node;
    const struct x3d_binding *binding = &model->bindings[canonical];
    for (uint32_t i = 0; i < binding->texture_count; ++i) {
        if (strcmp(binding->textures[i].field, field) == 0) return &binding->textures[i];
    }
    return NULL;
}
