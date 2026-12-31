#version 450
#extension GL_GOOGLE_include_directive : require

#if defined(SULFUR_OPTICAL_DEPTH)
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D depth_image;
layout(std430, set = 0, binding = 1) buffer OpticalDepths {
    uvec2 extent;
    uvec2 optical_depths[];
};
layout(push_constant) uniform OpticalDepthPass {
    uint width;
    uint height;
    uint chunk;
} order;

void main()
{
    uvec2 pixel = gl_GlobalInvocationID.xy;
    if (pixel.x >= order.width || pixel.y >= order.height) return;
    vec4 packed = texelFetch(depth_image, ivec2(pixel), 0);
    uint index = pixel.y * order.width + pixel.x;
    uint depth = 0xffffffffu;
    if (packed.a != 0.0) {
        uvec3 bits = uvec3(packed.xyz);
        depth = bits.x | (bits.y << 11u) | (bits.z << 22u);
    }
    if (order.chunk == 0u) {
        optical_depths[index].x = depth;
    } else if (order.chunk == 1u) {
        optical_depths[index].y = depth;
    } else if (order.chunk == 2u) {
        optical_depths[index].y |= depth;
    } else {
        optical_depths[index].x = optical_depths[index].y | depth;
    }
    if (all(equal(pixel, uvec2(0u)))) extent = uvec2(order.width, order.height);
}
#elif defined(SULFUR_PACK_MATERIAL_MAP)
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D source_map;
layout(std430, set = 0, binding = 1) writeonly buffer PackedMaterial {
    vec4 texels[];
};
layout(push_constant) uniform MapPacking {
    uint offset;
    uint width;
    uint height;
    uint level;
} packing;

void main()
{
    uvec2 pixel = gl_GlobalInvocationID.xy;
    if (pixel.x < packing.width && pixel.y < packing.height) {
        texels[packing.offset + pixel.y * packing.width + pixel.x] =
            texelFetch(source_map, ivec2(pixel), int(packing.level));
    }
}
#else

vec3 sulfur_srgb_to_linear(vec3 c)
{
    c = clamp(c, vec3(0.0), vec3(1.0));
    vec3 low = c / 12.92;
    vec3 high = pow((c + vec3(0.055)) / 1.055, vec3(2.4));
    return mix(low, high, step(vec3(0.04045), c));
}

vec3 sulfur_linear_to_srgb(vec3 c)
{
    c = clamp(c, vec3(0.0), vec3(1.0));
    vec3 low = c * 12.92;
    vec3 high = 1.055 * pow(c, vec3(1.0 / 2.4)) - vec3(0.055);
    return mix(low, high, step(vec3(0.0031308), c));
}

#if defined(SULFUR_LIGHTING) || defined(SULFUR_COMPOSITE) || defined(SULFUR_IBL)
vec3 sulfur_tone_map(vec3 color, float exposure_ev, uint mode)
{
    vec3 x = min(max(color, vec3(0.0)) * exp2(exposure_ev), vec3(1e18));
    if (mode == 1u) {
        return x / (1.0 + x);
    }
    if (mode == 2u) {
        return clamp((x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14), 0.0, 1.0);
    }
    return x;
}
#endif

#if defined(SULFUR_MATERIAL)
#ifdef SULFUR_BASIC_MATERIAL
const bool advanced = false;
#else
const bool advanced = true;
#endif
layout(location = 0) in vec4 surface_color;
layout(location = 1) in vec2 surface_uv;
#if defined(SULFUR_OPTICAL_COMPACT)
#define MATERIAL_UV_COUNT 13
#elif defined(SULFUR_OPTICAL_MAPS)
#define MATERIAL_UV_COUNT 21
#elif defined(SULFUR_PBR_LAYER_MAPS)
#define MATERIAL_UV_COUNT 17
#else
#define MATERIAL_UV_COUNT 9
#endif
#ifdef SULFUR_PACKED_MAPS
#define MATERIAL_UV_LOCATIONS 8
#else
#define MATERIAL_UV_LOCATIONS ((MATERIAL_UV_COUNT + 1) / 2)
#endif
#define MATERIAL_TANGENT_LOCATION (5 + MATERIAL_UV_LOCATIONS)
layout(location = 5) in vec4 binding_uv[MATERIAL_UV_LOCATIONS];
#ifndef SULFUR_SHADOW
layout(location = 0) out vec4 output_color;
layout(location = 2) in vec3 world_position;
layout(location = 4) in vec3 fog_and_transform;
#endif
layout(std430, set = 0, binding = 0) readonly buffer MaterialData {
    vec4 material[];
};
layout(set = 0, binding = 1) uniform sampler2D diffuse_map;
layout(set = 0, binding = 2) uniform sampler2D emissive_map;
#ifndef SULFUR_OPTICAL_MINIMAL
layout(set = 0, binding = 5) uniform sampler2D opacity_map;
#endif
#ifdef SULFUR_MATERIAL_TRADITIONAL
layout(location = 3) in vec3 world_normal;
layout(location = MATERIAL_TANGENT_LOCATION) in vec4 world_tangent;
#ifdef SULFUR_LIGHTING
layout(set = 0, binding = 3) uniform sampler2D transmission_background;
#else
layout(set = 0, binding = 3) uniform sampler2D specular_map;
#endif
layout(set = 0, binding = 9) uniform sampler2D normal_map;
layout(set = 0, binding = 10) uniform sampler2D shadow_atlas;
#endif
#ifdef SULFUR_LIGHTING
layout(set = 0, binding = 6) uniform sampler2D metallic_map;
layout(set = 0, binding = 7) uniform sampler2D roughness_map;
#ifndef SULFUR_OPTICAL_MINIMAL
layout(set = 0, binding = 8) uniform sampler2D occlusion_map;
layout(set = 0, binding = 4) uniform sampler2D bump_map;
#endif
#elif defined(SULFUR_MATERIAL_TRADITIONAL)
layout(set = 0, binding = 4) uniform sampler2D shininess_map;
layout(set = 0, binding = 6) uniform sampler2D ambient_map;
layout(set = 0, binding = 7) uniform sampler2D bump_map;
layout(set = 0, binding = 8) uniform sampler2D occlusion_map;
#endif
#ifdef SULFUR_IBL
layout(set = 0, binding = 11) uniform samplerCube material_reflection;
layout(set = 1, binding = 0) uniform samplerCube environment_radiance;
layout(set = 1, binding = 1) uniform samplerCube environment_diffuse;
layout(set = 1, binding = 2) uniform samplerCube environment_specular;
layout(set = 1, binding = 3) uniform sampler2D environment_brdf;

vec3 environment_direction(uint env, vec3 direction)
{
    return vec3(dot(material[env].xyz, direction), dot(material[env + 1u].xyz, direction),
        dot(material[env + 2u].xyz, direction));
}

vec3 environment_scale(uint env, float strength)
{
    vec4 tint = material[env + 3u];
    return min(tint.rgb * min(tint.w * strength, 1e30), vec3(1e30));
}
#endif
layout(push_constant) uniform MaterialParameters {
    mat4 transform;
    vec4 clip;
    uint base;
    uint srgb_attachment;
    float point_size;
    uint instance_data_offset;
    vec4 transmission_transform;
    uint transmission_encoding;
    uint packed_material_offset;
    uint optical_order_key;
    uint optical_order_index;
} parameters;

#ifndef SULFUR_SHADOW
layout(std430, set = 0, binding = 26) readonly buffer OpticalOrder {
    uvec2 optical_extent;
    uvec2 optical_order[];
};
layout(set = 0, binding = 27) uniform sampler2D scene_depth;

float soft_view_depth(float depth)
{
    vec4 projection = parameters.transmission_transform;
    return (projection.x - depth * projection.y) / (depth * projection.z - projection.w);
}

float soft_fade()
{
    float scene = texelFetch(scene_depth, ivec2(gl_FragCoord.xy), 0).r;
    float distance = abs(soft_view_depth(scene) - soft_view_depth(gl_FragCoord.z));
    float fade = distance + uintBitsToFloat(parameters.transmission_encoding);
    return isnan(fade) ? 1.0 : clamp(fade, 0.0, 1.0);
}
#endif

vec4 instance_uv;

#include "material_sampling.glsl"

#ifndef SULFUR_SHADOW
uint material_transform()
{
    uvec2 parts = uvec2(round(fog_and_transform.yz));
    return parts.x | (parts.y << 16u);
}
#endif

#ifdef SULFUR_MATERIAL_TRADITIONAL
vec4 shadow_project(uint view, vec3 position)
{
    vec4 p = vec4(position, 1.0);
    return vec4(dot(material[view], p), dot(material[view + 1u], p),
        dot(material[view + 2u], p), dot(material[view + 3u], p));
}

uint shadow_face(vec3 direction)
{
    vec3 axis = abs(direction);
    if (axis.x >= max(axis.y, axis.z)) {
        return direction.x >= 0.0 ? 0u : 1u;
    }
    if (axis.y >= axis.z) {
        return direction.y >= 0.0 ? 2u : 3u;
    }
    return direction.z >= 0.0 ? 4u : 5u;
}

float shadow_compare(ivec4 region, ivec2 pixel, float depth)
{
    return depth <= texelFetch(shadow_atlas, region.xy + clamp(pixel, ivec2(0), region.zw - 1), 0).r ? 1.0 : 0.0;
}

float shadow_sample(uint views, uint view, vec3 position, vec3 light_position, bool point, int radius, float bias)
{
    vec4 clip = shadow_project(view, position);
    if (!(clip.w > 0.0)) {
        return 1.0;
    }
    vec3 projected = clip.xyz / clip.w;
    if (any(greaterThan(abs(projected.xy), vec2(1.000001))) || !(projected.z >= 0.0 && projected.z <= 1.0)) {
        return 1.0;
    }
    vec2 uv = projected.xy * 0.5 + 0.5;
    ivec4 region = ivec4(material[view + 4u]);
    ivec2 pixel = clamp(ivec2(uv * vec2(region.zw)), ivec2(0), region.zw - 1);
    float depth = projected.z - bias;
    if (radius == 0) {
        return shadow_compare(region, pixel, depth);
    }
    float visibility = 0.0;
    for (int y = -radius; y <= radius; ++y) {
        for (int x = -radius; x <= radius; ++x) {
            ivec2 tap = pixel + ivec2(x, y);
            if (!point || (all(greaterThanEqual(tap, ivec2(0))) && all(lessThan(tap, region.zw)))) {
                visibility += shadow_compare(region, tap, depth);
                continue;
            }
            vec2 delta = ((vec2(tap) + 0.5) / vec2(region.zw) - uv) * (2.0 * clip.w);
            vec3 ray = position - light_position;
            vec3 shifted = ray + material_unit(material[view].xyz) * delta.x +
                material_unit(material[view + 1u].xyz) * delta.y;
            uint adjacent = views + 6u * shadow_face(shifted);
            vec4 adjacent_clip = shadow_project(adjacent, light_position + material_unit(shifted) * length(ray));
            vec3 sample_point = adjacent_clip.xyz / adjacent_clip.w;
            ivec4 adjacent_region = ivec4(material[adjacent + 4u]);
            ivec2 adjacent_pixel = ivec2((sample_point.xy * 0.5 + 0.5) * vec2(adjacent_region.zw));
            visibility += shadow_compare(adjacent_region, adjacent_pixel, sample_point.z - bias);
        }
    }
    float taps = float(2 * radius + 1);
    return visibility / (taps * taps);
}

float shadow_visibility(uint base, uint settings, uint kind, vec3 position, vec3 normal, vec3 direction, vec3 light_position)
{
    vec4 config = material[base + settings];
    vec4 bias_config = material[base + settings + 1u];
    float camera_depth = dot(material[base + uint(bias_config.w)], vec4(position, 1.0));
    if (bias_config.z > 0.0 && (kind == 1u ? camera_depth : length(position - light_position)) > bias_config.z) {
        return 1.0;
    }
    float facing = clamp(dot(normal, direction), 0.0, 1.0);
    float depth_bias = bias_config.x * (1.0 + sqrt(1.0 - facing * facing));
    position += normal * (bias_config.y * (1.0 - facing));
    uint views = base + uint(config.x);
    uint count = uint(config.y);
    int radius = int(config.z);
    float visibility = 1.0;
    if (kind == 2u) {
        uint face = shadow_face(position - light_position);
        visibility = shadow_sample(views, views + 6u * face, position, light_position, true, radius, depth_bias);
    } else if (kind == 3u || (count == 1u && material[views + 5u].y == 0.0)) {
        visibility = shadow_sample(views, views, position, light_position, false, radius, depth_bias);
    } else {
        for (uint i = 0u; i < count; ++i) {
            uint view = views + 6u * i;
            vec3 split = material[view + 5u].xyz;
            if (camera_depth < split.x || camera_depth > split.y) {
                continue;
            }
            visibility = shadow_sample(views, view, position, light_position, false, radius, depth_bias);
            if (i + 1u < count && split.z > 0.0 && camera_depth > split.y - split.z) {
                float next = shadow_sample(views, view + 6u, position, light_position, false, radius, depth_bias);
                visibility = mix(visibility, next, smoothstep(split.y - split.z, split.y, camera_depth));
            }
            break;
        }
    }
    return mix(1.0, visibility, config.w);
}
#endif

