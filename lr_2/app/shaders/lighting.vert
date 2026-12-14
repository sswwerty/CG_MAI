#version 450
layout(location=0) in vec3 in_position;
layout(location=1) in vec3 in_normal;
layout(location=2) in vec3 in_color;
layout(location=0) out vec3 world_position;
layout(location=1) out vec3 world_normal;
layout(location=2) out vec3 vertex_color;
layout(set=0,binding=0,std140) uniform Scene {
    mat4 view_projection;
    vec4 camera, ambient, direction, directional_color;
    uvec4 counts;
} scene;
layout(set=1,binding=0,std140) uniform Model {
    mat4 model, rotation;
    vec4 albedo, specular;
} object;
void main() {
    vec4 world=object.model*vec4(in_position,1);
    world_position=world.xyz;
    // Обратная транспонированная матрица нужна и при неравномерном масштабе.
    world_normal=transpose(inverse(mat3(object.model)))*in_normal;
    vertex_color=in_color;
    gl_Position=scene.view_projection*world;
}
