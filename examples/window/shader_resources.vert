#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 0) out vec4 vertex_color;
layout(set = 0, binding = 0, std140) uniform Instances { vec4 offsets[2]; };
layout(push_constant) uniform Parameters {
    mat4 transform;
    vec4 tint;
    vec4 viewport;
    vec4 parameters;
    uvec4 metadata;
} draw;

void main()
{
    gl_Position = draw.transform * (vec4(position, 1.0) + offsets[gl_InstanceIndex]);
    vertex_color = color * draw.tint;
}
