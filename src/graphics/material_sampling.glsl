uint material_uv_index(uint slot)
{
#ifdef SULFUR_OPTICAL_COMPACT
    if (slot >= 17u) return slot - 8u;
#endif
    return slot;
}

vec2 map_dx[MATERIAL_UV_COUNT], map_dy[MATERIAL_UV_COUNT];

vec4 material_sample(sampler2D map, uint slot, uvec2 maps, vec2 uv)
{
    uint map_bit = 1u << slot;
    if ((maps.x & map_bit) == 0u) {
        return vec4(1.0);
    }
    uint index = material_uv_index(slot);
    vec4 sample_color = textureGrad(map, uv, map_dx[index], map_dy[index]);
    if ((maps.y & map_bit) != 0u) {
        sample_color.rgb = sample_color.a > 0.0 ? sample_color.rgb / sample_color.a : vec3(0.0);
    }
    return sample_color;
}

vec3 material_unit(vec3 direction)
{
    float magnitude = max(abs(direction.x), max(abs(direction.y), abs(direction.z)));
    return magnitude > 0.0 && !any(isinf(direction)) && !any(isnan(direction))
        ? normalize(direction / magnitude) : vec3(0.0);
}

vec2 material_uv(vec4 transform, bool flip_v)
{
    vec2 uv = surface_uv * transform.xy + transform.zw;
    return flip_v ? vec2(uv.x, 1.0 - uv.y) : uv;
}

vec2 material_binding_uv(uint slot)
{
    uint index = material_uv_index(slot);
    vec4 uv = binding_uv[index / 2u];
    return (index & 1u) == 0u ? uv.xy : uv.zw;
}

vec2 material_map_uv(uint base, uint extra, uint slot, uint flags)
{
    if (extra != 0u) {
        vec4 m = material[extra + 1u + 3u*slot];
        vec4 binding = material[extra + 3u + 3u*slot];
        #ifdef SULFUR_PACKED_MAPS
        vec2 input_uv = binding.z != 0.0 ? material_binding_uv(uint(binding.z) - 1u) : surface_uv;
#else
        vec2 input_uv = binding.z != 0.0 ? material_binding_uv(slot) : surface_uv;
#endif
        vec2 uv = input_uv * m.xy + input_uv.yx * binding.xy + m.zw;
        bool flip = slot < 9u ? (flags & (32u << slot)) != 0u : binding.w != 0.0;
        return flip ? vec2(uv.x, 1.0 - uv.y) : uv;
    }
    if (slot == 0u) return material_uv(material[base + 13u], (flags & 4u) != 0u);
    if (slot == 4u) return material_uv(material[base + 14u], (flags & 8u) != 0u);
#ifdef SULFUR_LIGHTING
    if (slot == 1u || slot >= 5u) {
        uint row = slot == 1u ? 15u : 11u + slot;
        return material_uv(material[base+row], (flags & (32u<<slot)) != 0u);
    }
#endif
    return surface_uv;
}

vec2 map_uv(uint base, uint extra, uint slot, uint flags)
{
    vec2 uv = material_map_uv(base, extra, slot, flags);
    return uv * instance_uv.xy + instance_uv.zw;
}

vec4 map_sample(sampler2D image, uint slot, uint extra, uvec2 maps, vec2 uv)
{
    if (extra != 0u && (maps.x & (1u<<slot)) != 0u) {
        bvec2 nearest = greaterThan(material[extra + 2u + 3u*slot].zw, vec2(0.0));
        if (any(nearest)) {
            vec2 size = vec2(textureSize(image,0));
            uv = mix(uv,(floor(uv*size)+0.5)/size,nearest);
        }
    }
    return material_sample(image,slot,maps,uv);
}

vec3 map_color(sampler2D image, uint slot, uint base, uint extra, uvec4 flags)
{
    if ((flags.x & (1u<<slot)) == 0u) return vec3(1);
    vec3 rgb = map_sample(image,slot,extra,flags.xy,map_uv(base,extra,slot,flags.w)).rgb;
    if (extra != 0u) {
        vec2 range = material[extra + 2u + 3u*slot].xy;
        return max(vec3(0), range.x + range.y*rgb);
    }
    return rgb;
}

