#version 450
layout(location=0) out vec4 out_color;
layout(set=1,binding=0,std140) uniform Model {
    mat4 model, rotation;
    vec4 tint, specular;
} object;
void main() { out_color=object.tint; }
