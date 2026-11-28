#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 0) out vec4 vertex_color;

layout(push_constant) uniform Parameters {
    vec4 tint;
    vec4 offset;
} parameters;

void main()
{
    gl_Position = vec4(position.xy * 0.65 + parameters.offset.xy,
                       position.z, 1.0);
    vertex_color = color * parameters.tint;
}
