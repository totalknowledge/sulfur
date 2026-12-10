#version 450

layout(set = 0, binding = 0) uniform sampler2D scene_color;
layout(set = 0, binding = 1) uniform sampler2D scene_depth;
layout(set = 0, binding = 2) uniform sampler2D occlusion;
layout(set = 0, binding = 3) uniform sampler2D bloom;
layout(set = 0, binding = 4) uniform sampler2D grading_lut;

layout(push_constant) uniform PostParameters {
    mat4 matrix;
    vec4 mapping;
    vec4 frame;
    vec4 params;
    uint mode;
    uint flags;
    float exposure_ev;
    uint tone_map;
} pc;

layout(location = 0) out vec4 output_color;

const float PI = 3.14159265358979;

vec3 srgb_to_linear(vec3 c)
{
    c = clamp(c, vec3(0.0), vec3(1.0));
    return mix(c / 12.92, pow((c + vec3(0.055)) / 1.055, vec3(2.4)), step(vec3(0.04045), c));
}

vec3 linear_to_srgb(vec3 c)
{
    c = clamp(c, vec3(0.0), vec3(1.0));
    return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - vec3(0.055), step(vec3(0.0031308), c));
}

vec3 tone_map(vec3 color, float exposure_ev, uint mode)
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

/* Output pixel (in target pixels) to scene capture texel, accounting for capture padding and scale. */
vec2 capture_texel(vec2 pixel)
{
    vec2 center = 0.5 * pc.frame.zw;
    return (pixel - center) * pc.mapping.z + center + pc.mapping.xy;
}

float scene_depth_at(vec2 pixel)
{
    ivec2 size = textureSize(scene_depth, 0);
    ivec2 texel = clamp(ivec2(capture_texel(pixel)), ivec2(0), size - 1);
    return texelFetch(scene_depth, texel, 0).r;
}

vec3 view_position(vec2 pixel, float depth)
{
    vec2 ndc = pixel / pc.frame.zw * 2.0 - 1.0;
    vec4 position = vec4(ndc, depth, 1.0) * pc.matrix;
    return position.xyz / position.w;
}

float occlusion_term(vec2 pixel)
{
    float depth = scene_depth_at(pixel);
    if (depth >= 1.0) {
        return 1.0;
    }
    vec3 center = view_position(pixel, depth);
    vec3 right = view_position(pixel + vec2(1.0, 0.0), scene_depth_at(pixel + vec2(1.0, 0.0)));
    vec3 left = view_position(pixel - vec2(1.0, 0.0), scene_depth_at(pixel - vec2(1.0, 0.0)));
    vec3 down = view_position(pixel + vec2(0.0, 1.0), scene_depth_at(pixel + vec2(0.0, 1.0)));
    vec3 up = view_position(pixel - vec2(0.0, 1.0), scene_depth_at(pixel - vec2(0.0, 1.0)));
    vec3 dx = abs(right.z - center.z) < abs(center.z - left.z) ? right - center : center - left;
    vec3 dy = abs(down.z - center.z) < abs(center.z - up.z) ? down - center : center - up;
    vec3 normal = cross(dy, dx);
    if (dot(normal, normal) < 1e-20) {
        return 1.0;
    }
    normal = normalize(normal);
    bool perspective = (pc.flags & 1u) != 0u;
    vec3 toward_eye = view_position(pixel, depth * 0.5) - center;
    if (dot(normal, toward_eye) < 0.0) {
        normal = -normal;
    }
    float radius = pc.params.x;
    float intensity = pc.params.y;
    float bias = pc.params.z;
    float pixels = pc.params.w * radius / (perspective ? max(abs(center.z), 1e-4) : 1.0);
    if (pixels < 1.0) {
        return 1.0;
    }
    uint samples = (pc.mode >> 8u) & 0xffu;
    float jitter = fract(52.9829189 * fract(dot(floor(pixel), vec2(0.06711056, 0.00583715)))) * 2.0 * PI;
    float sum = 0.0;
    for (uint i = 0u; i < 32u; ++i) {
        if (i >= samples) {
            break;
        }
        float t = (float(i) + 0.5) / float(samples);
        float angle = t * 7.0 * 2.0 * PI + jitter;
        vec2 sample_pixel = pixel + vec2(cos(angle), sin(angle)) * t * pixels;
        if (any(lessThan(sample_pixel, vec2(0.0))) || any(greaterThanEqual(sample_pixel, pc.frame.zw))) {
            continue;
        }
        float sample_depth = scene_depth_at(sample_pixel);
        if (sample_depth >= 1.0) {
            continue;
        }
        vec3 v = view_position(sample_pixel, sample_depth) - center;
        float vv = dot(v, v);
        float falloff = max(1.0 - vv / (radius * radius), 0.0);
        sum += falloff * max(dot(v, normal) - bias, 0.0) * inversesqrt(vv + 1e-4 * radius * radius);
    }
    return clamp(1.0 - 2.0 * intensity * sum / float(samples), 0.0, 1.0);
}

float view_depth(vec2 pixel)
{
    return view_position(pixel, scene_depth_at(pixel)).z;
}

