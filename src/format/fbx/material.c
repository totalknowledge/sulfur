#define _POSIX_C_SOURCE 200809L
#include "fbx_internal.h"
#include "../asset_io_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool fbx_relative_path(char *path)
{
    if (*path == '\0' || *path == '/' || *path == '\\') {
        return false;
    }
    for (char *p = path; *p != '\0'; ++p) {
        if (*p == ':' || (unsigned char)*p < 32U) {
            return false;
        }
        if (*p == '\\') {
            *p = '/';
        }
    }
    char *write = path;
    for (const char *p = path; *p != '\0';) {
        const char *slash = strchr(p, '/');
        const size_t len = slash != NULL ? (size_t)(slash - p) : strlen(p);
        if (len == 2U && p[0] == '.' && p[1] == '.') {
            return false;
        }
        if (len != 0U && !(len == 1U && p[0] == '.')) {
            if (write != path) {
                *write++ = '/';
            }
            memmove(write, p, len);
            write += len;
        }
        p += len + (slash != NULL);
    }
    *write = '\0';
    return write != path;
}

static uint32_t fbx_texture_image(fbx_import *import, uint32_t file_id)
{
    const ufbx_texture_file *file = &import->source->texture_files.data[file_id];
    sulfur_asset_resource resource = {0};
    const ufbx_string source = file->relative_filename.length != 0U ? file->relative_filename : file->filename;
    char *path = fbx_string(import, source);
    if (path == NULL) {
        return UINT32_MAX;
    }
    bool embedded = file->content.size != 0U;
    if (embedded) {
        if (file->content.size > import->config.max_embedded_bytes - import->embedded) {
            fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "embedded texture byte limit exceeded");
            return UINT32_MAX;
        }
        import->embedded += file->content.size;
        resource.data = file->content.data;
        resource.size = file->content.size;
    } else {
        if (!fbx_relative_path(path) || (import->root < 0 && import->config.resolve == NULL)) {
            fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "external texture requires a safe relative path and asset root or resolver");
            return UINT32_MAX;
        }
        if (import->references >= import->config.max_external_resources || import->external >= import->config.max_external_bytes) {
            fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "external resource limit exceeded");
            return UINT32_MAX;
        }
        const char *prefix = import->resource_prefix;
        if (prefix != NULL && *prefix != '\0') {
            const size_t length = strlen(prefix);
            const size_t suffix = strlen(path);
            if (length > SIZE_MAX - suffix - 2U) {
                fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "resource path exceeds limits");
                return UINT32_MAX;
            }
            char *combined = fbx_alloc(import, length + suffix + 2U, 1U);
            if (combined == NULL) return UINT32_MAX;
            memcpy(combined, prefix, length);
            combined[length] = '/';
            memcpy(combined + length + 1U, path, suffix + 1U);
            if (!fbx_relative_path(combined)) {
                fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "resource path escapes the source directory");
                return UINT32_MAX;
            }
            path = combined;
        }
        ++import->references;
        const size_t limit = import->config.max_external_bytes - import->external;
        const sulfur_status status = import->config.resolve != NULL ?
            import->config.resolve(path, limit, import->config.resolve_user, &resource) :
            fbx_read(open_asset(import->root, path), limit, &resource);
        if (status != SULFUR_STATUS_SUCCESS || resource.size > limit || resource.size == 0U || resource.data == NULL) {
            if (resource.release != NULL) {
                resource.release(resource.data, resource.user);
            }
            if (resource.size > limit || status == SULFUR_STATUS_INVALID_RANGE || status == SULFUR_STATUS_ALLOCATION_FAILED) {
                fbx_fail(import, status == SULFUR_STATUS_ALLOCATION_FAILED ? status : SULFUR_STATUS_INVALID_RANGE,
                    SULFUR_FBX_DIAGNOSTIC_LIMIT, "external resource limit or allocation failure");
            } else {
                fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "cannot resolve an external texture");
            }
            return UINT32_MAX;
        }
        import->external += resource.size;
    }
    const size_t retained = import->config.max_retained_bytes - import->asset->bytes;
    const size_t decoded = import->config.max_decoded_bytes - import->decoded;
    const size_t remaining = retained < decoded ? retained : decoded;
    if (remaining < 4U || import->config.max_image_dimension == 0U) {
        if (resource.release != NULL) resource.release(resource.data, resource.user);
        fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "decoded texture limit exceeded");
        return UINT32_MAX;
    }
    const sulfur_image_limits limits = {.max_source_bytes = resource.size, .max_dimension = import->config.max_image_dimension,
        .max_decoded_bytes = remaining, .max_temporary_bytes = import->config.max_parser_bytes};
    sulfur_image *image = NULL;
    const double start = fbx_time();
    const sulfur_status status = sulfur_image_decode_memory_with_limits(resource.data, resource.size, &limits, &image);
    if (import->config.profile != NULL) {
        import->config.profile->texture_seconds += fbx_time() - start;
    }
    if (resource.release != NULL) {
        resource.release(resource.data, resource.user);
    }
    if (status != SULFUR_STATUS_SUCCESS) {
        if (status == SULFUR_STATUS_INVALID_RANGE || status == SULFUR_STATUS_ALLOCATION_FAILED) {
            fbx_fail(import, status, SULFUR_FBX_DIAGNOSTIC_LIMIT, "texture decode exceeded resource limits");
        } else {
            fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "texture is unsupported or could not be decoded");
        }
        return UINT32_MAX;
    }
    sulfur_image_info info;
    const uint8_t *pixels;
    sulfur_image_get_info(image, &info);
    if (sulfur_image_get_pixels(image, &pixels) != SULFUR_STATUS_SUCCESS) {
        sulfur_image_destroy(image);
        fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_RESOURCE, "material texture must use RGBA8");
        return UINT32_MAX;
    }
    bool transparent = false;
    for (size_t i = 3U; i < info.byte_count; i += 4U) {
        if (pixels[i] != 255U) {
            transparent = true;
            break;
        }
    }
    sulfur_fbx *asset = import->asset;
    const uint32_t index = asset->image_count++;
    asset->images[index] = (sulfur_mesh_image){path, image, transparent};
    import->decoded += info.byte_count;
    asset->bytes += info.byte_count;
    return index;
}