#if defined(SULFUR_MATERIAL_TRADITIONAL) && !defined(SULFUR_OPTICAL_MINIMAL)
vec3 material_bump(vec3 normal, uint slot, uint extra, uvec4 flags, vec2 uv)
{
    vec3 dx = dFdx(world_position);
    vec3 dy = dFdy(world_position);
    vec2 du = dFdx(uv);
    vec2 dv = dFdy(uv);
    if (!(abs(du.x*dv.y-du.y*dv.x) > 1e-5*length(du)*length(dv))) return normal;
    vec3 cross_x = cross(dy,normal), cross_y = cross(normal,dx);
    float det = dot(dx,cross_x);
    if (!(abs(det) > 1e-5*length(dx)*length(dy))) return normal;
    vec2 cell = 1.0 / vec2(textureSize(bump_map,0));
    vec2 u = vec2(cell.x,0), v = vec2(0,cell.y);
    uint channel = uint(material[extra].w);
    float left = material_scalar(map_sample(bump_map,slot,extra,flags.xy,uv-u),channel);
    float right = material_scalar(map_sample(bump_map,slot,extra,flags.xy,uv+u),channel);
    float up = material_scalar(map_sample(bump_map,slot,extra,flags.xy,uv-v),channel);
    float down = material_scalar(map_sample(bump_map,slot,extra,flags.xy,uv+v),channel);
    vec2 gradient = vec2(right-left,down-up)*(0.5/cell);
    float gain = material[extra + 2u + 3u*slot].y * material[extra].x;
    vec3 result = material_unit(normal - (gain/det)*(cross_x*dot(gradient,du)+cross_y*dot(gradient,dv)));
    return dot(result,result) > 0.0 ? result : normal;
}
#endif

#ifdef SULFUR_MATERIAL_TRADITIONAL
struct MaterialResponse {
    vec3 base_color, f0;
    float roughness;
#ifdef SULFUR_LIGHTING
    vec3 dielectric_f0, sheen_color, coat_normal, tangent, bitangent;
    float metallic, specular_strength, sheen_alpha, sheen_albedo, coat_weight, coat_roughness, anisotropy;
    float transmission, iridescence, film_ior, film_thickness;
    float diffuse_transmission, scatter_strength, scatter_anisotropy;
    vec3 diffuse_transmission_color, scatter_color;
#endif
};
#endif

#ifdef SULFUR_LIGHTING
#ifdef SULFUR_PACKED_MAPS
const uint specular_strength_map = 0u;
const uint specular_color_map = 1u;
const uint coat_map = 2u;
const uint coat_roughness_map = 3u;
const uint coat_normal_map = 4u;
const uint sheen_color_map = 5u;
const uint sheen_roughness_map = 6u;
const uint anisotropy_map = 7u;
const uint transmission_map = 8u;
const uint thickness_map = 9u;
const uint iridescence_map = 10u;
const uint film_thickness_map = 11u;
const uint diffuse_transmission_map = 12u;
const uint diffuse_transmission_color_map = 13u;
#else
#ifdef SULFUR_PBR_LAYER_MAPS
layout(set = 0, binding = 13) uniform sampler2D specular_strength_map;
layout(set = 0, binding = 14) uniform sampler2D specular_color_map;
layout(set = 0, binding = 15) uniform sampler2D coat_map;
layout(set = 0, binding = 16) uniform sampler2D coat_roughness_map;
layout(set = 0, binding = 17) uniform sampler2D coat_normal_map;
layout(set = 0, binding = 18) uniform sampler2D sheen_color_map;
layout(set = 0, binding = 19) uniform sampler2D sheen_roughness_map;
layout(set = 0, binding = 20) uniform sampler2D anisotropy_map;
#endif
#ifdef SULFUR_OPTICAL_MAPS
layout(set = 0, binding = 21) uniform sampler2D transmission_map;
layout(set = 0, binding = 22) uniform sampler2D thickness_map;
layout(set = 0, binding = 23) uniform sampler2D iridescence_map;
layout(set = 0, binding = 24) uniform sampler2D film_thickness_map;
layout(set = 0, binding = 28) uniform sampler2D diffuse_transmission_map;
layout(set = 0, binding = 29) uniform sampler2D diffuse_transmission_color_map;
#endif
#endif


const float material_inv_pi = 0.3183098861837907;

float max_component(vec3 value)
{
    return max(value.x, max(value.y, value.z));
}

float schlick_weight(float cosine)
{
    float x = 1.0 - clamp(cosine, 0.0, 1.0);
    return x * x * x * x * x;
}

vec3 film_polarization(float surface, vec3 substrate, vec3 interference)
{
    vec3 product = surface * substrate;
    return (surface * surface + substrate * substrate + 2.0 * product * interference) /
        max(vec3(1e-7), 1.0 + product * product + 2.0 * product * interference);
}

vec3 film_reflectance(float cosine, float film_ior, float thickness, vec3 reflectance)
{
    vec3 root = sqrt(clamp(reflectance, 0.0, 0.9999));
    vec3 substrate_ior = (1.0 + root) / (1.0 - root);
    float sin2 = 1.0 - cosine * cosine;
    float film_cosine = sqrt(max(0.0, 1.0 - sin2 / (film_ior * film_ior)));
    vec3 substrate_cosine = sqrt(max(vec3(0.0), 1.0 - sin2 / (substrate_ior * substrate_ior)));
    float film_normal = film_ior * film_cosine;
    vec3 substrate_normal = substrate_ior * substrate_cosine;
    float s12 = (cosine - film_normal) / max(cosine + film_normal, 1e-7);
    float p12 = (film_ior * cosine - film_cosine) / max(film_ior * cosine + film_cosine, 1e-7);
    vec3 s23 = (film_normal - substrate_normal) / max(vec3(1e-7), film_normal + substrate_normal);
    vec3 p23 = (substrate_ior * film_cosine - film_ior * substrate_cosine) /
        max(vec3(1e-7), substrate_ior * film_cosine + film_ior * substrate_cosine);
    vec3 wavelength = vec3(656.27, 587.56, 486.13);
    vec3 period = (0.5 * wavelength) / max(film_normal, 1e-7);
    vec3 interference = thickness <= period.b * 1e6 ?
        cos(6.28318530718 * mod(vec3(thickness), period) / period) : vec3(0.0);
    return clamp(0.5 * (film_polarization(s12, s23, interference) +
        film_polarization(p12, p23, interference)), 0.0, 1.0);
}

vec3 material_film(MaterialResponse response, float cosine, vec3 plain, vec3 f0, float strength)
{
    if (response.iridescence == 0.0 || response.film_thickness == 0.0) return plain;
    return mix(plain, strength * film_reflectance(cosine, response.film_ior, response.film_thickness, f0),
        response.iridescence);
}

vec3 transmission_tap(vec2 uv, vec2 half_texel, vec3 direction, float roughness)
{
    vec4 capture = vec4(0.0);
    if (all(greaterThanEqual(uv, vec2(0.0))) && all(lessThan(uv, vec2(1.0)))) {
        capture = textureLod(transmission_background, clamp(uv, half_texel, 1.0 - half_texel), 0.0);
    }
    if (parameters.transmission_encoding == 0u) {
        capture.rgb = sulfur_srgb_to_linear(capture.rgb);
    }
#ifdef SULFUR_IBL
    vec2 padding = (1.0 - parameters.transmission_transform.zw) * 0.5;
    vec2 edge = min(uv, 1.0 - uv);
    vec2 feather = max(4.0 * half_texel, 0.125 * padding);
    vec2 weights = smoothstep(vec2(0.0), feather, edge);
    float captured_weight = min(weights.x, weights.y);
    vec2 guard = 1.0 - smoothstep(padding - 4.0 * half_texel, padding, edge);
    float environment_weight = 1.0 - captured_weight * mix(1.0, capture.a, max(guard.x, guard.y));
    if (environment_weight > 0.0) {
        uint env = parameters.base + uint(material[parameters.base + 12u].w);
        vec3 ray = environment_direction(env, material_unit(direction));
        float strength = material[env + 2u].w;
        bool sky_only = material[env + 4u].y < 0.0;
        uint preview = sky_only ? uint(material[env + 4u].w) : 0u;
        vec3 radiance = preview == 1u ? textureLod(environment_diffuse, ray, 0.0).rgb :
            preview == 2u ? textureLod(environment_specular, ray,
                max(material[env + 5u].x, roughness) * material[env + 4u].x).rgb :
            textureLod(environment_radiance, ray, 0.0).rgb;
        if (preview == 0u && roughness > 0.0 && material[env + 4u].x > 0.0) {
            radiance = mix(radiance, textureLod(environment_specular, ray, roughness * material[env + 4u].x).rgb,
                roughness);
        }
        if (sky_only) radiance *= 1.0 - material[env + 5u].y;
        radiance = min(radiance * environment_scale(env, strength), vec3(1e30));
        if (parameters.transmission_encoding != 2u) {
            vec4 settings = material[parameters.base + 4u];
            radiance = min(sulfur_tone_map(radiance, settings.z, uint(settings.w)), vec3(1.0));
        }
        capture.rgb = capture.rgb * captured_weight + radiance * environment_weight;
    }
#endif
    return capture.rgb;
}

vec3 diffuse_volume_attenuation(vec3 color, float thickness, vec4 attenuation)
{
    if (thickness <= 0.0 || attenuation.w <= 0.0) {
        return color;
    }
    return color * pow(max(attenuation.rgb, vec3(1e-5)), vec3(thickness / attenuation.w));
}

vec3 transmission_sample(uint projection, vec3 normal, vec3 view, float ior, float thickness, float roughness,
    vec4 attenuation)
{
    vec2 size = vec2(textureSize(transmission_background, 0));
    vec2 uv = gl_FragCoord.xy / size;
    if (any(notEqual(parameters.transmission_transform.xy, vec2(0.0)))) {
        vec2 original = material[projection + 4u].xy;
        uv = gl_FragCoord.xy * parameters.transmission_transform.zw / original + parameters.transmission_transform.xy;
    }
    vec3 direction = refract(-view, normal, 1.0 / ior);
    float distance = 0.0;
    if (thickness > 0.0) {
        uint model = material_transform();
        mat3 world_to_model = mat3(material[model + 3u].xyz,
            material[model + 4u].xyz, material[model + 5u].xyz);
        float normal_scale = parameters.instance_data_offset == 0u ?
            material[parameters.base + 27u].y : material[model + 3u].w;
        distance = (thickness / max(length(world_to_model * direction), 1e-20)) / normal_scale;
        vec4 entrance = vec4(world_position, 1.0);
        vec4 travel = vec4(direction * distance, 0.0);
        vec4 horizontal = material[projection];
        vec4 vertical = material[projection + 1u];
        vec4 divisor = material[projection + 3u];
        vec3 entry_clip = vec3(dot(horizontal, entrance), dot(vertical, entrance), dot(divisor, entrance));
        vec3 exit_clip = entry_clip + vec3(dot(horizontal, travel), dot(vertical, travel), dot(divisor, travel));
        if (entry_clip.z > 0.0 && exit_clip.z > 0.0 && !any(isinf(exit_clip)) && !any(isnan(exit_clip))) {
            uv += (exit_clip.xy / exit_clip.z - entry_clip.xy / entry_clip.z) *
                (0.5 * parameters.transmission_transform.zw);
        } else {
            uv = vec2(-1.0);
        }
    }
    vec2 half_texel = 0.5 / size;
    float filtered_roughness = roughness * sqrt(clamp(ior * 2.0 - 2.0, 0.0, 1.0));
    vec3 sample_color = transmission_tap(uv, half_texel, direction, filtered_roughness);
    float blur = filtered_roughness * filtered_roughness;
    if (blur > 0.0021) {
        vec2 viewport = size * parameters.transmission_transform.zw;
        float radius = blur * 0.06 * min(viewport.x, viewport.y);
        vec2 dx = vec2(radius / size.x, 0.0);
        vec2 dy = vec2(0.0, radius / size.y);
        sample_color = (sample_color * 4.0 +
            transmission_tap(uv - dx, half_texel, direction, filtered_roughness) +
            transmission_tap(uv + dx, half_texel, direction, filtered_roughness) +
            transmission_tap(uv - dy, half_texel, direction, filtered_roughness) +
            transmission_tap(uv + dy, half_texel, direction, filtered_roughness)) * 0.125;
    }
    if (distance > 0.0 && attenuation.w > 0.0 && !isinf(attenuation.w)) {
        vec3 absorption = pow(max(attenuation.rgb, vec3(1e-30)), vec3(distance / attenuation.w));
        sample_color *= mix(absorption, vec3(0.0), equal(attenuation.rgb, vec3(0.0)));
    }
    return sample_color;
}

float ggx_cosine(vec3 normal, vec3 view, vec3 light, vec3 halfway, float roughness,
    float nv, float nl, vec3 tangent, vec3 bitangent, float anisotropy)
{
    float nh = clamp(dot(normal, halfway), 0.0, 1.0);
    float a = roughness * roughness;
    float a2 = a * a;
    float d = (1.0 - nh * nh) + nh * nh * a2;
    float distribution = material_inv_pi * a2 / (d * d);
    float smith_l = nv * sqrt(nl * nl * (1.0 - a2) + a2);
    float smith_v = nl * sqrt(nv * nv * (1.0 - a2) + a2);
    if (anisotropy > 0.0) {
        float at = mix(a, 1.0, anisotropy * anisotropy);
        float at_ab = at * a;
        vec3 h = vec3(a * dot(tangent, halfway), at * dot(bitangent, halfway), at_ab * nh);
        float weight = at_ab / max(dot(h, h), 1e-20);
        distribution = material_inv_pi * at_ab * weight * weight;
        smith_l = nv * length(vec3(at * dot(tangent, light), a * dot(bitangent, light), nl));
        smith_v = nl * length(vec3(at * dot(tangent, view), a * dot(bitangent, view), nv));
    }
    return distribution * (0.5 * nl) / max(smith_l + smith_v, 1e-20);
}

float sheen_lambda_fit(float cosine, float alpha)
{
    float q = (1.0 - alpha) * (1.0 - alpha);
    vec3 abc = mix(vec3(21.5473, 3.82987, 0.19823), vec3(25.3245, 3.32435, 0.16801), q);
    vec2 de = mix(vec2(-1.97760, -4.32054), vec2(-1.27393, -4.85967), q);
    return abc.x / (1.0 + abc.y * pow(cosine, abc.z)) + de.x * cosine + de.y;
}

