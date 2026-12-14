#version 450
layout(location=0) in vec3 in_position;
layout(location=1) in vec3 in_normal;
layout(location=2) in vec2 in_uv;
layout(location=0) out vec3 world_position;
layout(location=1) out vec3 world_normal;
layout(location=2) out vec2 uv;
layout(location=3) out vec4 sun_position;
layout(location=4) out vec4 spot_position;
layout(set=0,binding=0,std140) uniform Scene {
    mat4 view_projection;
    mat4 sun_view_projection, spot_view_projection;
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
    uv=in_uv;
    sun_position=scene.sun_view_projection*world;
    spot_position=scene.spot_view_projection*world;
    gl_Position=scene.view_projection*world;
}