float material_scalar(vec4 value, uint channel)
{
    return channel == 0u ? dot(value.rgb, vec3(0.2126, 0.7152, 0.0722)) : value[channel - 1u];
}

float map_scalar(float scalar, uint slot, uint extra)
{
    if (extra == 0u) return scalar;
    vec2 range = material[extra + 2u + 3u*slot].xy;
    return range.x + range.y*scalar;
}

#ifdef SULFUR_MATERIAL_TRADITIONAL
float map_factor(sampler2D image, uint base, uint extra, uint slot, uvec4 flags, uint channel)
{
    if ((flags.x & (1u<<slot)) == 0u) return 1.0;
    vec4 sample_value = map_sample(image,slot,extra,flags.xy,map_uv(base,extra,slot,flags.w));
    return clamp(map_scalar(material_scalar(sample_value,channel),slot,extra),0.0,1.0);
}

bool material_tangent_frame(vec3 normal, vec2 uv, uint slot, uint extra, uint flags, bool authored,
    out vec3 tangent, out vec3 bitangent)
{
    if (authored && world_tangent.w != 0.0) {
        tangent = material_unit(world_tangent.xyz - normal * dot(normal, world_tangent.xyz));
        bitangent = cross(normal, tangent) * sign(world_tangent.w);
        if (extra != 0u && slot < MATERIAL_UV_COUNT) {
            vec2 diagonal = material[extra + 1u + 3u * slot].xy;
            vec4 binding = material[extra + 3u + 3u * slot];
            vec2 cross_uv = binding.xy;
            bool flip = slot < 9u ? (flags & (32u << slot)) != 0u : binding.w != 0.0;
            if (flip) {
                diagonal.y = -diagonal.y;
                cross_uv.y = -cross_uv.y;
            }
            float determinant = diagonal.x * diagonal.y - cross_uv.x * cross_uv.y;
            if (determinant == 0.0) {
                return false;
            }
            vec3 transformed = (tangent * diagonal.y - bitangent * cross_uv.y) * sign(determinant);
            bitangent = (bitangent * diagonal.x - tangent * cross_uv.x) * sign(determinant);
            tangent = transformed;
        }
    } else {
        vec3 dx = dFdx(world_position);
        vec3 dy = dFdy(world_position);
        vec2 du = dFdx(uv);
        vec2 dv = dFdy(uv);
        float determinant = du.x * dv.y - du.y * dv.x;
        float uv_scale = length(du) * length(dv);
        if (!(abs(determinant) > 1e-5 * uv_scale) || isinf(uv_scale)) {
            return false;
        }
        tangent = (dx * dv.y - dy * du.y) * sign(determinant);
        bitangent = (dy * du.x - dx * dv.x) * sign(determinant);
    }
    tangent = material_unit(tangent - normal * dot(normal, tangent));
    float handedness = dot(cross(normal, tangent), material_unit(bitangent));
    if (!(abs(handedness) > 1e-5)) {
        return false;
    }
    bitangent = cross(normal, tangent) * sign(handedness);
    return true;
}

vec3 material_normal(vec3 normal, vec2 uv, vec3 sample_normal, float strength,
    uint slot, uint extra, uint flags, bool authored)
{
    vec3 tangent, bitangent;
    if (strength == 0.0 || !material_tangent_frame(normal, uv, slot, extra, flags, authored, tangent, bitangent)) {
        return normal;
    }
    vec3 n = sample_normal * 2.0 - 1.0;
    n = material_unit(vec3(n.xy * strength, n.z));
    return dot(n, n) > 0.0
        ? material_unit(tangent * n.x + bitangent * n.y + normal * n.z)
        : normal;
}

#endif

#ifdef SULFUR_PACKED_MAPS
layout(std430, set = 0, binding = 25) readonly buffer PackedMaterial {
    vec4 packed_texels[];
};

ivec2 material_texel_address(ivec2 pixel, ivec2 size, uvec2 wrap)
{
    ivec2 repeated = (pixel % size + size) % size;
    ivec2 period = 2 * size;
    ivec2 mirrored = (pixel % period + period) % period;
    return mix(mix(clamp(pixel, ivec2(0), size - 1), repeated, equal(wrap, uvec2(0))),
        min(mirrored, period - 1 - mirrored), equal(wrap, uvec2(1)));
}