float sheen_lambda(float cosine, float alpha)
{
    return exp(cosine < 0.5 ? sheen_lambda_fit(cosine, alpha) :
        2.0 * sheen_lambda_fit(0.5, alpha) - sheen_lambda_fit(1.0 - cosine, alpha));
}

float sheen_albedo(float cosine, float alpha)
{
    vec2 uv = sqrt(clamp(vec2(cosine, alpha), 0.0, 1.0)) * 7.0;
    const mat4 low_near = mat4(
        4.275982, 2.400061, 0.382928, 0.012616,
        1.413425, 1.291335, 0.671915, 0.258037,
        0.824220, 0.867184, 0.597876, 0.361035,
        0.699180, 0.772186, 0.587723, 0.411461);
    const mat4 low_far = mat4(
        0.000019, 0.000000, 0.000000, 0.000000,
        0.064552, 0.007739, 0.000199, 0.000000,
        0.186731, 0.075164, 0.019120, 0.000597,
        0.264611, 0.147977, 0.065968, 0.012747);
    const mat4 high_near = mat4(
        0.710306, 0.788549, 0.628448, 0.471096,
        0.787567, 0.851229, 0.692701, 0.536900,
        0.877251, 0.911748, 0.748267, 0.589751,
        0.895681, 0.913864, 0.755019, 0.602481);
    const mat4 high_far = mat4(
        0.334351, 0.216121, 0.122276, 0.045686,
        0.400244, 0.278352, 0.177576, 0.089703,
        0.451323, 0.326953, 0.223266, 0.132087,
        0.469966, 0.350591, 0.251134, 0.163764);
    const vec4 first = vec4(0.0, 1.0, 2.0, 3.0), last = vec4(4.0, 5.0, 6.0, 7.0);
    vec4 near_weight = max(1.0 - abs(uv.x - first), 0.0), far_weight = max(1.0 - abs(uv.x - last), 0.0);
    return dot(max(1.0 - abs(uv.y - first), 0.0), near_weight * low_near + far_weight * low_far) +
        dot(max(1.0 - abs(uv.y - last), 0.0), near_weight * high_near + far_weight * high_far);
}

vec3 material_brdf(MaterialResponse response, vec3 normal, vec3 view, vec3 direction)
{
    float nv = clamp(dot(normal, view), 0.0, 1.0);
    float nl = clamp(dot(normal, direction), 0.0, 1.0);
    vec3 halfway = material_unit(view + direction);
    vec3 base = vec3(0.0);
    if (nl > 0.0 && nv > 0.0) {
        float vh = clamp(dot(view, halfway), 0.0, 1.0);
        float grazing = schlick_weight(vh);
        float strength = response.specular_strength;
        vec3 dielectric_fresnel = material_film(response, vh, mix(response.dielectric_f0, vec3(strength), grazing),
            response.dielectric_f0 / max(strength, 1e-6), strength);
        vec3 metal_fresnel = material_film(response, vh, mix(response.base_color, vec3(1.0), grazing),
            response.base_color, 1.0);
        vec3 fresnel = mix(dielectric_fresnel, metal_fresnel, response.metallic);
        float diffuse_weight = (1.0 - max_component(dielectric_fresnel)) * (1.0 - response.metallic) *
            (1.0 - response.transmission) * (1.0 - response.diffuse_transmission);
        base = response.base_color * (diffuse_weight * material_inv_pi * nl) +
            fresnel * ggx_cosine(normal, view, direction, halfway, response.roughness, nv, nl,
                response.tangent, response.bitangent, response.anisotropy);
        if (max_component(response.sheen_color) > 0.0) {
            float alpha = response.sheen_alpha;
            float nh = clamp(dot(normal, halfway), 0.0, 1.0);
            float distribution = (2.0 + 1.0 / alpha) * pow(1.0 - nh * nh, 0.5 / alpha) * (0.5 * material_inv_pi);
            float visibility_cosine = 0.25 / max(nv * (1.0 + sheen_lambda(nv, alpha) + sheen_lambda(nl, alpha)), 1e-20);
            float albedo = max(response.sheen_albedo, sheen_albedo(nl, alpha));
            base *= 1.0 - max_component(response.sheen_color) * min(albedo, 1.0);
            base += response.sheen_color * (distribution * visibility_cosine / max(albedo, 1.0));
        }
    }
    if (response.coat_weight > 0.0) {
        float coat_nv = clamp(dot(response.coat_normal, view), 0.0, 1.0);
        float coat_nl = clamp(dot(response.coat_normal, direction), 0.0, 1.0);
        float coat = coat_nv > 0.0 && coat_nl > 0.0 ?
            ggx_cosine(response.coat_normal, view, direction, halfway, response.coat_roughness,
                coat_nv, coat_nl, vec3(0), vec3(0), 0.0) : 0.0;
        base = mix(base, vec3(coat), response.coat_weight);
    }
    return base;
}
#endif

#ifdef SULFUR_MATERIAL_TRADITIONAL
const float area_pi = 3.141592653589793;

float area_length(vec3 v)
{
    float scale = max(abs(v.x), max(abs(v.y), abs(v.z)));
    return scale > 0.0 ? scale * length(v / scale) : 0.0;
}

vec3 area_response(vec3 normal, vec3 view, vec3 direction, MaterialResponse response)
{
#ifdef SULFUR_LIGHTING
    return material_brdf(response, normal, view, direction);
#else
    float incidence = clamp(dot(normal, direction), 0.0, 1.0);
    if (incidence == 0.0) {
        return vec3(0.0);
    }
    float highlight = dot(normal, view) > 0.0
        ? pow(max(dot(normal, material_unit(direction + view)), 0.0), response.roughness) : 0.0;
    return (response.base_color + response.f0 * highlight) * incidence;
#endif
}

vec3 area_integrate(vec3 center, vec4 axis1, vec4 axis2, vec3 normal, vec3 view,
    MaterialResponse response)
{
    uint flags = uint(axis2.w);
    uint shape = flags & 3u;
    bool two_sided = (flags & 4u) != 0u;
    uint count = flags >> 3u;
    float range = axis1.w;
    if (any(isnan(center)) || any(isinf(center))) {
        return vec3(0.0);
    }
    if (shape == 2u) {
        float radius = axis1.x;
        float center_distance = area_length(center);
        bool inside = center_distance < radius;
        if (isinf(center_distance) || (inside && !two_sided) ||
            (range > 0.0 && abs(center_distance - radius) >= range)) {
            return vec3(0.0);
        }
        vec3 axis = center_distance > 0.0 ? center / center_distance : vec3(0.0, 0.0, 1.0);
        vec3 right = normalize(cross(abs(axis.y) < 0.9 ? vec3(0.0, 1.0, 0.0) : vec3(1.0, 0.0, 0.0), axis));
        vec3 up = cross(axis, right);
        float ratio = inside ? center_distance / radius : radius / center_distance;
        float cone = inside ? 2.0 : ratio * (ratio / (1.0 + sqrt(max(0.0, 1.0 - ratio * ratio))));
        vec3 sum = vec3(0.0);
        for (uint i = 0u; i < count; ++i) {
            float polar = (float(i) + 0.5) * (cone / float(count));
            float cosine = 1.0 - polar;
            float sine = sqrt(max(0.0, polar * (2.0 - polar)));
            float azimuth = 2.0 * area_pi * fract((float(i) + 0.5) * 0.61803398875);
            vec3 direction = axis * cosine + (right * cos(azimuth) + up * sin(azimuth)) * sine;
            if (range > 0.0) {
                float ray_distance = inside
                    ? radius * (ratio * cosine + sqrt(max(0.0, 1.0 - ratio * ratio * sine * sine)))
                    : (center_distance - radius) * ((1.0 + ratio) /
                        max(cosine + sqrt(max(0.0, ratio * ratio - sine * sine)), 1e-12));
                if (ray_distance >= range) {
                    continue;
                }
            }
            sum += area_response(normal, view, direction, response);
        }
        return sum * ((2.0 * area_pi * cone) / float(count));
    }

    float half_width = length(axis1.xyz), half_height = length(axis2.xyz);
    vec3 right = axis1.xyz / half_width, up = axis2.xyz / half_height;
    vec3 face = cross(right, up);
    float side = dot(-center, face);
    float height = abs(side);
    if ((!two_sided && side <= 0.0) || height == 0.0 || (range > 0.0 && height >= range)) {
        return vec3(0.0);
    }
    vec2 foot = -vec2(dot(center, right), dot(center, up));
    bool disk = shape == 1u;
    vec2 nearest = disk ? foot * max(0.0, 1.0 - half_width / max(length(foot), 1e-20))
                        : foot - clamp(foot, -vec2(half_width, half_height), vec2(half_width, half_height));
    if (range > 0.0 && area_length(vec3(nearest, height)) >= range) {
        return vec3(0.0);
    }
    bool inside = disk ? length(foot) < half_width :
        all(lessThan(abs(foot), vec2(half_width, half_height)));
    uint grid = uint(sqrt(float(count)));
    if (inside && height < 0.5 * min(half_width, half_height)) {
        vec3 sum = vec3(0.0);
        for (uint i = 0u; i < grid; ++i) {
            float angle = (2.0 * area_pi / float(grid)) * (float(i) + 0.5);
            vec2 ray = vec2(cos(angle), sin(angle));
            float exit_distance;
            if (disk) {
                float along = dot(foot, ray);
                exit_distance = sqrt(max(0.0, along * along + half_width * half_width - dot(foot, foot))) - along;
            } else {
                vec2 edges = vec2(half_width, half_height) - foot * sign(ray);
                vec2 exits = edges / max(abs(ray), vec2(1e-12));
                exit_distance = min(exits.x, exits.y);
            }
            float span = 1.0 - height / length(vec2(height, exit_distance));
            vec3 tangent = right * ray.x + up * ray.y;
            for (uint j = 0u; j < grid; ++j) {
                float polar = (float(j) + 0.5) * span / float(grid);
                float cosine = 1.0 - polar;
                if (range > 0.0 && height >= range * cosine) {
                    continue;
                }
                vec3 direction = tangent * sqrt(max(0.0, polar * (2.0 - polar))) - face * (sign(side) * cosine);
                sum += area_response(normal, view, direction, response) * span;
            }
        }
        return sum * (2.0 * area_pi / float(count));
    }

    float patch_area = (disk ? area_pi : 4.0) * half_width * half_height / float(count);
    vec3 sum = vec3(0.0);
    for (uint i = 0u; i < count; ++i) {
        vec2 uv = (vec2(i % grid, i / grid) + 0.5) / float(grid);
        if (disk) {
            float angle = 2.0 * area_pi * uv.x;
            uv = sqrt(uv.y) * vec2(cos(angle), sin(angle));
        } else {
            uv = 2.0 * uv - 1.0;
        }
        vec3 offset = center + axis1.xyz * uv.x + axis2.xyz * uv.y;
        float distance = area_length(offset);
        if (!(distance > 0.0) || isinf(distance) || (range > 0.0 && distance >= range)) {
            continue;
        }
        float solid_angle = min(2.0 * area_pi, ((patch_area / distance) / distance) * clamp(height / distance, 0.0, 1.0));
        sum += area_response(normal, view, offset / distance, response) * solid_angle;
    }
    return sum;
}
#endif

