#version 450
layout(location=0) in vec3 in_position;
layout(set=0,binding=0,std140) uniform Scene { mat4 view_projection; } scene;
layout(set=1,binding=0,std140) uniform Model {
    mat4 model, rotation;
    vec4 tint, specular;
} object;
void main() { gl_Position=scene.view_projection*object.model*vec4(in_position,1); }