vec4 packed_material_fetch(uint first, ivec2 size, ivec2 pixel, uvec2 wrap)
{
    ivec2 p = material_texel_address(pixel, size, wrap);
    return packed_texels[first + uint(p.y * size.x + p.x)];
}

vec4 packed_material_level(uvec4 source, uint level, vec2 uv, uvec2 wrap, bool linear_filter)
{
    uint offset = source.x;
    uvec2 size = source.yz;
    for (uint i = 0u; i < level; ++i) {
        offset += size.x * size.y;
        size = max(size / 2u, uvec2(1u));
    }
    vec2 coordinate = uv * vec2(size) - (linear_filter ? 0.5 : 0.0);
    ivec2 position = ivec2(floor(coordinate));
    ivec2 dimensions = ivec2(size);
    vec4 a = packed_material_fetch(offset, dimensions, position, wrap);
    if (!linear_filter) return a;
    vec2 weight = fract(coordinate);
    vec4 b = packed_material_fetch(offset, dimensions, position + ivec2(1,0), wrap);
    vec4 c = packed_material_fetch(offset, dimensions, position + ivec2(0,1), wrap);
    vec4 d = packed_material_fetch(offset, dimensions, position + ivec2(1,1), wrap);
    return mix(mix(a,b,weight.x), mix(c,d,weight.x), weight.y);
}

vec4 map_sample(uint image, uint slot, uint extra, uvec2 maps, vec2 uv)
{
    if ((maps.x & (1u << slot)) == 0u) return vec4(1.0);
    uint address = parameters.packed_material_offset + 2u * image;
    uvec4 source = floatBitsToUint(material[address]);
    vec4 settings = material[address + 1u];
    uvec2 mode = uvec2(settings.xy);
    uint flags = mode.x;
    uvec2 wrap = uvec2((flags >> 3u) & 3u, (flags >> 5u) & 3u);
    uv = mix(clamp(uv, vec2(0.0), vec2(1.0)), mod(uv, vec2(2.0)), lessThan(wrap, uvec2(2)));
    if (extra != 0u) {
        bvec2 nearest = greaterThan(material[extra + 2u + 3u * slot].zw, vec2(0.0));
        vec2 size = vec2(source.yz);
        uv = mix(uv, (floor(uv * size) + 0.5) / size, nearest);
    }
    vec2 size = vec2(source.yz);
    float rho = max(length(map_dx[slot] * size), length(map_dy[slot] * size));
    float lod = clamp(log2(max(rho, 1e-30)), settings.z, settings.w);
    bool linear_filter = (flags & (lod <= 0.0 ? 1u : 2u)) != 0u;
    lod = clamp(lod, 0.0, float(source.w - 1u));
    bool blend_mips = (flags & 4u) != 0u;
    uint first = uint(blend_mips ? floor(lod) : floor(lod + 0.5));
    vec4 value = packed_material_level(source, first, uv, wrap, linear_filter);
    if (blend_mips && first + 1u < source.w) {
        value = mix(value, packed_material_level(source, first + 1u, uv, wrap, linear_filter), fract(lod));
    }
    if ((maps.y & (1u << slot)) != 0u) value.rgb = value.a > 0.0 ? value.rgb / value.a : vec3(0.0);
    return value;
}

vec3 map_color(uint image, uint slot, uint base, uint extra, uvec4 flags)
{
    if ((flags.x & (1u << slot)) == 0u) return vec3(1.0);
    vec3 rgb = map_sample(image, slot, extra, flags.xy, map_uv(base, extra, slot, flags.w)).rgb;
    vec2 range = material[extra + 2u + 3u * slot].xy;
    return max(vec3(0.0), range.x + range.y * rgb);
}

float map_factor(uint image, uint base, uint extra, uint slot, uvec4 flags, uint channel)
{
    if ((flags.x & (1u << slot)) == 0u) return 1.0;
    vec4 value = map_sample(image, slot, extra, flags.xy, map_uv(base, extra, slot, flags.w));
    return clamp(map_scalar(material_scalar(value, channel), slot, extra), 0.0, 1.0);
}
#endif