void main()
{
    uint base = parameters.base;
    vec4 diffuse = material[base];
    vec4 emission = material[base + 1u];
    uvec4 flags = uvec4(material[base + 6u]);
    if (!advanced) flags.x = 0u;
    vec4 instance_tint = vec4(1.0);
    instance_uv = vec4(1.0, 1.0, 0.0, 0.0);
#ifndef SULFUR_SHADOW
    if ((flags.w & (1u << 19u)) != 0u) {
        uint style = material_transform() + 6u;
        instance_tint = material[style];
        instance_uv = material[style + 1u];
    }
#endif
    uint extra_offset = uint(material[base+11u].w);
    uint extra = advanced && extra_offset != 0u ? base + extra_offset : 0u;
    for (uint index = 0u; advanced && index < MATERIAL_UV_COUNT; ++index) {
        uint slot = index;
#ifdef SULFUR_OPTICAL_COMPACT
        if (slot >= 9u) slot += 8u;
#endif
        vec2 uv = map_uv(base, extra, slot, flags.w);
        map_dx[index] = dFdx(uv);
        map_dy[index] = dFdy(uv);
    }
#ifdef SULFUR_MATERIAL_TRADITIONAL
    vec3 normal = material_unit(world_normal);
    bool back_face = (flags.w & 1u) != 0u && !gl_FrontFacing;
    vec3 shadow_normal = back_face ? -normal : normal;
#ifdef SULFUR_LIGHTING
    vec4 pbr_channels = material[base+3u];
    float normal_strength = pbr_channels.w;
    const uint bump_slot = 3u;
#else
    float normal_strength = extra != 0u ? material[extra].y : 0.0;
    const uint bump_slot = 6u;
#endif
    if ((flags.x & 256u) != 0u) {
        vec2 normal_uv = map_uv(base,extra,8u,flags.w);
        normal = material_normal(normal,normal_uv,map_sample(normal_map,8u,extra,flags.xy,normal_uv).rgb,
            normal_strength, 8u, extra, flags.w, true);
    }
#ifndef SULFUR_OPTICAL_MINIMAL
    else if ((flags.x & (1u<<bump_slot)) != 0u && extra != 0u && material[extra].x != 0.0) {
        normal = material_bump(normal,bump_slot,extra,flags,map_uv(base,extra,bump_slot,flags.w));
    }
#endif
#ifdef SULFUR_LIGHTING
    vec4 coat = advanced ? material[base + 22u] : vec4(0.0);
    vec3 coat_normal = material_unit(world_normal);
    vec3 anisotropy_sample = vec3(1, 0.5, 1);
    vec2 anisotropy_uv = surface_uv;
    bool anisotropy_authored = true;
    if ((flags.x & (1u << 8u)) != 0u) {
        anisotropy_uv = map_uv(base, extra, 8u, flags.w);
    }
#ifdef SULFUR_PBR_LAYER_MAPS
    if (coat.x > 0.0 && (flags.x & (1u << 13u)) != 0u) {
        vec2 uv = map_uv(base, extra, 13u, flags.w);
        bool authored = (flags.x & (1u << 8u)) == 0u ||
            material[extra + 3u + 3u * 13u].z == material[extra + 3u + 3u * 8u].z;
        coat_normal = material_normal(coat_normal, uv, map_sample(coat_normal_map, 13u, extra, flags.xy, uv).rgb,
            coat.z, 13u, extra, flags.w, authored);
    }
    if (coat.w > 0.0 && (flags.x & (1u << 16u)) != 0u) {
        vec2 uv = map_uv(base, extra, 16u, flags.w);
        anisotropy_sample = map_sample(anisotropy_map, 16u, extra, flags.xy, uv).rgb;
        float anisotropy_uv_offset = material[extra + 3u + 3u * 16u].z;
        if ((flags.x & (1u << 8u)) != 0u && anisotropy_uv_offset != material[extra + 3u + 3u * 8u].z) {
            anisotropy_uv = anisotropy_uv_offset == 0.0 ? surface_uv :
#ifdef SULFUR_PACKED_MAPS
                material_binding_uv(uint(anisotropy_uv_offset) - 1u);
#else
                material_binding_uv(16u);
#endif
            anisotropy_authored = false;
        }
    }
#endif
    vec3 anisotropy_tangent = vec3(0), anisotropy_bitangent = vec3(0);
    float anisotropy = coat.w * anisotropy_sample.b;
    if (anisotropy > 0.0) {
        vec3 tangent, bitangent;
        if (material_tangent_frame(normal, anisotropy_uv, uint(MATERIAL_UV_COUNT), extra, flags.w,
                anisotropy_authored, tangent, bitangent)) {
            vec2 direction = anisotropy_sample.rg * 2.0 - 1.0;
            direction = dot(direction, direction) > 1e-12 ? normalize(direction) : vec2(1, 0);
            float angle = material[base + 10u].w;
            float c = cos(angle), si = sin(angle);
            direction = vec2(c * direction.x - si * direction.y, si * direction.x + c * direction.y);
            anisotropy_tangent = material_unit(tangent * direction.x + bitangent * direction.y);
            anisotropy_bitangent = cross(normal, anisotropy_tangent);
        } else {
            anisotropy = 0.0;
        }
    }
    if (back_face) coat_normal = -coat_normal;
#endif
    if (back_face) normal = -normal;
#endif
    if (gl_FragCoord.x < parameters.clip.x || gl_FragCoord.y < parameters.clip.y ||
        gl_FragCoord.x >= parameters.clip.z || gl_FragCoord.y >= parameters.clip.w) {
        discard;
    }
#ifdef SULFUR_IBL
    uint env = base + uint(material[base + 12u].w);
    if (material[env + 4u].y > 0.0) {
        vec4 clip_ray = vec4(surface_uv * 2.0 - 1.0, 1.0, 1.0);
        vec3 direction = vec3(dot(material[env + 5u], clip_ray),
            dot(material[env + 6u], clip_ray), dot(material[env + 7u], clip_ray));
        vec3 ray = environment_direction(env, material_unit(direction));
        uint preview = uint(material[env + 4u].w);
        vec4 sky = preview == 1u ? textureLod(environment_diffuse, ray, 0.0) :
            preview == 2u ? textureLod(environment_specular, ray, material[env + 8u].x * material[env + 4u].x) :
            textureLod(environment_radiance, ray, 0.0);
        if (sky.a == 0.0) discard;
        vec3 background = min(sky.rgb / sky.a * environment_scale(env, material[env + 2u].w), vec3(1e30));
        if (parameters.srgb_attachment < 2u) {
            vec4 settings = material[base + 4u];
            background = min(sulfur_tone_map(background, settings.z, uint(settings.w)), vec3(1.0));
        } else if (parameters.srgb_attachment == 3u) {
            background = min(background, vec3(65504.0));
        }
        float alpha = sky.a * (1.0 - material[env + 8u].y);
        output_color = vec4((parameters.srgb_attachment == 0u ? sulfur_linear_to_srgb(background) : background)*alpha,alpha);
        return;
    }
#endif
    vec4 sampled_diffuse = vec4(1);
    if ((flags.x & 1u) != 0u) {
        sampled_diffuse = map_sample(diffuse_map,0u,extra,flags.xy,map_uv(base,extra,0u,flags.w));
        if (extra != 0u) {
            vec2 range = material[extra+2u].xy;
            sampled_diffuse.rgb = max(vec3(0),range.x+range.y*sampled_diffuse.rgb);
        }
    }
    bool mapped = (flags.x & 1u) != 0u;
    float alpha = mapped && (flags.w & (1u << 16u)) != 0u ? sampled_diffuse.a :
        diffuse.a * surface_color.a * sampled_diffuse.a;
#ifndef SULFUR_OPTICAL_MINIMAL
    if ((flags.x & 16u) != 0u) {
        vec4 opacity = map_sample(opacity_map,4u,extra,flags.xy,map_uv(base,extra,4u,flags.w));
        uint channel = uint(material[base + 4u].y) & 7u;
        vec3 scalar = (flags.w & 16u) != 0u ? opacity.rgb : sulfur_linear_to_srgb(opacity.rgb);
        alpha *= clamp(map_scalar(material_scalar(vec4(scalar,opacity.a),channel),4u,extra),0.0,1.0);
    }
#endif
    if ((flags.z == 1u || (flags.w & (1u << 20u)) != 0u) && alpha < material[base + 5u].w) {
        discard;
    }
#ifndef SULFUR_SHADOW
    if (flags.z != 2u || (flags.w & ((1u << 20u) | (1u << 21u))) != 0u) {
        alpha = 1.0;
    }
    alpha *= instance_tint.a;
    if ((flags.w & (1u << 22u)) != 0u) {
        alpha *= soft_fade();
    }
    if (parameters.optical_order_key != 0u) {
        if (alpha == 0.0) discard;
        if (parameters.optical_order_key == 2u) {
            output_color = vec4(0.0);
            return;
        }
        uint depth = floatBitsToUint(gl_FragCoord.z == 0.0 ? 0.0 : gl_FragCoord.z);
        uvec2 pixel = uvec2(gl_FragCoord.xy);
        if (parameters.optical_order_key == 0xffffffffu) {
            bool continued = (parameters.optical_order_index & 1u) != 0u;
            uint chunk = parameters.optical_order_index >> 1u;
            if (continued || chunk >= 2u) {
                uvec2 selected = optical_order[pixel.y * optical_extent.x + pixel.x];
                uint previous = selected.x;
                if (continued && (previous == 0xffffffffu || depth >= previous)) discard;
                if (chunk >= 2u) {
                    uint shift = chunk == 2u ? 22u : 11u;
                    if ((depth >> shift) != (selected.y >> shift)) discard;
                }
            }
            uvec3 bits = uvec3(depth & 2047u, (depth >> 11u) & 2047u, depth >> 22u);
            if (chunk != 0u) {
                uint component = 3u - chunk;
                uint value = bits[component];
                bits = uvec3(0u);
                bits[component] = value;
            }
            output_color = vec4(bits, 1.0);
            return;
        }
        if (optical_order[pixel.y * optical_extent.x + pixel.x].x != depth) discard;
    }
    bool linear_factors = (flags.w & (1u << 14u)) != 0u;
    vec3 base_color = mapped && (flags.w & (1u << 15u)) != 0u ? sampled_diffuse.rgb :
        (linear_factors ? diffuse.rgb : sulfur_srgb_to_linear(diffuse.rgb)) * surface_color.rgb * sampled_diffuse.rgb;
    base_color *= instance_tint.rgb;
    vec3 color = (linear_factors ? emission.rgb : sulfur_srgb_to_linear(emission.rgb)) *
        map_color(emissive_map,1u,base,extra,flags) * instance_tint.rgb;
#ifdef SULFUR_MATERIAL_TRADITIONAL
    vec3 view_position = material[base + 5u].xyz;
    vec3 towards_view = material_unit((flags.w & 2u) != 0u ? view_position : view_position - world_position);
    MaterialResponse response_material;
    response_material.base_color = base_color;
#ifdef SULFUR_LIGHTING
    vec4 pbr = material[base + 2u];
    float metallic = pbr.x * map_factor(metallic_map,base,extra,5u,flags,uint(pbr_channels.x));
    float roughness = max(0.045,pbr.y * map_factor(roughness_map,base,extra,6u,flags,uint(pbr_channels.y)));
    float occlusion = pbr.w;
#ifndef SULFUR_OPTICAL_MINIMAL
    occlusion *= map_factor(occlusion_map,base,extra,7u,flags,uint(pbr_channels.z));
#endif
    vec4 specular = material[base + 20u];
    vec4 sheen = advanced ? material[base + 21u] : vec4(0.0);
#ifdef SULFUR_PBR_LAYER_MAPS
    specular.rgb *= pbr.z;
    specular.rgb *= map_color(specular_color_map, 10u, base, extra, flags);
    specular.a *= map_factor(specular_strength_map, base, extra, 9u, flags, 4u);
    coat.x *= map_factor(coat_map, base, extra, 11u, flags, 1u);
    coat.y *= map_factor(coat_roughness_map, base, extra, 12u, flags, 2u);
    sheen.rgb *= min(vec3(1.0), map_color(sheen_color_map, 14u, base, extra, flags));
    sheen.a *= map_factor(sheen_roughness_map, base, extra, 15u, flags, 4u);
#else
    specular.rgb *= pbr.z;
#endif
    vec4 optical = advanced ? material[base + 23u] : vec4(0.0, 1.5, 0.0, 0.0);
    vec4 film = advanced ? material[base + 25u] : vec4(0.0);
    float thickness_factor = 1.0;
    float film_thickness_factor = 1.0;
#ifdef SULFUR_OPTICAL_MAPS
    uvec4 channels = uvec4(material[base + 26u]);
    optical.x *= map_factor(transmission_map, base, extra, 17u, flags, channels.x);
    thickness_factor = map_factor(thickness_map, base, extra, 18u, flags, channels.y);
    film.x *= map_factor(iridescence_map, base, extra, 19u, flags, channels.z);
    film_thickness_factor = map_factor(film_thickness_map, base, extra, 20u, flags, channels.w);
#endif
    vec4 diffuse_transmission = advanced ? material[base + 28u] : vec4(0.0);
    vec4 scatter = advanced ? material[base + 29u] : vec4(0.0);
#ifdef SULFUR_OPTICAL_MAPS
    diffuse_transmission.x *= map_factor(diffuse_transmission_map, base, extra, 21u, flags, 4u);
    diffuse_transmission.yzw *= map_color(diffuse_transmission_color_map, 22u, base, extra, flags);
#endif
    diffuse_transmission.x = clamp(diffuse_transmission.x, 0.0, 1.0);
    response_material.diffuse_transmission = diffuse_transmission.x;
    response_material.diffuse_transmission_color = diffuse_transmission.yzw;
    response_material.scatter_strength = clamp(scatter.x, 0.0, 1.0);
    response_material.scatter_color = scatter.yzw;
    response_material.scatter_anisotropy = clamp(material[base + 30u].x, -1.0, 1.0);
    response_material.transmission = optical.x;
    response_material.iridescence = film.x;
    response_material.film_ior = film.y;
    response_material.film_thickness = mix(film.z, film.w, film_thickness_factor);
    vec3 dielectric_f0 = min(vec3(1.0), specular.rgb) * specular.a;
    float optical_nv = clamp(dot(normal, towards_view), 0.0, 1.0);
    vec3 optical_fresnel = material_film(response_material, optical_nv,
        mix(dielectric_f0, vec3(specular.a), schlick_weight(optical_nv)), min(vec3(1.0), specular.rgb), specular.a);
    float sheen_alpha = max(0.045, sheen.a) * max(0.045, sheen.a);
    float directional_sheen = max_component(sheen.rgb) > 0.0 ?
        sheen_albedo(dot(normal, towards_view), sheen_alpha) : 0.0;
    float sheen_base = 1.0 - max_component(sheen.rgb) * min(1.0, directional_sheen);
    float coat_weight = coat.x > 0.0 ?
        coat.x * mix(0.04, 1.0, schlick_weight(abs(dot(coat_normal, towards_view)))) : 0.0;
    response_material.f0 = mix(dielectric_f0, base_color, metallic);
    response_material.roughness = roughness;
    response_material.dielectric_f0 = dielectric_f0;
    response_material.specular_strength = specular.a;
    response_material.metallic = metallic;
    response_material.coat_normal = coat_normal;
    response_material.coat_weight = coat_weight;
    response_material.coat_roughness = max(0.045, coat.y);
    response_material.sheen_color = sheen.rgb;
    response_material.sheen_alpha = sheen_alpha;
    response_material.sheen_albedo = directional_sheen;
    response_material.tangent = anisotropy_tangent;
    response_material.bitangent = anisotropy_bitangent;
    response_material.anisotropy = anisotropy;
    vec3 ambient_color = base_color * ((1.0 - max_component(dielectric_f0)) * (1.0 - metallic) *
        occlusion * sheen_base * (1.0 - coat_weight) * (1.0 - optical.x) *
        (1.0 - response_material.diffuse_transmission));
    color *= emission.w * (1.0 - coat_weight);
    const uint header_size = 31u;
#else
    vec4 specular = material[base + 2u];
    vec4 ambient = material[base + 3u];
    vec3 ambient_color = ambient.w != 0.0
        ? (linear_factors ? ambient.rgb : sulfur_srgb_to_linear(ambient.rgb)) *
            surface_color.rgb * sampled_diffuse.rgb * instance_tint.rgb * (ambient.w == 2.0 ? emission.w : 1.0)
        : base_color * emission.w;
    float occlusion = map_factor(occlusion_map,base,extra,7u,flags,1u);
    ambient_color *= occlusion * map_color(ambient_map,5u,base,extra,flags);
    const uint header_size = 15u;
#endif
#ifndef SULFUR_LIGHTING
    float shine = 1.0;
    if ((flags.x & 8u) != 0u) {
        vec4 value = map_sample(shininess_map,3u,extra,flags.xy,map_uv(base,extra,3u,flags.w));
        if ((uint(material[base+10u].w) & 8u) == 0u) value.rgb = sulfur_linear_to_srgb(value.rgb);
        uint channel = extra != 0u ? uint(material[extra].z) : 1u;
        shine = max(0.0,map_scalar(material_scalar(value,channel),3u,extra));
    }
    vec3 reflected = (linear_factors ? specular.rgb : sulfur_srgb_to_linear(specular.rgb)) *
        map_color(specular_map,2u,base,extra,flags);
    response_material.f0 = reflected;
    response_material.roughness = max(1.0, specular.w * shine);
#endif
#ifdef SULFUR_IBL
    vec3 diffuse_scale = environment_scale(env, material[env].w);
    if (material[env + 4u].y == 0.0 && dot(normal, normal) > 0.0) {
        float nv = clamp(dot(normal, towards_view), 0.0, 1.0);
        float local_levels = material[env + 4u].w;
        vec3 specular_scale = local_levels > 0.0 ? vec3(1) : environment_scale(env, material[env + 1u].w);
        vec3 indirect_diffuse = textureLod(environment_diffuse, environment_direction(env, normal), 0.0).rgb;
#ifndef SULFUR_LIGHTING
        float roughness = clamp(sqrt(2.0 / (2.0 + specular.w * shine)), 0.045, 1.0);
#endif
        vec3 indirect_specular = vec3(0);
        if (nv > 0.0 && any(greaterThan(specular_scale, vec3(0)))) {
            vec3 ray = reflect(-towards_view, normal);
#ifdef SULFUR_LIGHTING
            if (anisotropy > 0.0) {
                vec3 bent = material_unit(towards_view - anisotropy_bitangent * dot(anisotropy_bitangent, towards_view));
                float weight = 1.0 - anisotropy * (1.0 - roughness);
                weight *= weight;
                bent = material_unit(mix(bent, normal, weight * weight));
                if (dot(bent, bent) > 0.0) {
                    ray = material_unit(mix(reflect(-towards_view, bent), bent, roughness * roughness));
                }
            }
#endif
            indirect_specular = local_levels > 0.0 ?
                textureLod(material_reflection,ray,roughness*(local_levels-1.0)).rgb :
                textureLod(environment_specular,environment_direction(env,ray),roughness*material[env+4u].x).rgb;
        }
#ifdef SULFUR_LIGHTING
        vec2 brdf = textureLod(environment_brdf, vec2(nv, roughness), 0.0).rg;
        vec3 dielectric_grazing = max(vec3((1.0 - roughness) * specular.a), dielectric_f0);
        float fresnel = max_component(material_film(response_material, nv,
            mix(dielectric_f0, dielectric_grazing, schlick_weight(nv)), min(vec3(1.0), specular.rgb), specular.a));
        float f90 = mix(specular.a, 1.0, metallic);
        vec3 specular_response = response_material.f0 * brdf.x + f90 * brdf.y;
        if (response_material.iridescence > 0.0) {
            vec3 metal_film = material_film(response_material, nv, mix(base_color, vec3(1.0), schlick_weight(nv)),
                base_color, 1.0);
            vec3 plain = mix(response_material.f0, vec3(f90), schlick_weight(nv));
            specular_response += (mix(optical_fresnel, metal_film, metallic) - plain) * brdf.x;
        }
        vec3 back_diffuse = textureLod(environment_diffuse, environment_direction(env, -normal), 0.0).rgb *
            response_material.diffuse_transmission_color;
        back_diffuse = diffuse_volume_attenuation(back_diffuse, optical.z * thickness_factor, material[base + 24u]);
        float diffuse_transmission_weight = response_material.diffuse_transmission * (1.0 - metallic);
        vec3 diffuse_radiance = mix(indirect_diffuse * base_color, back_diffuse, diffuse_transmission_weight);
        vec3 indirect = min(diffuse_scale * diffuse_radiance, vec3(1e30)) *
            ((1.0 - metallic) * (1.0 - fresnel) * (1.0 - optical.x)) +
            min(specular_scale * indirect_specular, vec3(1e30)) * max(vec3(0.0), specular_response);
        if (directional_sheen > 0.0) {
            vec3 ray = reflect(-towards_view, normal);
            float level = max(0.25, sheen.a);
            vec3 radiance = local_levels > 0.0 ?
                textureLod(material_reflection, ray, level * (local_levels - 1.0)).rgb :
                textureLod(environment_specular, environment_direction(env, ray), level * material[env + 4u].x).rgb;
            indirect = indirect * sheen_base +
                min(specular_scale * radiance, vec3(1e30)) * sheen.rgb * min(directional_sheen, 1.0);
        }
        if (coat_weight > 0.0) {
            float coat_nv = clamp(dot(coat_normal, towards_view), 0.0, 1.0);
            vec3 ray = reflect(-towards_view, coat_normal);
            float level = response_material.coat_roughness;
            vec3 radiance = local_levels > 0.0 ?
                textureLod(material_reflection, ray, level * (local_levels - 1.0)).rgb :
                textureLod(environment_specular, environment_direction(env, ray), level * material[env + 4u].x).rgb;
            vec2 coat_brdf = textureLod(environment_brdf, vec2(coat_nv, level), 0.0).rg;
            indirect = mix(indirect, min(specular_scale * radiance, vec3(1e30)) * (coat_brdf.x + coat_brdf.y), coat_weight);
        }
        color += occlusion * indirect;
#else
        color += occlusion * (min(diffuse_scale * indirect_diffuse, vec3(1e30)) * base_color +
            min(specular_scale * indirect_specular, vec3(1e30)) * reflected);
#endif
    }
#endif
    uint light_count = uint(material[base + 4u].x);
    for (uint i = 0u; i < light_count; ++i) {
        uint light_base = base + header_size + 9u * i;
        vec4 light = material[light_base];
        vec4 source = material[light_base + 1u];
        vec4 profile = material[light_base + 5u];
        uint light_flags = uint(profile.z);
        bool independent_ambient = (light_flags & 2u) != 0u;
        if (light.w == 0.0 && (!independent_ambient || profile.w == 0.0)) {
            continue;
        }
        vec3 light_color = (light_flags & 1u) == 0u ? sulfur_srgb_to_linear(light.rgb) : light.rgb;
        uint kind = uint(source.w);
        if (kind == 0u) {
#ifdef SULFUR_IBL
            if (material[env + 4u].z == 0.0 && any(greaterThan(diffuse_scale, vec3(0)))) continue;
#endif
            color += ambient_color * (light_color * light.w);
            continue;
        }
        if (advanced && kind == 4u) {
            vec4 axis1 = material[light_base + 2u];
            vec4 axis2 = material[light_base + 3u];
            vec3 integrated = area_integrate(source.xyz - world_position, axis1, axis2, normal, towards_view,
                response_material);
            color += min(integrated * (light_color * light.w), vec3(1e30));
            continue;
        }
        vec3 direction = source.xyz;
        float distance_clamped = 1.0;
        float attenuation_factor = 1.0;
        bool inverse_square = false;
        if (kind == 2u || kind == 3u) {
            vec4 limits = material[light_base + 2u];
            vec3 delta = source.xyz - world_position;
            if (any(isinf(delta)) || any(isnan(delta))) {
                continue;
            }
            bool bounded = (light_flags & 4u) != 0u;
            if (bounded && limits.x == 0.0) continue;
            float magnitude = max(abs(delta.x), max(abs(delta.y), abs(delta.z)));
            vec3 scaled = magnitude > 0.0 ? delta / magnitude : vec3(0.0);
            float scaled_length = length(scaled);
            direction = magnitude > 0.0 ? scaled / scaled_length : vec3(0.0);
            if ((light_flags & 8u) != 0u) {
                scaled = vec3(dot(material[light_base + 6u].xyz, scaled),
                    dot(material[light_base + 7u].xyz, scaled), dot(material[light_base + 8u].xyz, scaled));
                scaled_length = length(scaled);
            }
            float distance_to_light = magnitude * scaled_length;
            if (isinf(distance_to_light) || isnan(distance_to_light) ||
                (limits.x > 0.0 && (bounded ? distance_to_light > limits.x : distance_to_light >= limits.x))) {
                continue;
            }
            if (kind == 3u && scaled_length > 0.0) {
                vec3 axis = material[light_base + 3u].xyz;
                vec3 local_direction = scaled / scaled_length;
                float angle_cos = clamp(dot(local_direction, axis), -1.0, 1.0);
                if (profile.y == 1.0) {
                    if (limits.w == 0.0 && !bounded) {
                        if (angle_cos < 1.0) continue;
                    } else {
                        float angle = atan(length(cross(local_direction, axis)), angle_cos);
                        if (angle > limits.w || (bounded && angle == limits.w)) continue;
                        if (angle > limits.z) attenuation_factor *= (limits.w - angle) / (limits.w - limits.z);
                    }
                } else {
                    if (angle_cos < limits.w) continue;
                    if (limits.z > limits.w) {
                        if (profile.y == 2.0) {
                            float ramp = clamp((angle_cos - limits.w) / (limits.z - limits.w), 0.0, 1.0);
                            attenuation_factor *= ramp * ramp;
                        } else {
                            attenuation_factor *= smoothstep(limits.w, limits.z, angle_cos);
                        }
                    }
                }
            }
            distance_clamped = max(max(distance_to_light, limits.y) * profile.x, 1e-6);
            vec4 attenuation = material[light_base + 4u];
            inverse_square = attenuation.w == 0.0 || attenuation.w == 5.0;
            if (attenuation.w == 2.0) {
                attenuation_factor /= distance_clamped;
            } else if (attenuation.w == 3.0) {
                attenuation_factor = ((attenuation_factor / distance_clamped) / distance_clamped) / distance_clamped;
            } else if (attenuation.w == 4.0) {
                float d = max(distance_to_light, limits.y) * profile.x;
                float denominator = attenuation.x;
                if (attenuation.y > 0.0) denominator += attenuation.y * d;
                if (attenuation.z > 0.0) denominator += (attenuation.z * d) * d;
                attenuation_factor /= max(1.0, denominator);
            } else if (attenuation.w == 5.0 && limits.x > 0.0) {
                float ratio = distance_to_light / limits.x;
                float squared = ratio * ratio;
                attenuation_factor *= max(0.0, 1.0 - squared * squared);
            }
        }
        float strength = light.w * attenuation_factor;
        float incidence = dot(normal, direction);
#ifdef SULFUR_LIGHTING
        float layer_incidence = coat_weight > 0.0 ? max(incidence, dot(coat_normal, direction)) : incidence;
#else
        float layer_incidence = incidence;
#endif
        uint shadow_settings = uint(material[light_base + 3u].w);
        float visibility = 1.0;
        if (advanced && shadow_settings != 0u && any(notEqual(direction, vec3(0.0))) &&
            (layer_incidence > 0.0 || (independent_ambient && profile.w > 0.0))) {
            visibility = shadow_visibility(base, shadow_settings, kind, world_position, shadow_normal, direction, source.xyz);
        }
#ifdef SULFUR_LIGHTING
        if (profile.w > 0.0 && !independent_ambient) {
#else
        if (profile.w > 0.0) {
#endif
            float ambient_strength = independent_ambient ? attenuation_factor * visibility : strength;
            if (inverse_square) ambient_strength = (ambient_strength / distance_clamped) / distance_clamped;
            color += ambient_color * light_color * (profile.w * ambient_strength);
        }
        if (layer_incidence > 0.0 && strength > 0.0 && visibility > 0.0) {
#ifdef SULFUR_LIGHTING
            vec3 response = light_color * material_brdf(response_material, normal, towards_view, direction);
#else
            vec3 halfway = material_unit(direction + towards_view);
            float highlight = dot(normal, towards_view) > 0.0
                ? pow(max(dot(normal, halfway), 0.0), max(1.0, specular.w * shine))
                : 0.0;
            vec3 response = light_color * (base_color * incidence + reflected * highlight);
#endif
            if (inverse_square) {
                if (distance_clamped < 1.0) {
                    response /= distance_clamped * distance_clamped;
                } else {
                    strength = (strength / distance_clamped) / distance_clamped;
                }
            }
#ifdef SULFUR_LIGHTING
            color += response * (strength * visibility);
            float back_incidence = max(-dot(normal, direction), 0.0);
            if (response_material.diffuse_transmission > 0.0 && back_incidence > 0.0 &&
                strength > 0.0 && visibility > 0.0) {
                float back_strength = inverse_square ?
                    (strength / distance_clamped) / distance_clamped : strength;
                vec3 transmitted_diffuse = light_color * response_material.diffuse_transmission_color *
                    (material_inv_pi * back_incidence);
                transmitted_diffuse = diffuse_volume_attenuation(transmitted_diffuse, optical.z * thickness_factor,
                    material[base + 24u]);
                float transmission_scale = response_material.diffuse_transmission *
                    (1.0 - metallic) * (1.0 - optical.x);
                color += transmitted_diffuse * (transmission_scale * (1.0 - max_component(optical_fresnel)) *
                    back_strength * visibility * sheen_base * (1.0 - coat_weight));
            }
#else
            color += ((light_flags & 16u) != 0u ? response * strength : min(response * strength, vec3(1.0))) * visibility;
#endif
        }
    }
#else
    color += base_color;
#endif
#ifdef SULFUR_LIGHTING
    vec3 transmitted = vec3(0.0);
    float transmission = optical.x * (1.0 - metallic);
    if (advanced && transmission > 0.0) {
        uint projection = base + uint(material[base + 27u].x);
        float thickness = optical.z * thickness_factor;
        vec4 attenuation = material[base + 24u];
        if (optical.w > 0.0 && thickness > 0.0) {
            float spread = (optical.y - 1.0) * 0.025 * optical.w;
            transmitted.r = transmission_sample(projection, normal, towards_view, max(1.0, optical.y - spread),
                thickness, roughness, attenuation).r;
            transmitted.g = transmission_sample(projection, normal, towards_view, optical.y,
                thickness, roughness, attenuation).g;
            transmitted.b = transmission_sample(projection, normal, towards_view, optical.y + spread,
                thickness, roughness, attenuation).b;
        } else {
            transmitted = transmission_sample(projection, normal, towards_view, optical.y, thickness, roughness, attenuation);
        }
        transmitted *= base_color * (1.0 - optical_fresnel) * (transmission * sheen_base * (1.0 - coat_weight));
        if (response_material.scatter_strength > 0.0) {
#ifdef SULFUR_IBL
            float forward = (1.0 + response_material.scatter_anisotropy) * 0.5;
            float backward = (1.0 - response_material.scatter_anisotropy) * 0.5;
            vec3 forward_light = vec3(0.0);
            vec3 backward_light = vec3(0.0);
            if (material[env + 4u].y == 0.0) {
                forward_light = textureLod(environment_diffuse, environment_direction(env, -normal), 0.0).rgb;
                backward_light = textureLod(environment_diffuse, environment_direction(env, normal), 0.0).rgb;
            }
            vec3 scatter_lobe = response_material.scatter_color *
                (forward_light * forward + backward_light * backward);
            scatter_lobe *= (1.0 - max_component(optical_fresnel)) * sheen_base * (1.0 - coat_weight) * transmission;
            transmitted = mix(transmitted, scatter_lobe, response_material.scatter_strength);
#else
            transmitted = mix(transmitted, transmitted * response_material.scatter_color,
                response_material.scatter_strength);
#endif
        }
    }
#endif
    uint fog_offset = uint(material[base + 4u].y) >> 3u;
    if (fog_offset != 0u) {
        bool explicit_depth = (flags.w & (1u << 17u)) != 0u;
        uint fog = base + fog_offset;
        vec4 settings = material[fog];
        vec3 relative = world_position - material[fog + 4u].xyz;
        float fog_depth = fog_and_transform.x;
        float distance = explicit_depth ? fog_depth : length(vec3(dot(material[fog+1u].xyz,relative),
            dot(material[fog+2u].xyz,relative),dot(material[fog+3u].xyz,relative)));
        float range = explicit_depth ? 1.0 : settings.w;
        float remaining = range - distance;
        float transmission = remaining <= 0.0 ? 0.0 : material[fog+1u].w == 0.0 ?
            remaining/range : exp(-distance/remaining);
        color = mix(settings.rgb,color,transmission);
    }
#ifdef SULFUR_LIGHTING
    if (parameters.transmission_encoding == 2u) {
        color += transmitted;
    }
#endif
#if defined(SULFUR_LIGHTING) || defined(SULFUR_IBL)
    if (parameters.srgb_attachment < 2u) {
        vec4 settings = material[base + 4u];
        color = min(sulfur_tone_map(color, settings.z, uint(settings.w)), vec3(1.0));
    } else {
        color = min(color, vec3(parameters.srgb_attachment == 3u ? 65504.0 : 3.402823e38));
    }
#else
    color = clamp(color, 0.0, 1.0);
#endif
#ifdef SULFUR_LIGHTING
    if (parameters.transmission_encoding != 2u && parameters.srgb_attachment < 2u) {
        color = min(color + transmitted, vec3(1.0));
    }
#endif
    if (parameters.srgb_attachment == 0u) {
        color = sulfur_linear_to_srgb(color);
    }
    output_color = vec4(color * alpha, alpha);
#endif
}
#elif defined(SULFUR_NORMAL)
layout(location = 0) in vec3 interpolated_normal;
layout(location = 0) out vec4 output_color;
layout(push_constant) uniform Parameters {
    mat4 transform;
    vec4 normal_rows[3];
    vec4 clip;
} parameters;


void main()
{
    if (gl_FragCoord.x < parameters.clip.x ||
        gl_FragCoord.y < parameters.clip.y ||
        gl_FragCoord.x >= parameters.clip.z ||
        gl_FragCoord.y >= parameters.clip.w) {
        discard;
    }
    float magnitude = max(abs(interpolated_normal.x),
                          max(abs(interpolated_normal.y), abs(interpolated_normal.z)));
    vec3 unit = magnitude > 0.0 ? normalize(interpolated_normal / magnitude) : vec3(0.0);
    vec3 color = 0.5 * unit + 0.5;
    output_color = vec4(parameters.normal_rows[0].w != 0.0 ? sulfur_srgb_to_linear(color) : color, 1.0);
}
#elif defined(SULFUR_GEOMETRY)
layout(location = 0) in vec4 interpolated_color;
#ifdef SULFUR_TEXTURE
layout(location = 1) in vec2 interpolated_texcoord;
layout(set = 0, binding = 0) uniform sampler2D image_sampler;
#endif
layout(location = 0) out vec4 output_color;
layout(push_constant) uniform Parameters {
    vec4 uniform_color;
    vec4 clip;
    mat4 transform;
    uint srgb_attachment;
#ifdef SULFUR_TEXTURE
    uint premultiplied;
    vec4 region;
#endif
} parameters;

#ifdef SULFUR_TEXTURE
vec4 image_premultiplied_texel(ivec2 pixel, ivec2 first, ivec2 last)
{
    vec4 texel = texelFetch(image_sampler, clamp(pixel, first, last), 0);
    return vec4(texel.rgb * texel.a, texel.a);
}

vec4 image_linear_sample(vec2 uv, vec2 size)
{
    vec2 coordinate = uv * size - 0.5;
    ivec2 pixel = ivec2(floor(coordinate));
    vec2 fraction = fract(coordinate);
    ivec2 first = ivec2(round(parameters.region.xy * size));
    ivec2 last = first + ivec2(round(parameters.region.zw * size)) - 1;
    vec4 top = mix(image_premultiplied_texel(pixel, first, last),
        image_premultiplied_texel(pixel + ivec2(1, 0), first, last), fraction.x);
    vec4 bottom = mix(image_premultiplied_texel(pixel + ivec2(0, 1), first, last),
        image_premultiplied_texel(pixel + ivec2(1, 1), first, last), fraction.x);
    return mix(top, bottom, fraction.y);
}
#endif

void main()
{
    if (gl_FragCoord.x < parameters.clip.x ||
        gl_FragCoord.y < parameters.clip.y ||
        gl_FragCoord.x >= parameters.clip.z ||
        gl_FragCoord.y >= parameters.clip.w) {
        discard;
    }
    vec3 color = interpolated_color.rgb;
    if (parameters.srgb_attachment != 0u) {
        color = sulfur_srgb_to_linear(color);
    }
#ifdef SULFUR_TEXTURE
    vec2 size = vec2(textureSize(image_sampler, 0));
    vec2 texel = 0.5 / size;
    vec2 uv = clamp(parameters.region.xy + interpolated_texcoord *
                    parameters.region.zw,
                    parameters.region.xy + texel,
                    parameters.region.xy + parameters.region.zw - texel);
    vec4 sampled = parameters.premultiplied == 2u ? image_linear_sample(uv, size) : texture(image_sampler, uv);
    if (parameters.srgb_attachment == 0u) {
        vec3 straight = parameters.premultiplied != 0u && sampled.a > 0.0
            ? sampled.rgb / sampled.a : sampled.rgb;
        straight = sulfur_linear_to_srgb(straight);
        sampled.rgb = parameters.premultiplied != 0u ? straight * sampled.a : straight;
    }
    float alpha = sampled.a * interpolated_color.a;
    vec3 source = parameters.premultiplied != 0u
        ? color * sampled.rgb * interpolated_color.a
        : color * sampled.rgb * alpha;
    output_color = vec4(source, alpha);
#else
    output_color = vec4(color * interpolated_color.a, interpolated_color.a);
#endif
}

#else

struct Primitive {
    vec4 bounds;
    vec4 color;
    vec4 detail;
    vec4 extra;
    vec4 clip;
};

layout(std430, set = 0, binding = 0) readonly buffer Primitives {
    Primitive primitives[];
};
layout(std430, set = 0, binding = 1) readonly buffer Edges {
    vec4 edges[];
};
#ifdef SULFUR_COUNT_EDGE_READS
/* Built for a test only, which adds up how many edges each pixel reads. */
uint edge_reads = 0u;
vec4 read_edge(uint index)
{
    ++edge_reads;
    return edges[index];
}
#else
#define read_edge(index) edges[index]
#endif
layout(std430, set = 0, binding = 2) readonly buffer Aux {
    vec4 aux[];
};

bool sample_in_clip_stack(vec2 sample_pt, uint clip_head)
{
    uint cur = clip_head;
    uint shape_index = 0u;
    uint depth = 0u;
    uvec2 resume[32];
    for (;;) {
        if (cur == 0u) {
            if (depth == 0u) {
                return true;
            }
            cur = uint(aux[resume[--depth].x - 1u].y + 0.5);
            shape_index = 0u;
            continue;
        }
        uint base = cur - 1u;
        vec4 hdr = aux[base];
        vec4 cb = aux[base + 1u];
        uint scount = uint(hdr.x + 0.5);
        if (sample_pt.x < cb.x || sample_pt.y < cb.y ||
            sample_pt.x > cb.z || sample_pt.y > cb.w || shape_index >= scount) {
            if (depth == 0u) {
                return false;
            }
            uvec2 parent = resume[--depth];
            cur = parent.x;
            shape_index = parent.y;
            continue;
        }
        vec4 sh = aux[base + 2u + shape_index++];
        uint estart = uint(sh.x + 0.5);
        uint ecount = uint(sh.y + 0.5);
        int winding = 0;
        for (uint e = estart; e < estart + ecount; ++e) {
            vec4 edge = read_edge(e);
            if ((edge.y <= sample_pt.y && edge.w > sample_pt.y) ||
                (edge.w <= sample_pt.y && edge.y > sample_pt.y)) {
                float cx = edge.x + (sample_pt.y - edge.y) *
                    (edge.z - edge.x) / (edge.w - edge.y);
                if (sample_pt.x < cx) {
                    winding += edge.w > edge.y ? 1 : -1;
                }
            }
        }
        if (sh.z > 0.5 ? (winding & 1) != 0 : winding != 0) {
            uint local_clip = uint(sh.w + 0.5);
            if (local_clip == 0u) {
                cur = uint(hdr.y + 0.5);
            } else {
                if (depth == 32u) {
                    return false;
                }
                resume[depth++] = uvec2(cur, shape_index);
                cur = local_clip;
            }
            shape_index = 0u;
        }
    }
}

float eval_clip_coverage(vec2 pixel, uint clip_head)
{
    if (clip_head == 0u) {
        return 1.0;
    }
    uint inside = 0u;
    for (uint sy = 0u; sy < 4u; ++sy) {
        for (uint sx = 0u; sx < 4u; ++sx) {
            vec2 sp = floor(pixel) + (vec2(sx, sy) + vec2(0.5)) * 0.25;
            if (sample_in_clip_stack(sp, clip_head)) {
                ++inside;
            }
        }
    }
    return float(inside) / 16.0;
}

#if defined(SULFUR_COMPOSITE)

layout(set = 1, binding = 0) uniform sampler2D tex_in1;
layout(set = 2, binding = 0) uniform sampler2D tex_in2;
layout(location = 0) out vec4 output_color;

layout(push_constant) uniform CompositeParams {
    vec4 clip;
    vec4 rect;
    uint mode;
    uint aux_offset;
    uint clip_head;
    uint flags;
    vec4 extra;
    uvec2 capture_padding;
    float capture_scale;
    float capture_center_x;
    float capture_center_y;
} pc;

vec4 sample_premul_linear(sampler2D s, vec2 uv, bool is_premul)
{
    ivec2 sz = textureSize(s, 0);
    vec2 half_texel = 0.5 / vec2(max(sz, ivec2(1)));
    vec2 cuv = clamp(uv, half_texel, vec2(1.0) - half_texel);
    vec4 c = texture(s, cuv);
    if (!is_premul) {
        c.rgb *= c.a;
    }
    return c;
}

vec4 fetch_filter_px(sampler2D s, vec2 fb_xy, ivec2 sz, bool is_premul,
                     bool linear_cs, int edge_mode)
{
    vec2 p = fb_xy;
    vec2 fsz = vec2(max(sz, ivec2(1)));
    if (edge_mode == 0) {
        if (p.x < 0.0 || p.y < 0.0 || p.x >= fsz.x || p.y >= fsz.y) {
            return vec4(0.0);
        }
    } else if (edge_mode == 1) {
        p = clamp(p, vec2(0.5), fsz - vec2(0.5));
    } else {
        p = p - fsz * floor(p / fsz);
    }
    vec4 c = texture(s, p / fsz);
    if (!is_premul) {
        c.rgb *= c.a;
    }
    if (!linear_cs) {
        vec3 st = c.a > 1e-6 ? clamp(c.rgb / c.a, vec3(0.0), vec3(1.0)) : vec3(0.0);
        c.rgb = sulfur_linear_to_srgb(st) * c.a;
    }
    return c;
}

vec4 finalize_filter_px(vec4 fs_premul, bool linear_cs, bool srgb_att)
{
    fs_premul.a = clamp(fs_premul.a, 0.0, 1.0);
    fs_premul.rgb = clamp(fs_premul.rgb, vec3(0.0), vec3(fs_premul.a));
    vec3 st = fs_premul.a > 1e-6 ? fs_premul.rgb / fs_premul.a : vec3(0.0);
    if (linear_cs && !srgb_att) {
        st = sulfur_linear_to_srgb(st);
    } else if (!linear_cs && srgb_att) {
        st = sulfur_srgb_to_linear(st);
    }
    return vec4(st * fs_premul.a, fs_premul.a);
}

void main()
{
    vec2 center = vec2(pc.capture_center_x, pc.capture_center_y);
    vec2 pt = (gl_FragCoord.xy - vec2(pc.capture_padding) - center) / pc.capture_scale + center;
    if (pt.x < pc.clip.x || pt.y < pc.clip.y ||
        pt.x >= pc.clip.z || pt.y >= pc.clip.w) {
        discard;
    }

    bool srgb_att = (pc.flags & 1u) != 0u;
    bool in1_premul = (pc.flags & 2u) != 0u;
    bool in2_premul = (pc.flags & 4u) != 0u;
    bool linear_cs = (pc.flags & 8u) != 0u;
    bool has_mask = (pc.flags & 16u) != 0u;

    if (pc.mode == 22u) {
        vec2 center = 0.5 * pc.rect.zw;
        vec2 texel = (pt - center) * pc.rect.x + center + pc.extra.zw;
        vec4 captured = textureLod(tex_in1, texel / vec2(textureSize(tex_in1, 0)), 0.0);
        if ((pc.flags & 32u) == 0u) {
            vec3 straight = captured.a > 0.0 ? captured.rgb / captured.a : vec3(0.0);
            straight = min(sulfur_tone_map(straight, pc.extra.x, uint(pc.extra.y)), vec3(1.0));
            captured.rgb = (srgb_att ? straight : sulfur_linear_to_srgb(straight)) * captured.a;
        }
        output_color = captured;
        return;
    }

    if (pc.mode == 3u) {
        vec4 sample_color = texelFetch(tex_in1, ivec2(pt), 0);
        vec3 straight = sample_color.a > 0.0
            ? clamp(sample_color.rgb / sample_color.a, vec3(0.0), vec3(1.0))
            : vec3(0.0);
        output_color = vec4(srgb_att ? straight : sulfur_linear_to_srgb(straight),
                            sample_color.a);
        return;
    }

    if (pc.mode <= 2u || pc.mode == 4u || pc.mode == 5u) {
        if (pt.x < pc.rect.x || pt.y < pc.rect.y ||
            pt.x >= pc.rect.x + pc.rect.z || pt.y >= pc.rect.y + pc.rect.w ||
            pc.rect.z <= 0.0 || pc.rect.w <= 0.0) {
            discard;
        }
        float clip_cov = eval_clip_coverage(pt, pc.clip_head);
        if (clip_cov <= 0.0) {
            discard;
        }
        vec2 rect_uv = (pt - pc.rect.xy) / pc.rect.zw;
        vec4 src = vec4(0.0);
        if (pc.mode == 2u) {
            vec4 r0 = aux[pc.aux_offset];
            vec4 r1 = aux[pc.aux_offset + 1u];
            ivec2 tsz = textureSize(tex_in1, 0);
            vec2 htex = 0.5 / vec2(max(tsz, ivec2(1)));
            for (uint sy = 0u; sy < 2u; ++sy) {
                for (uint sx = 0u; sx < 2u; ++sx) {
                    vec2 sp = floor(pt) + (vec2(sx, sy) + vec2(0.5)) * 0.5;
                    vec2 tuv = vec2(dot(r0.xy, sp) + r0.z, dot(r1.xy, sp) + r1.z);
                    tuv = tuv - floor(tuv);
                    tuv = clamp(tuv, htex, vec2(1.0) - htex);
                    vec4 ts = texture(tex_in1, tuv);
                    if (!in1_premul) {
                        ts.rgb *= ts.a;
                    }
                    src += ts * 0.25;
                }
            }
        } else {
            src = sample_premul_linear(tex_in1, rect_uv, in1_premul);
        }
        float weight = clamp(pc.extra.x, 0.0, 1.0) * clip_cov;
        if (has_mask) {
            vec4 msk = sample_premul_linear(tex_in2, rect_uv, in2_premul);
            if (pc.mode == 1u) {
                vec3 m_lin = msk.a > 1e-6 ? clamp(msk.rgb / msk.a, vec3(0.0), vec3(1.0)) : vec3(0.0);
                vec3 m_srgb = sulfur_linear_to_srgb(m_lin);
                weight *= dot(m_srgb, vec3(0.2125, 0.7154, 0.0721)) * msk.a;
            } else {
                weight *= msk.a;
            }
        }
        if (pc.mode == 5u) {
            float depth = sqrt(clamp(1.0 - src.r, 0.0, 1.0));
            src = vec4(vec3(srgb_att ? depth : sulfur_linear_to_srgb(vec3(depth)).r), 1.0);
        } else if (pc.mode == 4u) {
            vec3 straight = src.a > 0.0 ? src.rgb / src.a : vec3(0.0);
            straight = sulfur_tone_map(straight, pc.extra.y, uint(pc.extra.z));
            if ((pc.flags & 32u) == 0u) {
                straight = min(straight, vec3(1.0));
            }
            src.rgb = (srgb_att ? straight : sulfur_linear_to_srgb(straight)) * src.a;
        } else if (!srgb_att && src.a > 1e-6) {
            vec3 st = sulfur_linear_to_srgb(clamp(src.rgb / src.a, vec3(0.0), vec3(1.0)));
            src.rgb = st * src.a;
        }
        output_color = src * weight;
        return;
    }

    if (pt.x < pc.rect.x || pt.y < pc.rect.y ||
        pt.x >= pc.rect.x + pc.rect.z || pt.y >= pc.rect.y + pc.rect.w) {
        output_color = vec4(0.0);
        return;
    }

    ivec2 sz1 = textureSize(tex_in1, 0);
    ivec2 sz2 = textureSize(tex_in2, 0);
    vec4 res = vec4(0.0);

    if (pc.mode == 10u) {
        vec3 fc = pc.extra.rgb;
        float fa = clamp(pc.extra.a, 0.0, 1.0);
        if (linear_cs) {
            fc = sulfur_srgb_to_linear(fc);
        }
        res = vec4(fc * fa, fa);
    } else if (pc.mode == 11u) {
        res = fetch_filter_px(tex_in1, pt - pc.extra.xy, sz1, in1_premul, linear_cs, 0);
    } else if (pc.mode == 12u || pc.mode == 13u) {
        int rad = int(pc.extra.x + 0.5);
        int edge_m = int(pc.extra.y + 0.5);
        vec2 dir = pc.mode == 12u ? vec2(1.0, 0.0) : vec2(0.0, 1.0);
        if (rad <= 0) {
            res = fetch_filter_px(tex_in1, pt, sz1, in1_premul, linear_cs, edge_m);
        } else {
            int taps = 2 * rad + 1;
            for (int k = 0; k < taps && k < 513; ++k) {
                uint uk = uint(k);
                float w = aux[pc.aux_offset + (uk >> 2u)][uk & 3u];
                res += w * fetch_filter_px(tex_in1, pt + dir * float(k - rad),
                                           sz1, in1_premul, linear_cs, edge_m);
            }
        }
    } else if (pc.mode == 14u) {
        vec4 s = fetch_filter_px(tex_in1, pt, sz1, in1_premul, linear_cs, 0);
        vec3 st = s.a > 1e-6 ? clamp(s.rgb / s.a, vec3(0.0), vec3(1.0)) : vec3(0.0);
        vec4 unp = vec4(st, s.a);
        vec4 r0 = aux[pc.aux_offset + 0u];
        vec4 r1 = aux[pc.aux_offset + 1u];
        vec4 r2 = aux[pc.aux_offset + 2u];
        vec4 r3 = aux[pc.aux_offset + 3u];
        vec4 off = aux[pc.aux_offset + 4u];
        vec4 m_out = clamp(vec4(
            dot(r0, unp) + off.x,
            dot(r1, unp) + off.y,
            dot(r2, unp) + off.z,
            dot(r3, unp) + off.w), vec4(0.0), vec4(1.0));
        res = vec4(m_out.rgb * m_out.a, m_out.a);
    } else if (pc.mode == 15u) {
        vec4 s = fetch_filter_px(tex_in1, pt, sz1, in1_premul, linear_cs, 0);
        vec3 st = s.a > 1e-6 ? clamp(s.rgb / s.a, vec3(0.0), vec3(1.0)) : vec3(0.0);
        vec4 unp = clamp(vec4(st, s.a), vec4(0.0), vec4(1.0));
        vec4 mapped = vec4(0.0);
        for (int ch = 0; ch < 4; ++ch) {
            float pos = unp[ch] * 255.0;
            uint i0 = min(uint(floor(pos)), 255u);
            uint i1 = min(i0 + 1u, 255u);
            float f = pos - float(i0);
            mapped[ch] = mix(aux[pc.aux_offset + i0][ch],
                             aux[pc.aux_offset + i1][ch], f);
        }
        mapped = clamp(mapped, vec4(0.0), vec4(1.0));
        res = vec4(mapped.rgb * mapped.a, mapped.a);
    } else if (pc.mode == 16u) {
        vec4 a = fetch_filter_px(tex_in1, pt, sz1, in1_premul, linear_cs, 0);
        vec4 b = fetch_filter_px(tex_in2, pt, sz2, in2_premul, linear_cs, 0);
        uint bm = uint(pc.extra.x + 0.5);
        float out_a = a.a + b.a - a.a * b.a;
        vec3 out_rgb;
        if (bm == 1u) {
            out_rgb = (1.0 - a.a) * b.rgb + (1.0 - b.a) * a.rgb + a.rgb * b.rgb;
        } else if (bm == 2u) {
            out_rgb = a.rgb + b.rgb - a.rgb * b.rgb;
        } else if (bm == 3u) {
            out_rgb = min((1.0 - a.a) * b.rgb + a.rgb, (1.0 - b.a) * a.rgb + b.rgb);
        } else if (bm == 4u) {
            out_rgb = max((1.0 - a.a) * b.rgb + a.rgb, (1.0 - b.a) * a.rgb + b.rgb);
        } else {
            out_rgb = a.rgb + b.rgb * (1.0 - a.a);
        }
        res = vec4(out_rgb, out_a);
    } else if (pc.mode == 17u) {
        vec4 a = fetch_filter_px(tex_in1, pt, sz1, in1_premul, linear_cs, 0);
        vec4 b = fetch_filter_px(tex_in2, pt, sz2, in2_premul, linear_cs, 0);
        uint op = uint(aux[pc.aux_offset].x + 0.5);
        if (op == 1u) {
            res = a * b.a;
        } else if (op == 2u) {
            res = a * (1.0 - b.a);
        } else if (op == 3u) {
            res = a * b.a + b * (1.0 - a.a);
        } else if (op == 4u) {
            res = a * (1.0 - b.a) + b * (1.0 - a.a);
        } else if (op == 5u) {
            res = clamp(a + b, vec4(0.0), vec4(1.0));
        } else if (op == 6u) {
            res = clamp(pc.extra.x * a * b + pc.extra.y * a +
                        pc.extra.z * b + vec4(pc.extra.w), vec4(0.0), vec4(1.0));
        } else {
            res = a + b * (1.0 - a.a);
        }
    } else if (pc.mode == 18u) {
        int rx = int(pc.extra.x + 0.5);
        int ry = int(pc.extra.y + 0.5);
        bool dilate = pc.extra.z > 0.5;
        res = dilate ? vec4(0.0) : vec4(1.0);
        for (int dy = -ry; dy <= ry && dy <= 64; ++dy) {
            for (int dx = -rx; dx <= rx && dx <= 64; ++dx) {
                vec4 s = fetch_filter_px(tex_in1, pt + vec2(dx, dy),
                                         sz1, in1_premul, linear_cs, 0);
                res = dilate ? max(res, s) : min(res, s);
            }
        }
    } else if (pc.mode == 19u) {
        vec4 meta0 = aux[pc.aux_offset];
        vec4 meta1 = aux[pc.aux_offset + 1u];
        int ox = int(meta0.x + 0.5);
        int oy = int(meta0.y + 0.5);
        int tx = int(meta0.z + 0.5);
        int ty = int(meta0.w + 0.5);
        float divisor = meta1.x;
        float bias = meta1.y;
        int edge_m = int(meta1.z + 0.5);
        bool preserve_a = meta1.w > 0.5;
        vec4 acc = vec4(0.0);
        for (int j = 0; j < oy && j < 32; ++j) {
            for (int i = 0; i < ox && i < 32; ++i) {
                uint kidx = uint((oy - 1 - j) * ox + (ox - 1 - i));
                float kw = aux[pc.aux_offset + 2u + (kidx >> 2u)][kidx & 3u];
                vec4 spx = fetch_filter_px(tex_in1, pt + vec2(i - tx, j - ty),
                                           sz1, in1_premul, linear_cs, edge_m);
                if (preserve_a && spx.a > 1e-6) {
                    spx.rgb /= spx.a;
                }
                acc += kw * spx;
            }
        }
        acc = acc / divisor + vec4(bias);
        if (preserve_a) {
            vec4 orig = fetch_filter_px(tex_in1, pt, sz1, in1_premul, linear_cs, edge_m);
            vec3 c = clamp(acc.rgb, vec3(0.0), vec3(1.0));
            res = vec4(c * orig.a, orig.a);
        } else {
            float oa = clamp(acc.a, 0.0, 1.0);
            res = vec4(clamp(acc.rgb, vec3(0.0), vec3(oa)), oa);
        }
    } else if (pc.mode == 20u) {
        vec4 disp = fetch_filter_px(tex_in2, pt, sz2, in2_premul, linear_cs, 0);
        vec3 dst_u = disp.a > 1e-6 ? clamp(disp.rgb / disp.a, vec3(0.0), vec3(1.0)) : vec3(0.0);
        vec4 chans = vec4(dst_u, disp.a);
        int xc = clamp(int(pc.extra.y + 0.5), 0, 3);
        int yc = clamp(int(pc.extra.z + 0.5), 0, 3);
        vec2 delta = pc.extra.x * (vec2(chans[xc], chans[yc]) - vec2(0.5));
        res = fetch_filter_px(tex_in1, pt + delta, sz1, in1_premul, linear_cs, 0);
    } else if (pc.mode == 21u) {
        vec4 l0 = aux[pc.aux_offset + 0u];
        vec4 l1 = aux[pc.aux_offset + 1u];
        vec4 l2 = aux[pc.aux_offset + 2u];
        vec4 l3 = aux[pc.aux_offset + 3u];
        float surface_scale = l0.x;
        float kd_or_ks = l0.y;
        float spec_exp = l0.z;
        bool is_spec = l0.w > 0.5;
        vec3 light_col = l1.rgb;
        int light_type = int(l1.w + 0.5);

        float a00 = fetch_filter_px(tex_in1, pt + vec2(-1.0, -1.0), sz1, in1_premul, linear_cs, 1).a;
        float a10 = fetch_filter_px(tex_in1, pt + vec2( 0.0, -1.0), sz1, in1_premul, linear_cs, 1).a;
        float a20 = fetch_filter_px(tex_in1, pt + vec2( 1.0, -1.0), sz1, in1_premul, linear_cs, 1).a;
        float a01 = fetch_filter_px(tex_in1, pt + vec2(-1.0,  0.0), sz1, in1_premul, linear_cs, 1).a;
        float a11 = fetch_filter_px(tex_in1, pt,                    sz1, in1_premul, linear_cs, 1).a;
        float a21 = fetch_filter_px(tex_in1, pt + vec2( 1.0,  0.0), sz1, in1_premul, linear_cs, 1).a;
        float a02 = fetch_filter_px(tex_in1, pt + vec2(-1.0,  1.0), sz1, in1_premul, linear_cs, 1).a;
        float a12 = fetch_filter_px(tex_in1, pt + vec2( 0.0,  1.0), sz1, in1_premul, linear_cs, 1).a;
        float a22 = fetch_filter_px(tex_in1, pt + vec2( 1.0,  1.0), sz1, in1_premul, linear_cs, 1).a;

        float gx = -surface_scale * 0.25 * ((a20 + 2.0 * a21 + a22) - (a00 + 2.0 * a01 + a02));
        float gy = -surface_scale * 0.25 * ((a02 + 2.0 * a12 + a22) - (a00 + 2.0 * a10 + a20));
        vec3 N = normalize(vec3(gx, gy, 1.0));
        vec3 pos3 = vec3(pt, surface_scale * a11);
        vec3 L = vec3(0.0, 0.0, 1.0);
        float spot = 1.0;
        if (light_type == 0) {
            L = normalize(l2.xyz);
        } else {
            L = normalize(l2.xyz - pos3);
            if (light_type == 2) {
                vec3 S = normalize(l3.xyz - l2.xyz);
                float cos_a = dot(-L, S);
                float cos_cone = l2.w;
                if (cos_cone > 0.0 && cos_a < cos_cone) {
                    spot = 0.0;
                } else if (cos_a > 0.0) {
                    spot = pow(cos_a, max(l3.w, 0.0));
                } else {
                    spot = 0.0;
                }
            }
        }
        vec3 lc = linear_cs ? sulfur_srgb_to_linear(light_col) : light_col;
        if (!is_spec) {
            float nl = max(dot(N, L), 0.0);
            vec3 c = clamp(kd_or_ks * nl * lc * spot, vec3(0.0), vec3(1.0));
            res = vec4(c, 1.0);
        } else {
            vec3 H = normalize(L + vec3(0.0, 0.0, 1.0));
            float nh = max(dot(N, H), 0.0);
            vec3 c = clamp(kd_or_ks * pow(nh, max(spec_exp, 1.0)) * lc * spot, vec3(0.0), vec3(1.0));
            float oa = max(c.r, max(c.g, c.b));
            res = vec4(c, oa);
        }
    }

    output_color = finalize_filter_px(res, linear_cs, srgb_att);
}

#else

layout(push_constant) uniform Parameters {
    uint srgb_attachment;
    uint capture_x;
    uint capture_y;
    float capture_scale;
    float capture_center_x;
    float capture_center_y;
} parameters;
layout(location = 0) flat in uint primitive_index;
layout(location = 0) out vec4 output_color;

float rectangle_coverage(vec2 point, vec4 bounds, float radius)
{
    vec2 center = bounds.xy + bounds.zw * 0.5;
    vec2 half_size = bounds.zw * 0.5 - vec2(radius);
    vec2 distance = abs(point - center) - half_size;
    float signed_distance = length(max(distance, vec2(0.0))) +
        min(max(distance.x, distance.y), 0.0) - radius;
    return clamp(0.5 - signed_distance, 0.0, 1.0);
}

float line_coverage(vec2 point, vec4 endpoints, float thickness)
{
    vec2 difference = endpoints.zw - endpoints.xy;
    float length_squared = dot(difference, difference);
    float t = length_squared > 0.0
        ? clamp(dot(point - endpoints.xy, difference) / length_squared, 0.0, 1.0)
        : 0.0;
    float distance = length(point - endpoints.xy - t * difference);
    return clamp(thickness * 0.5 + 0.5 - distance, 0.0, 1.0);
}

float ellipse_coverage(vec2 point, vec4 bounds)
{
    vec2 radius = max(bounds.zw * 0.5, vec2(0.0001));
    vec2 center = bounds.xy + radius;
    float distance = (length((point - center) / radius) - 1.0) *
        min(radius.x, radius.y);
    return clamp(0.5 - distance, 0.0, 1.0);
}

float glyph_coverage(vec2 pixel, Primitive primitive, uint clip_head)
{
    if (pixel.x < primitive.bounds.x - 1.0 ||
        pixel.y < primitive.bounds.y - 1.0 ||
        pixel.x > primitive.bounds.z + 1.0 ||
        pixel.y > primitive.bounds.w + 1.0) {
        return 0.0;
    }
    uint start = uint(primitive.detail.x + 0.5);
    uint count = uint(primitive.detail.y + 0.5);
    vec2 corner = floor(pixel);
    // Read each edge once and test it against all 16 samples. Most edges cross none of the pixel's rows.
    vec4 rows = corner.y + vec4(0.125, 0.375, 0.625, 0.875);
    vec4 columns = corner.x + vec4(0.125, 0.375, 0.625, 0.875);
    ivec4 winding[4] = ivec4[4](ivec4(0), ivec4(0), ivec4(0), ivec4(0));
    for (uint i = start; i < start + count; ++i) {
        vec4 edge = read_edge(i);
        if (max(edge.y, edge.w) <= rows.x || min(edge.y, edge.w) > rows.w ||
            max(edge.x, edge.z) < corner.x) {
            continue;
        }
        int direction = edge.w > edge.y ? 1 : -1;
        for (int row = 0; row < 4; ++row) {
            float y = rows[row];
            if ((edge.y <= y) != (edge.w <= y)) {
                float crossing = edge.x + (y - edge.y) *
                    (edge.z - edge.x) / (edge.w - edge.y);
                winding[row] += direction * ivec4(lessThan(columns, vec4(crossing)));
            }
        }
    }
    bool even_odd = primitive.extra.y > 0.5;
    uint inside = 0u;
    for (int row = 0; row < 4; ++row) {
        for (int column = 0; column < 4; ++column) {
            int samples = winding[row][column];
            if ((even_odd ? (samples & 1) != 0 : samples != 0) &&
                (clip_head == 0u ||
                 sample_in_clip_stack(vec2(columns[column], rows[row]), clip_head))) {
                ++inside;
            }
        }
    }
    return float(inside) / 16.0;
}

vec4 gradient_color(vec4 premul, float opacity, bool linear_interp, bool srgb_att)
{
    float a = clamp(premul.a, 0.0, 1.0);
    vec3 st = a > 1e-6 ? clamp(premul.rgb / a, vec3(0.0), vec3(1.0)) : vec3(0.0);
    if (!linear_interp && srgb_att) {
        st = sulfur_srgb_to_linear(st);
    } else if (linear_interp && !srgb_att) {
        st = sulfur_linear_to_srgb(st);
    }
    a *= opacity;
    return vec4(st, a);
}

vec4 eval_gradient_paint(vec2 fb_pt, uint grad_head, bool srgb_att)
{
    uint g = grad_head - 1u;
    vec4 h0 = aux[g + 0u];
    vec4 row0 = aux[g + 1u];
    vec4 row1 = aux[g + 2u];
    vec4 pts = aux[g + 3u];
    vec4 rads = aux[g + 4u];

    uint gtype = uint(h0.x + 0.5);
    uint stop_count = uint(h0.y + 0.5);
    uint spread = uint(h0.z + 0.5);
    float opacity = h0.w;
    bool linear_interp = row0.w > 0.5;

    if (stop_count == 0u) {
        return vec4(0.0);
    }

    vec2 rel = fb_pt - rads.zw;
    vec2 gp = vec2(dot(row0.xy, rel) + row0.z, dot(row1.xy, rel) + row1.z);

    if (gtype == 2u && stop_count == 4u) {
        vec2 uv = clamp((gp - pts.xy) / (pts.zw - pts.xy), 0.0, 1.0);
        vec4 top = mix(aux[g + 5u], aux[g + 7u], uv.x);
        vec4 bottom = mix(aux[g + 9u], aux[g + 11u], uv.x);
        return gradient_color(mix(top, bottom, uv.y), opacity, linear_interp, srgb_att);
    }
    float t = 0.0;
    if (gtype == 0u) {
        vec2 d = pts.zw - pts.xy;
        float len2 = dot(d, d);
        t = len2 > 1e-12 ? dot(gp - pts.xy, d) / len2 : 1.0;
    } else {
        vec2 x = gp - pts.xy;
        vec2 d = pts.zw - pts.xy;
        float r0 = rads.x;
        float dr = rads.y - r0;
        float A = dot(d, d) - dr * dr;
        float B = dot(x, d) + r0 * dr;
        float C = dot(x, x) - r0 * r0;
        if (abs(A) < 1e-7) {
            if (abs(B) < 1e-7) {
                return vec4(0.0);
            }
            t = C / (2.0 * B);
            if (r0 + t * dr < 0.0) {
                return vec4(0.0);
            }
        } else {
            float disc = B * B - A * C;
            if (disc < 0.0) {
                return vec4(0.0);
            }
            float sq = sqrt(disc);
            float t1 = (B + sq) / A;
            float t2 = (B - sq) / A;
            float hi = max(t1, t2);
            float lo = min(t1, t2);
            if (r0 + hi * dr >= 0.0) {
                t = hi;
            } else if (r0 + lo * dr >= 0.0) {
                t = lo;
            } else {
                return vec4(0.0);
            }
        }
    }

    if (spread == 1u) {
        t = t - floor(t);
    } else if (spread == 2u) {
        float t2 = t - 2.0 * floor(t * 0.5);
        t = t2 > 1.0 ? 2.0 - t2 : t2;
    } else {
        t = clamp(t, 0.0, 1.0);
    }

    vec4 premul = aux[g + 5u];
    float prev_off = aux[g + 6u].x;
    if (t < prev_off) {
        premul = aux[g + 5u];
    } else {
        for (uint s = 1u; s < stop_count && s < 256u; ++s) {
            vec4 col_s = aux[g + 5u + 2u * s];
            float off_s = aux[g + 6u + 2u * s].x;
            if (t < off_s) {
                float span = off_s - prev_off;
                float f = span > 1e-7 ? clamp((t - prev_off) / span, 0.0, 1.0) : 1.0;
                premul = mix(premul, col_s, f);
                break;
            }
            premul = col_s;
            prev_off = off_s;
        }
    }

    return gradient_color(premul, opacity, linear_interp, srgb_att);
}

void main()
{
    vec2 center = vec2(parameters.capture_center_x, parameters.capture_center_y);
    vec2 point = (gl_FragCoord.xy - vec2(parameters.capture_x, parameters.capture_y) - center) /
        parameters.capture_scale + center;
    bool srgb_att = parameters.srgb_attachment != 0u;
    Primitive primitive = primitives[primitive_index];
    if (point.x < primitive.clip.x || point.y < primitive.clip.y ||
        point.x >= primitive.clip.z || point.y >= primitive.clip.w) {
        discard;
    }
    uint kind = uint(primitive.extra.x + 0.5);
    uint grad_head = uint(primitive.extra.z + 0.5);
    uint clip_head = uint(primitive.extra.w + 0.5);
    float coverage = 0.0;
    if (kind == 0u || kind == 1u) {
        coverage = rectangle_coverage(point, primitive.bounds,
                                      kind == 1u ? primitive.detail.x : 0.0);
        if (coverage > 0.0 && clip_head != 0u) {
            coverage *= eval_clip_coverage(point, clip_head);
        }
    } else if (kind == 2u) {
        coverage = line_coverage(point, primitive.bounds, primitive.detail.x);
        if (coverage > 0.0 && clip_head != 0u) {
            coverage *= eval_clip_coverage(point, clip_head);
        }
    } else if (kind == 4u) {
        coverage = ellipse_coverage(point, primitive.bounds);
        if (coverage > 0.0 && clip_head != 0u) {
            coverage *= eval_clip_coverage(point, clip_head);
        }
    } else if (kind == 3u) {
        coverage = glyph_coverage(point, primitive, clip_head);
    }
#ifdef SULFUR_COUNT_EDGE_READS
    /* Zero alpha makes the blend add up the reads and the shaded fragments. */
    output_color = vec4(edge_reads, 1.0, 0.0, 0.0);
    return;
#endif
    if (coverage <= 0.0) {
        discard;
    }
    vec3 source;
    float alpha;
    if (grad_head != 0u) {
        vec4 gp = eval_gradient_paint(point, grad_head, srgb_att);
        source = gp.rgb;
        alpha = gp.a * coverage;
    } else {
        source = primitive.color.rgb;
        if (srgb_att) {
            source = sulfur_srgb_to_linear(source);
        }
        alpha = primitive.color.a * coverage;
    }
    output_color = vec4(source * alpha, alpha);
}
#endif
#endif

#endif
