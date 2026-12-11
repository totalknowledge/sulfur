#include <sulfur/appearance.h>
#include <sulfur/math/transform.h>

#include <math.h>

bool sulfur_appearance_color_valid(sulfur_vec3f color)
{
    return isfinite(color.x) && isfinite(color.y) && isfinite(color.z) &&
        color.x >= 0.f && color.y >= 0.f && color.z >= 0.f;
}

bool sulfur_light_color_valid(sulfur_vec3f color, sulfur_color_encoding encoding)
{
    return sulfur_appearance_color_valid(color) &&
        (encoding == SULFUR_COLOR_LINEAR ||
            (encoding == SULFUR_COLOR_SRGB && color.x <= 1.f && color.y <= 1.f && color.z <= 1.f));
}

sulfur_pbr_optics sulfur_pbr_optics_default(void)
{
    return (sulfur_pbr_optics){
        .attenuation_color = {1.f, 1.f, 1.f},
        .iridescence_ior = 1.3f,
        .iridescence_thickness_min_nm = 100.f,
        .iridescence_thickness_max_nm = 400.f,
    };
}

bool sulfur_pbr_layers_valid(const sulfur_pbr_layers *layers)
{
    if (layers == NULL) {
        return false;
    }
    const sulfur_pbr_optics *optics = &layers->optics;
    return optics->transmission >= 0.f && optics->transmission <= 1.f &&
        isfinite(optics->ior) && (optics->ior == 0.f || optics->ior >= 1.f) &&
        isfinite(optics->thickness) && optics->thickness >= 0.f &&
        optics->attenuation_distance >= 0.f &&
        sulfur_light_color_valid(optics->attenuation_color, SULFUR_COLOR_SRGB) &&
        optics->iridescence >= 0.f && optics->iridescence <= 1.f &&
        isfinite(optics->iridescence_ior) && (optics->iridescence_ior == 0.f || optics->iridescence_ior >= 1.f) &&
        isfinite(optics->iridescence_thickness_min_nm) && optics->iridescence_thickness_min_nm >= 0.f &&
        isfinite(optics->iridescence_thickness_max_nm) && optics->iridescence_thickness_max_nm >= 0.f &&
        isfinite(optics->dispersion) && optics->dispersion >= 0.f &&
        optics->diffuse_transmission >= 0.f && optics->diffuse_transmission <= 1.f &&
        sulfur_light_color_valid(optics->diffuse_transmission_color, SULFUR_COLOR_SRGB) &&
        optics->scatter_strength >= 0.f && optics->scatter_strength <= 1.f &&
        sulfur_light_color_valid(optics->scatter_color, SULFUR_COLOR_SRGB) &&
        isfinite(optics->scatter_anisotropy) && optics->scatter_anisotropy >= -1.f &&
        optics->scatter_anisotropy <= 1.f &&
        (!layers->specular_enabled ||
        (sulfur_appearance_color_valid(layers->specular_color) &&
         layers->specular_strength >= 0.f && layers->specular_strength <= 1.f)) &&
        layers->clearcoat >= 0.f && layers->clearcoat <= 1.f &&
        layers->clearcoat_roughness >= 0.f && layers->clearcoat_roughness <= 1.f &&
        isfinite(layers->clearcoat_normal_strength) &&
        sulfur_light_color_valid(layers->sheen_color, SULFUR_COLOR_SRGB) &&
        layers->sheen_roughness >= 0.f && layers->sheen_roughness <= 1.f &&
        layers->anisotropy >= 0.f && layers->anisotropy <= 1.f &&
        isfinite(layers->anisotropy_rotation);
}

bool sulfur_pbr_layer_map_uses_data(sulfur_pbr_layer_map map)
{
    return map == SULFUR_PBR_CLEARCOAT || map == SULFUR_PBR_CLEARCOAT_ROUGHNESS ||
        map == SULFUR_PBR_CLEARCOAT_NORMAL || map == SULFUR_PBR_ANISOTROPY ||
        map == SULFUR_PBR_TRANSMISSION || map == SULFUR_PBR_THICKNESS ||
        map == SULFUR_PBR_IRIDESCENCE || map == SULFUR_PBR_IRIDESCENCE_THICKNESS ||
        map == SULFUR_PBR_DIFFUSE_TRANSMISSION;
}

