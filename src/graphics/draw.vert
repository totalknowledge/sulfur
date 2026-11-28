#version 450

#ifdef SULFUR_GEOMETRY
layout(location = 0) in vec3 position;
layout(location = 1) in vec4 vertex_color;
layout(location = 0) out vec4 interpolated_color;
#ifdef SULFUR_TEXTURE
layout(location = 2) in vec2 vertex_texcoord;
layout(location = 1) out vec2 interpolated_texcoord;
#endif
layout(push_constant) uniform Parameters {
    vec4 uniform_color;
    vec4 clip;
    mat4 transform;
    uint srgb_attachment;
#ifdef SULFUR_TEXTURE
    vec4 region;
#endif
} parameters;

void main()
{
    gl_Position = parameters.transform * vec4(position, 1.0);
    gl_PointSize = 1.0;
    interpolated_color = vertex_color * parameters.uniform_color;
#ifdef SULFUR_TEXTURE
    interpolated_texcoord = vertex_texcoord;
#endif
}
#else
void main()
{
    vec2 positions[3] = vec2[3](vec2(-1.0, -1.0), vec2(3.0, -1.0),
                                vec2(-1.0, 3.0));
    gl_Position = vec4(positions[gl_VertexIndex], 0.0, 1.0);
}
#endif
