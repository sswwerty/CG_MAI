#version 450
layout(location=0) in vec3 in_position;
layout(set=0,binding=0,std140) uniform Light { mat4 view_projection; } light;
layout(set=1,binding=0,std140) uniform Model { mat4 model; } object;
void main() {
    gl_Position=light.view_projection*object.model*vec4(in_position,1);
}