bool sulfur_texture_sampler_valid(sulfur_texture_sampler sampler)
{
    return (unsigned)sampler.wrap_u <= SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT &&
        (unsigned)sampler.wrap_v <= SULFUR_TEXTURE_WRAP_MIRRORED_REPEAT &&
        (unsigned)sampler.magnification <= SULFUR_TEXTURE_FILTER_LINEAR &&
        (unsigned)sampler.minification <= SULFUR_TEXTURE_FILTER_LINEAR &&
        (unsigned)sampler.mipmap <= SULFUR_TEXTURE_FILTER_LINEAR &&
        (!sampler.lod_limits || (isfinite(sampler.min_lod) && isfinite(sampler.max_lod) &&
            sampler.min_lod >= 0.f && sampler.max_lod >= sampler.min_lod));
}

bool sulfur_texture_transform_valid(sulfur_texture_transform transform)
{
    return isfinite(transform.scale.x) && isfinite(transform.scale.y) &&
        isfinite(transform.offset.x) && isfinite(transform.offset.y) &&
        isfinite(transform.center.x) && isfinite(transform.center.y) && isfinite(transform.rotation);
}

sulfur_mat3f sulfur_texture_transform_matrix(sulfur_texture_transform transform)
{
    const sulfur_mat4f rotation = sulfur_transform_rotate_z_f32(transform.rotation);
    sulfur_mat3f result = {{rotation.m[0]*transform.scale.x,rotation.m[1]*transform.scale.y,0,
        rotation.m[4]*transform.scale.x,rotation.m[5]*transform.scale.y,0, 0,0,1}};
    result.m[2] = transform.offset.x + transform.center.x -
        (result.m[0]*transform.center.x + result.m[1]*transform.center.y);
    result.m[5] = transform.offset.y + transform.center.y -
        (result.m[3]*transform.center.x + result.m[4]*transform.center.y);
    return result;
}

static bool level_valid(float x)
{
    return x >= 0.f && x <= 1e30f;
}

static bool color_valid(sulfur_vec3f color)
{
    return level_valid(color.x) && level_valid(color.y) && level_valid(color.z);
}

sulfur_environment_settings sulfur_environment_default_settings(void)
{
    return (sulfur_environment_settings){
        .orientation = {{1,0,0, 0,1,0, 0,0,1}},
        .color = {1,1,1}, .intensity = 1.f, .diffuse_intensity = 1.f,
        .specular_intensity = 1.f, .background_intensity = 1.f,
    };
}

sulfur_post_process sulfur_post_process_default(void)
{
    return (sulfur_post_process){
        .ambient_occlusion = {.radius = .5f, .intensity = 1.f, .bias = .02f, .samples = 16U,
            .depth_aware_filter = true},
        .bloom = {.threshold = 1.f, .knee = .5f, .intensity = .6f, .spread = 3.f, .passes = 2U},
        .color = {.brightness = 1.f, .contrast = 1.f, .saturation = 1.f, .tint = {1,1,1}, .lut_strength = 1.f},
    };
}