vec4 blur(vec2 pixel)
{
    bool bloom_source = (pc.flags & 2u) != 0u;
    bool depth_aware = (pc.flags & 4u) != 0u;
    vec2 step_size = pc.params.xy;
    float spread = max(pc.params.z, 1e-3);
    float center_depth = depth_aware ? view_depth(pixel) : 0.0;
    float tolerance = max(pc.params.w * 0.5, 1e-4);
    vec4 total = vec4(0.0);
    float weights = 0.0;
    for (int i = -12; i <= 12; ++i) {
        float offset = float(i);
        if (abs(offset) > ceil(3.0 * spread)) {
            continue;
        }
        vec2 at = pixel + step_size * offset;
        float weight = exp(-0.5 * offset * offset / (spread * spread));
        if (depth_aware) {
            float difference = (view_depth(at) - center_depth) / tolerance;
            weight /= 1.0 + difference * difference;
        }
        vec2 uv = at / pc.frame.xy;
        total += weight * (bloom_source ? textureLod(bloom, uv, 0.0) : textureLod(occlusion, uv, 0.0));
        weights += weight;
    }
    return total / max(weights, 1e-6);
}

vec4 bright_pass(vec2 pixel)
{
    vec2 full = pixel * 2.0;
    vec4 color = vec4(0.0);
    vec2 size = vec2(textureSize(scene_color, 0));
    for (int y = 0; y < 2; ++y) {
        for (int x = 0; x < 2; ++x) {
            vec2 at = capture_texel(full - vec2(0.5) + vec2(x, y));
            color += textureLod(scene_color, at / size, 0.0);
        }
    }
    color *= 0.25;
    vec3 straight = color.a > 1e-6 ? color.rgb / color.a : vec3(0.0);
    float brightness = max(straight.r, max(straight.g, straight.b)) * exp2(pc.exposure_ev);
    float threshold = pc.params.x;
    float knee = pc.params.y;
    float soft = clamp(brightness - threshold + knee, 0.0, 2.0 * knee);
    soft = soft * soft / (4.0 * knee + 1e-5);
    float contribution = max(soft, brightness - threshold) / max(brightness, 1e-5);
    return vec4(color.rgb * contribution, 1.0);
}

vec3 apply_lut(vec3 encoded)
{
    vec2 texel = vec2(textureSize(grading_lut, 0));
    float size = texel.y;
    vec3 scaled = clamp(encoded, 0.0, 1.0) * (size - 1.0);
    float slice = floor(scaled.b);
    float next = min(slice + 1.0, size - 1.0);
    vec2 low = vec2(slice * size + scaled.r + 0.5, scaled.g + 0.5) / texel;
    vec2 high = vec2(next * size + scaled.r + 0.5, scaled.g + 0.5) / texel;
    return mix(textureLod(grading_lut, low, 0.0).rgb, textureLod(grading_lut, high, 0.0).rgb, scaled.b - slice);
}

vec4 final_color(vec2 pixel)
{
    vec4 color = textureLod(scene_color, capture_texel(pixel) / vec2(textureSize(scene_color, 0)), 0.0);
    vec2 uv = pixel / pc.frame.zw;
    if ((pc.flags & 2u) != 0u) {
        color.rgb *= textureLod(occlusion, uv, 0.0).r;
    }
    if ((pc.flags & 4u) != 0u) {
        vec3 glow = textureLod(bloom, uv, 0.0).rgb * pc.matrix[1].x;
        color.rgb += glow;
        color.a = max(color.a, clamp(max(glow.r, max(glow.g, glow.b)), 0.0, 1.0));
    }
    vec3 straight = color.a > 1e-6 ? color.rgb / color.a : vec3(0.0);
    bool hdr = (pc.flags & 32u) != 0u;
    vec3 display = hdr ? straight : min(tone_map(straight, pc.exposure_ev, pc.tone_map), vec3(1.0));
    if ((pc.flags & 16u) != 0u) {
        vec3 encoded = linear_to_srgb(display);
        encoded = (encoded - 0.5) * pc.params.x + 0.5;
        float luma = dot(encoded, vec3(0.2126, 0.7152, 0.0722));
        encoded = mix(vec3(luma), encoded, pc.params.y);
        encoded = clamp(encoded * pc.params.z * pc.matrix[0].rgb, 0.0, 1.0);
        if ((pc.flags & 8u) != 0u) {
            encoded = mix(encoded, apply_lut(encoded), pc.params.w);
        }
        display = srgb_to_linear(encoded);
    }
    bool srgb_attachment = (pc.flags & 1u) != 0u;
    vec3 encoded_output = hdr || srgb_attachment ? display : linear_to_srgb(display);
    return vec4(encoded_output * color.a, color.a);
}

void main()
{
    vec2 pixel = gl_FragCoord.xy;
    uint mode = pc.mode & 0xffu;
    if (mode == 0u) {
        output_color = vec4(occlusion_term(pixel), 0.0, 0.0, 1.0);
    } else if (mode == 1u) {
        output_color = blur(pixel);
    } else if (mode == 2u) {
        output_color = bright_pass(pixel);
    } else {
        output_color = final_color(pixel);
    }
}
