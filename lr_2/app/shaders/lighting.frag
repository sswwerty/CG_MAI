#version 450
layout(location=0) in vec3 world_position;
layout(location=1) in vec3 world_normal;
layout(location=2) in vec3 vertex_color;
layout(location=0) out vec4 out_color;
layout(set=0,binding=0,std140) uniform Scene {
    mat4 view_projection;
    vec4 camera, ambient, direction, directional_color;
    uvec4 counts;
} scene;
layout(set=1,binding=0,std140) uniform Model {
    mat4 model, rotation;
    vec4 albedo, specular;
} object;
struct PointLight { vec4 position; vec4 color; };
struct SpotLight { vec4 position; vec4 direction; vec4 color; vec4 angles; };
layout(set=0,binding=1,std430) readonly buffer Points { PointLight points[]; };
layout(set=0,binding=2,std430) readonly buffer Spots { SpotLight spots[]; };
vec3 safe_normalize(vec3 v) { return v*inversesqrt(max(dot(v,v),1e-12)); }
vec3 direction_or_default(vec3 v) { return dot(v,v)>1e-10 ? normalize(v):vec3(0,0,1); }
vec3 blinn_phong(vec3 N,vec3 V,vec3 L,vec3 radiance,vec3 albedo) {
    float diffuse=max(dot(N,L),0);
    vec3 H=safe_normalize(L+V);
    float highlight=diffuse>0 ? pow(max(dot(N,H),0),object.specular.w):0;
    return radiance*(albedo*diffuse+object.specular.rgb*highlight);
}
void main() {
    vec3 N=safe_normalize(world_normal);
    vec3 V=safe_normalize(scene.camera.xyz-world_position);
    vec3 albedo=object.albedo.rgb*mix(vec3(1),vertex_color,object.albedo.a);
    vec3 color=albedo*scene.ambient.rgb*scene.ambient.a;
    color+=blinn_phong(N,V,-direction_or_default(scene.direction.xyz),
        scene.directional_color.rgb*scene.directional_color.a,albedo);
    for(uint i=0;i<scene.counts.x;++i) {
        vec3 delta=points[i].position.xyz-world_position;
        // Защита от особенности в самой точке источника; вне её — строго 1/r^2.
        float distance_squared=max(dot(delta,delta),1e-4);
        color+=blinn_phong(N,V,safe_normalize(delta),
            points[i].color.rgb*points[i].color.a/distance_squared,albedo);
    }
    for(uint i=0;i<scene.counts.y;++i) {
        vec3 delta=spots[i].position.xyz-world_position;
        vec3 L=safe_normalize(delta);
        float cosine=dot(-L,direction_or_default(spots[i].direction.xyz));
        float inner=cos(radians(spots[i].angles.x));
        float outer=cos(radians(spots[i].angles.y));
        float cone=inner-outer>1e-6 ? smoothstep(outer,inner,cosine):step(outer,cosine);
        color+=blinn_phong(N,V,L,spots[i].color.rgb*spots[i].color.a*
            cone/max(dot(delta,delta),1e-4),albedo);
    }
    out_color=vec4(color,1);
}