sulfur_status sulfur_post_process_validate(const sulfur_post_process *post)
{
    if (post == NULL) return SULFUR_STATUS_INVALID_ARGUMENT;
    const sulfur_ambient_occlusion *ao = &post->ambient_occlusion;
    const sulfur_bloom *bloom = &post->bloom;
    const sulfur_color_adjustment *color = &post->color;
    if (!(ao->radius > 0.f && ao->radius <= 1e6f) || !(ao->intensity >= 0.f && ao->intensity <= 8.f) ||
        !(ao->bias >= 0.f && ao->bias <= 1e6f) || ao->samples < 4U || ao->samples > 32U ||
        !(bloom->threshold >= 0.f && bloom->threshold <= 1e6f) || !(bloom->knee >= 0.f && bloom->knee <= 1e6f) ||
        !(bloom->intensity >= 0.f && bloom->intensity <= 64.f) ||
        !(bloom->spread >= .5f && bloom->spread <= 6.f) || bloom->passes < 1U || bloom->passes > 4U ||
        !(color->brightness >= 0.f && color->brightness <= 16.f) ||
        !(color->contrast >= 0.f && color->contrast <= 16.f) ||
        !(color->saturation >= 0.f && color->saturation <= 16.f) || !color_valid(color->tint) ||
        color->tint.x > 16.f || color->tint.y > 16.f || color->tint.z > 16.f ||
        !(color->lut_strength >= 0.f && color->lut_strength <= 1.f)) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_post_process_active(const sulfur_post_process *post)
{
    return post != NULL && (post->ambient_occlusion.enabled || post->bloom.enabled || post->color.enabled);
}

bool sulfur_environment_settings_valid(const sulfur_environment_settings *settings)
{
    if (settings == NULL) return false;
    if (!color_valid(settings->color) || !level_valid(settings->intensity) ||
        !level_valid(settings->diffuse_intensity) || !level_valid(settings->specular_intensity) ||
        !level_valid(settings->background_intensity) ||
        settings->background_map < SULFUR_ENVIRONMENT_BACKGROUND_RADIANCE ||
        settings->background_map > SULFUR_ENVIRONMENT_BACKGROUND_SPECULAR ||
        !(settings->background_transparency >= 0.f && settings->background_transparency <= 1.f) ||
        !(settings->background_roughness >= 0.f && settings->background_roughness <= 1.f)) return false;
    const float *m = settings->orientation.m;
    const sulfur_vec3f rows[] = {{m[0],m[1],m[2]}, {m[3],m[4],m[5]}, {m[6],m[7],m[8]}};
    for (size_t i = 0U; i < 3U; ++i) {
        for (size_t j = 0U; j <= i; ++j) {
            if (!(fabsf(sulfur_vec3f_dot(rows[i], rows[j]) - (i == j ? 1.f : 0.f)) <= 1e-4f)) return false;
        }
    }
    return sulfur_vec3f_dot(rows[0], sulfur_vec3f_cross(rows[1], rows[2])) > 0.f;
}

sulfur_environment_quality sulfur_environment_resolve_quality(const sulfur_environment_quality *quality)
{
    sulfur_environment_quality result = quality != NULL ? *quality : (sulfur_environment_quality){0};
    if (result.face_size == 0U) result.face_size = 128U;
    if (result.diffuse_size == 0U) result.diffuse_size = 16U;
    if (result.diffuse_samples == 0U) result.diffuse_samples = 128U;
    if (result.specular_samples == 0U) result.specular_samples = 128U;
    if (result.max_sample_evaluations == 0U) result.max_sample_evaluations = UINT64_C(100000000);
    return result;
}

static bool power_of_two(uint32_t x)
{
    return (x & (x - 1U)) == 0U;
}

sulfur_status sulfur_environment_validate_quality(sulfur_environment_quality quality)
{
    if (quality.face_size > 2048U || quality.diffuse_size > quality.face_size ||
        !power_of_two(quality.face_size) || !power_of_two(quality.diffuse_size) ||
        quality.diffuse_samples > 4096U || quality.specular_samples > 4096U) return SULFUR_STATUS_INVALID_RANGE;
    uint64_t radiance_texels = 0U;
    for (uint32_t size = quality.face_size; size != 0U; size /= 2U) radiance_texels += 6ULL * size * size;
    const uint64_t base_texels = 6ULL * quality.face_size * quality.face_size;
    const uint64_t diffuse_texels = 6ULL * quality.diffuse_size * quality.diffuse_size;
    const uint64_t work = diffuse_texels * quality.diffuse_samples +
        (radiance_texels - base_texels) * quality.specular_samples;
    if (work > quality.max_sample_evaluations) return SULFUR_STATUS_INVALID_RANGE;
    if (quality.max_gpu_bytes != 0U && (2U * radiance_texels + diffuse_texels) * 16U > quality.max_gpu_bytes) {
        return SULFUR_STATUS_INVALID_RANGE;
    }
    return SULFUR_STATUS_SUCCESS;
}

bool sulfur_fog_valid(const sulfur_fog *fog)
{
    return fog != NULL && color_valid(fog->color) && level_valid(fog->visibility_range) &&
        (fog->mode == SULFUR_FOG_LINEAR || fog->mode == SULFUR_FOG_EXPONENTIAL);
}

float sulfur_fog_transmission(const sulfur_fog *fog, float distance)
{
    if (!sulfur_fog_valid(fog) || !fog->enabled || fog->visibility_range == 0 || distance <= 0) return 1;
    if (!(distance < fog->visibility_range)) return 0;
    const float remaining = fog->visibility_range - distance;
    return fog->mode == SULFUR_FOG_LINEAR ? remaining/fog->visibility_range : expf(-distance/remaining);
}

sulfur_status sulfur_environment_backdrop_quality_validate(sulfur_environment_quality quality)
{
    const uint64_t bytes = (uint64_t)quality.face_size * quality.face_size * 6U * 16U;
    return quality.face_size != 0 && quality.face_size <= 2048 &&
        (quality.max_gpu_bytes == 0 || bytes <= quality.max_gpu_bytes) ?
        SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

static bool valid_stops(const sulfur_environment_color_stop *stops, uint32_t count, float maximum)
{
    if (count > 1024 || (count != 0 && (stops == NULL || stops[0].angle != 0))) return false;
    for (uint32_t i = 0; i < count; ++i) {
        if (!color_valid(stops[i].color) || !isfinite(stops[i].angle) || stops[i].angle > maximum ||
            (i != 0 && stops[i].angle < stops[i-1].angle)) return false;
    }
    return true;
}

sulfur_status sulfur_environment_source_validate(const sulfur_environment_source *source)
{
    if (source == NULL || source->type < SULFUR_ENVIRONMENT_UNIFORM || source->type > SULFUR_ENVIRONMENT_BACKDROP) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->type == SULFUR_ENVIRONMENT_BACKDROP) {
        const sulfur_environment_backdrop *backdrop = source->backdrop;
        return backdrop != NULL && source->pixels == NULL && source->image == NULL &&
            backdrop->transparency >= 0 && backdrop->transparency <= 1 &&
            valid_stops(backdrop->sky,backdrop->sky_count,3.14159265358979323846f) &&
            valid_stops(backdrop->ground,backdrop->ground_count,1.57079632679489661923f) ?
            SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->type == SULFUR_ENVIRONMENT_PREPARED || source->type <= SULFUR_ENVIRONMENT_PROCEDURAL) {
        if (source->pixels != NULL || source->image != NULL || !color_valid(source->color)) {
            return SULFUR_STATUS_INVALID_ARGUMENT;
        }
        if (source->type == SULFUR_ENVIRONMENT_PROCEDURAL) {
            sulfur_vec3f direction;
            if (!color_valid(source->ground) || !color_valid(source->sun_color) || !level_valid(source->sun_exponent) ||
                (source->sun_exponent > 0.f &&
                    sulfur_vec3f_normalize(source->sun_direction, &direction) != SULFUR_STATUS_SUCCESS)) {
                return SULFUR_STATUS_INVALID_ARGUMENT;
            }
        }
        return SULFUR_STATUS_SUCCESS;
    }
    if (source->image != NULL) {
        return source->pixels == NULL &&
            (source->type == SULFUR_ENVIRONMENT_PANORAMA || source->type == SULFUR_ENVIRONMENT_SPHERE ||
                source->type == SULFUR_ENVIRONMENT_CUBEMAP) ?
            SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (source->pixels == NULL || source->encoding < SULFUR_ENVIRONMENT_RGBA8_SRGB ||
        source->encoding > SULFUR_ENVIRONMENT_RGBA32F_LINEAR || source->width == 0U || source->height == 0U ||
        source->width > 32768U || source->height > 32768U ||
        (source->type == SULFUR_ENVIRONMENT_CUBEMAP && source->width != source->height)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const uint64_t bytes = (uint64_t)source->width * source->height *
        (source->type == SULFUR_ENVIRONMENT_CUBEMAP ? 6U : 1U) *
        (source->encoding == SULFUR_ENVIRONMENT_RGBA32F_LINEAR ? 16U : 4U);
    return bytes == source->byte_count && bytes <= UINT32_MAX ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_INVALID_RANGE;
}

sulfur_status sulfur_light_profile_validate(sulfur_light_type type, const sulfur_light_profile *profile)
{
    if (profile == NULL || type < SULFUR_LIGHT_AMBIENT || type > SULFUR_LIGHT_ENVIRONMENT ||
        profile->color_encoding < SULFUR_COLOR_SRGB || profile->color_encoding > SULFUR_COLOR_LINEAR ||
        profile->intensity_unit < SULFUR_LIGHT_INTENSITY_LEGACY || profile->intensity_unit > SULFUR_LIGHT_INTENSITY_LUMEN ||
        !isfinite(profile->ambient) || profile->ambient < 0.f ||
        profile->ambient_mode < SULFUR_LIGHT_AMBIENT_RELATIVE || profile->ambient_mode > SULFUR_LIGHT_AMBIENT_INDEPENDENT) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    const bool punctual = type == SULFUR_LIGHT_POINT || type == SULFUR_LIGHT_SPOT;
    if (punctual && (profile->attenuation < SULFUR_LIGHT_INVERSE_SQUARE ||
        profile->attenuation > SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE ||
        !isfinite(profile->distance_scale) || profile->distance_scale < 0.f ||
        (profile->attenuation == SULFUR_LIGHT_POLYNOMIAL && !sulfur_appearance_color_valid(profile->coefficients)))) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (type == SULFUR_LIGHT_SPOT && (profile->falloff < SULFUR_SPOT_SMOOTH_COSINE ||
        profile->falloff > SULFUR_SPOT_SQUARED_COSINE)) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (profile->physical_material_unit != SULFUR_LIGHT_INTENSITY_LEGACY &&
        (profile->intensity_unit != SULFUR_LIGHT_INTENSITY_LEGACY ||
         !((profile->physical_material_unit == SULFUR_LIGHT_INTENSITY_CANDELA &&
            punctual && profile->attenuation == SULFUR_LIGHT_POLYNOMIAL) ||
           (profile->physical_material_unit == SULFUR_LIGHT_INTENSITY_LUX && type == SULFUR_LIGHT_DIRECTIONAL)))) {
        return SULFUR_STATUS_UNSUPPORTED;
    }
    switch (profile->intensity_unit) {
    case SULFUR_LIGHT_INTENSITY_LEGACY: return SULFUR_STATUS_SUCCESS;
    case SULFUR_LIGHT_INTENSITY_RADIANCE:
        return type == SULFUR_LIGHT_AREA ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
    case SULFUR_LIGHT_INTENSITY_RADIANT:
    case SULFUR_LIGHT_INTENSITY_CANDELA:
        return punctual && (profile->attenuation == SULFUR_LIGHT_INVERSE_SQUARE ||
            profile->attenuation == SULFUR_LIGHT_SMOOTH_INVERSE_SQUARE) ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
    case SULFUR_LIGHT_INTENSITY_IRRADIANCE:
    case SULFUR_LIGHT_INTENSITY_LUX:
        return type == SULFUR_LIGHT_DIRECTIONAL ? SULFUR_STATUS_SUCCESS : SULFUR_STATUS_UNSUPPORTED;
    default: return SULFUR_STATUS_UNSUPPORTED;
    }
}

sulfur_status sulfur_light_shadow_validate(const sulfur_light_shadow *shadow)
{
    if (shadow == NULL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    if (!shadow->requested) {
        return SULFUR_STATUS_SUCCESS;
    }
    if (!isfinite(shadow->intensity) || shadow->intensity < 0.f || shadow->intensity > 1.f ||
        !isfinite(shadow->depth_bias) || shadow->depth_bias < 0.f ||
        !isfinite(shadow->normal_bias) || shadow->normal_bias < 0.f ||
        !isfinite(shadow->distance) || shadow->distance < 0.f ||
        !isfinite(shadow->near_plane) || shadow->near_plane < 0.f ||
        !isfinite(shadow->far_plane) || shadow->far_plane < 0.f ||
        (shadow->far_plane != 0.f && shadow->far_plane <= shadow->near_plane) ||
        shadow->filter_radius > 8U || shadow->filter < SULFUR_SHADOW_HARD || shadow->filter > SULFUR_SHADOW_PCF ||
        shadow->update < SULFUR_SHADOW_EVERY_FRAME || shadow->update > SULFUR_SHADOW_MANUAL) {
        return SULFUR_STATUS_INVALID_ARGUMENT;
    }
    return SULFUR_STATUS_SUCCESS;
}
