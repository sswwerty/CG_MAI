#version 450
layout(location=0) out vec4 out_color;
layout(push_constant) uniform Debug { mat4 model; vec4 color; } debug;
void main() { out_color=debug.color; }
