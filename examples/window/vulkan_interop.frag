#version 450

#ifdef SULFUR_MANAGED_POST
layout(set = 0, binding = 0) uniform sampler2D source_frame;
layout(set = 1, binding = 0) uniform sampler2D gain_map;
layout(location = 0) out vec4 output_color;
layout(push_constant) uniform Parameters {
    mat4 transform;
    vec4 tint;
    vec4 viewport;
    vec4 parameters;
    uvec4 metadata;
} draw;

void main()
{
    vec2 uv = (gl_FragCoord.xy - draw.viewport.xy) / draw.viewport.zw;
    vec4 source = texture(source_frame, uv);
    vec3 gain = texture(gain_map, uv).rgb;
    output_color = vec4(source.gbr * gain, source.a);
}
#else
layout(location = 0) in vec4 vertex_color;
layout(location = 0) out vec4 output_color;

void main()
{
    output_color = vec4(vertex_color.rgb * vertex_color.a, vertex_color.a);
}
#endif
