#version 450

layout(location = 0) in vec3 position;
layout(location = 1) in vec4 color;
layout(location = 0) out vec4 vertex_color;

#ifdef SULFUR_MANAGED_GEOMETRY
layout(push_constant) uniform Parameters {
    mat4 transform;
    vec4 tint;
    vec4 viewport;
    vec4 parameters;
    uvec4 metadata;
} draw;

void main()
{
    gl_Position = draw.transform * vec4(position + vec3(draw.parameters.x, 0.0, 0.0), 1.0);
    vertex_color = color * draw.tint;
}
#else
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
#endif