static sulfur_mesh_map fbx_map(fbx_import *import, ufbx_material_map source, const uint32_t *image_ids,
    sulfur_mesh_map_channel channel)
{
    sulfur_mesh_map map = {.image = UINT32_MAX, .scale = {1.f, 1.f}, .channel = channel};
    if (source.texture == NULL || !source.texture_enabled || image_ids == NULL) {
        return map;
    }
    const ufbx_texture *texture = source.texture;
    if (texture->type != UFBX_TEXTURE_FILE || !texture->has_file || texture->file_index >= import->source->texture_files.count) {
        fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED, "layered, procedural or unresolved material texture");
        return map;
    }
    const uint32_t image = image_ids[texture->file_index];
    if (image == UINT32_MAX) {
        return map;
    }
    const ufbx_matrix m = texture->uv_to_texture;
    if (texture->wrap_u != texture->wrap_v || (texture->has_uv_transform && (fabs(m.m01) > 1e-7 || fabs(m.m10) > 1e-7))) {
        fbx_warn(import, SULFUR_FBX_DIAGNOSTIC_UNSUPPORTED, "texture requires UV rotation or independent axis wrapping");
        return map;
    }
    map.image = image;
    map.path = import->asset->images[image].path;
    map.clamp = texture->wrap_u == UFBX_WRAP_CLAMP;
    map.flip_v = true;
    if (texture->has_uv_transform) {
        map.scale = (sulfur_vec2f){(float)m.m00, (float)m.m11};
        map.offset = (sulfur_vec2f){(float)m.m03, (float)m.m13};
    }
    if (!isfinite(map.scale.x) || !isfinite(map.scale.y) || !isfinite(map.offset.x) || !isfinite(map.offset.y)) {
        fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "nonfinite texture transformation");
    }
    return map;
}

static float fbx_factor(ufbx_material_map map, float fallback)
{
    return map.has_value ? (float)map.value_real : fallback;
}

static sulfur_vec3f fbx_color(ufbx_material_map map, float scale, float fallback)
{
    return sulfur_vec3f_scale(map.has_value ? fbx_vec3(map.value_vec3) : (sulfur_vec3f){fallback, fallback, fallback}, scale);
}

static float fbx_unit(float value)
{
    return fminf(1.f, fmaxf(0.f, value));
}

