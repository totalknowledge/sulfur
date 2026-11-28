#version 450

#ifdef SULFUR_GEOMETRY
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
        vec3 low = color / 12.92;
        vec3 high = pow((color + vec3(0.055)) / 1.055, vec3(2.4));
        color = mix(low, high, step(vec3(0.04045), color));
    }
#ifdef SULFUR_TEXTURE
    vec2 texel = 0.5 / vec2(textureSize(image_sampler, 0));
    vec2 uv = clamp(parameters.region.xy + interpolated_texcoord *
                    parameters.region.zw,
                    parameters.region.xy + texel,
                    parameters.region.xy + parameters.region.zw - texel);
    vec4 sampled = texture(image_sampler, uv);
    if (parameters.srgb_attachment == 0u) {
        vec3 straight = parameters.premultiplied != 0u && sampled.a > 0.0
            ? sampled.rgb / sampled.a : sampled.rgb;
        straight = clamp(straight, vec3(0.0), vec3(1.0));
        vec3 low = straight * 12.92;
        vec3 high = 1.055 * pow(straight, vec3(1.0 / 2.4)) - vec3(0.055);
        sampled.rgb = mix(low, high, step(vec3(0.0031308), straight));
        if (parameters.premultiplied != 0u) {
            sampled.rgb *= sampled.a;
        }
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
layout(push_constant) uniform Parameters {
    uint primitive_start;
    uint primitive_count;
    uint srgb_attachment;
} parameters;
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

float glyph_coverage(vec2 pixel, Primitive primitive)
{
    if (pixel.x < primitive.bounds.x - 1.0 ||
        pixel.y < primitive.bounds.y - 1.0 ||
        pixel.x > primitive.bounds.z + 1.0 ||
        pixel.y > primitive.bounds.w + 1.0) {
        return 0.0;
    }
    uint start = uint(primitive.detail.x);
    uint count = uint(primitive.detail.y);
    uint inside = 0u;
    for (uint sample_y = 0u; sample_y < 4u; ++sample_y) {
        for (uint sample_x = 0u; sample_x < 4u; ++sample_x) {
            vec2 point = floor(pixel) +
                (vec2(sample_x, sample_y) + vec2(0.5)) * 0.25;
            int winding = 0;
            for (uint i = start; i < start + count; ++i) {
                vec4 edge = edges[i];
                if ((edge.y <= point.y && edge.w > point.y) ||
                    (edge.w <= point.y && edge.y > point.y)) {
                    float crossing = edge.x + (point.y - edge.y) *
                        (edge.z - edge.x) / (edge.w - edge.y);
                    if (point.x < crossing) {
                        winding += edge.w > edge.y ? 1 : -1;
                    }
                }
            }
            if (primitive.extra.y > 0.5 ? (winding & 1) != 0 : winding != 0) {
                ++inside;
            }
        }
    }
    return float(inside) / 16.0;
}

void main()
{
    vec2 point = gl_FragCoord.xy;
    vec3 color = vec3(0.0);
    float total_alpha = 0.0;
    for (uint i = parameters.primitive_start;
         i < parameters.primitive_start + parameters.primitive_count; ++i) {
        Primitive primitive = primitives[i];
        if (point.x < primitive.clip.x || point.y < primitive.clip.y ||
            point.x >= primitive.clip.z || point.y >= primitive.clip.w) {
            continue;
        }
        uint kind = uint(primitive.extra.x);
        float coverage = 0.0;
        if (kind == 0u || kind == 1u) {
            coverage = rectangle_coverage(point, primitive.bounds,
                                          kind == 1u ? primitive.detail.x : 0.0);
        } else if (kind == 2u) {
            coverage = line_coverage(point, primitive.bounds, primitive.detail.x);
        } else if (kind == 4u) {
            coverage = ellipse_coverage(point, primitive.bounds);
        } else if (kind == 3u) {
            coverage = glyph_coverage(point, primitive);
        }
        float alpha = primitive.color.a * coverage;
        vec3 source = primitive.color.rgb;
        if (parameters.srgb_attachment != 0u) {
            vec3 low = source / 12.92;
            vec3 high = pow((source + vec3(0.055)) / 1.055, vec3(2.4));
            source = mix(low, high, step(vec3(0.04045), source));
        }
        color = source * alpha + color * (1.0 - alpha);
        total_alpha = alpha + total_alpha * (1.0 - alpha);
    }
    output_color = vec4(color, total_alpha);
}
#endif
