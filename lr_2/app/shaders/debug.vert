#version 450
layout(location=0) in vec3 in_position;
layout(set=0,binding=0,std140) uniform Scene { mat4 view_projection; } scene;
layout(push_constant) uniform Debug { mat4 model; vec4 color; } debug;
void main() { gl_Position=scene.view_projection*debug.model*vec4(in_position,1); }