static void fbx_material(fbx_import *import, const ufbx_material *source, const uint32_t *ids, sulfur_mesh_material *out)
{
    const ufbx_material_fbx_maps fbx = source->fbx;
    const ufbx_material_pbr_maps pbr = source->pbr;
    const bool physically_based = source->features.pbr.enabled || pbr.metalness.texture != NULL || pbr.roughness.texture != NULL;
    const float emission = fbx_factor(physically_based ? pbr.emission_factor : fbx.emission_factor, 1.f);
    out->name = fbx_string(import, source->name);
    out->shading = source->features.unlit.enabled ? SULFUR_MESH_SHADING_UNLIT :
        physically_based ? SULFUR_MESH_SHADING_PBR :
        fbx.specular_color.has_value ? SULFUR_MESH_SHADING_SPECULAR : SULFUR_MESH_SHADING_DIFFUSE;
    out->ambient = fbx_color(fbx.ambient_color, fbx_factor(fbx.ambient_factor, 1.f), .2f);
    out->diffuse = physically_based ? fbx_color(pbr.base_color, fbx_factor(pbr.base_factor, 1.f), .8f) :
        fbx_color(fbx.diffuse_color, fbx_factor(fbx.diffuse_factor, 1.f), .8f);
    out->specular = fbx_color(fbx.specular_color, fbx_factor(fbx.specular_factor, 1.f), 0.f);
    out->emissive = physically_based ? fbx_color(pbr.emission_color, 1.f, 0.f) : fbx_color(fbx.emission_color, emission, 0.f);
    out->shininess = fbx_factor(fbx.specular_exponent, 20.f);
    out->opacity = fbx_factor(pbr.opacity, 1.f - fbx_factor(fbx.transparency_factor, 0.f));
    out->diffuse_map = fbx_map(import, physically_based ? pbr.base_color : fbx.diffuse_color, ids, SULFUR_MESH_MAP_LUMINANCE);
    out->opacity_map = fbx_map(import, pbr.opacity, ids, SULFUR_MESH_MAP_LUMINANCE);
    out->bump_map = fbx_map(import, fbx.bump, ids, SULFUR_MESH_MAP_LUMINANCE);
    out->pbr.metallic = fbx_factor(pbr.metalness, pbr.metalness.texture != NULL ? 1.f : 0.f);
    out->pbr.roughness = fbx_factor(pbr.roughness, pbr.roughness.texture != NULL ? 1.f : .5f);
    out->pbr.specular_reflectance = fbx_factor(pbr.specular_factor, .5f);
    out->pbr.emissive_intensity = emission;
    out->pbr.occlusion = fbx_factor(pbr.ambient_occlusion, 1.f);
    out->pbr.normal_strength = 1.f;
    out->pbr.alpha_cutoff = .5f;
    out->pbr.double_sided = source->features.double_sided.enabled;
    out->pbr.metallic_map = fbx_map(import, pbr.metalness, ids, SULFUR_MESH_MAP_RED);
    out->pbr.roughness_map = fbx_map(import, pbr.roughness, ids, SULFUR_MESH_MAP_RED);
    out->pbr.occlusion_map = fbx_map(import, pbr.ambient_occlusion, ids, SULFUR_MESH_MAP_RED);
    out->pbr.normal_map = fbx_map(import, pbr.normal_map, ids, SULFUR_MESH_MAP_LUMINANCE);
    out->pbr.emissive_map = fbx_map(import, pbr.emission_color, ids, SULFUR_MESH_MAP_LUMINANCE);
    if (!fbx_finite3(out->ambient) || !fbx_finite3(out->diffuse) || !fbx_finite3(out->specular) ||
        !fbx_finite3(out->emissive) || !isfinite(out->shininess) || !isfinite(out->opacity) ||
        !isfinite(out->pbr.metallic) || !isfinite(out->pbr.roughness) || !isfinite(out->pbr.occlusion) ||
        !isfinite(out->pbr.specular_reflectance) || !isfinite(out->pbr.emissive_intensity)) {
        fbx_fail(import, SULFUR_STATUS_INVALID_ARGUMENT, SULFUR_FBX_DIAGNOSTIC_GEOMETRY, "nonfinite material property");
        return;
    }
    out->opacity = fbx_unit(out->opacity);
    out->pbr.metallic = fbx_unit(out->pbr.metallic);
    out->pbr.roughness = fbx_unit(out->pbr.roughness);
    out->pbr.occlusion = fbx_unit(out->pbr.occlusion);
    out->pbr.specular_reflectance = fbx_unit(out->pbr.specular_reflectance);
    out->pbr.coverage = out->opacity < 1.f || out->opacity_map.image != UINT32_MAX ||
        (out->diffuse_map.image != UINT32_MAX && import->asset->images[out->diffuse_map.image].has_transparency) ?
        SULFUR_MESH_COVERAGE_BLENDED : SULFUR_MESH_COVERAGE_OPAQUE;
}

sulfur_status fbx_convert_materials(fbx_import *import, const sulfur_mesh_material **out, const sulfur_mesh_image **images)
{
    const size_t count = import->source->materials.count;
    const size_t files = import->config.load_textures ? import->source->texture_files.count : 0U;
    if (files > import->config.max_textures) {
        return fbx_fail(import, SULFUR_STATUS_INVALID_RANGE, SULFUR_FBX_DIAGNOSTIC_LIMIT, "texture file count limit exceeded");
    }
    sulfur_mesh_material *materials = fbx_alloc(import, count, sizeof(*materials));
    uint32_t *ids = fbx_alloc(import, files, sizeof(*ids));
    import->asset->images = fbx_alloc(import, files, sizeof(*import->asset->images));
    for (uint32_t i = 0; i < files && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        ids[i] = fbx_texture_image(import, i);
    }
    for (size_t i = 0; i < count && import->status == SULFUR_STATUS_SUCCESS; ++i) {
        fbx_material(import, import->source->materials.data[i], ids, &materials[i]);
    }
    *out = materials;
    *images = import->asset->images;
    return import->status;
}
