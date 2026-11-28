#version 450

layout(location = 0) in vec4 vertex_color;
layout(location = 0) out vec4 output_color;

void main()
{
    output_color = vec4(vertex_color.rgb * vertex_color.a, vertex_color.a);
}
