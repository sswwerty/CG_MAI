#version 450
layout(location=0) in vec3 world_position;
layout(location=1) in vec3 world_normal;
layout(location=2) in vec2 uv;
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
layout(set=1,binding=1) uniform sampler2D albedo_texture;
layout(set=1,binding=2) uniform sampler2D specular_texture;
layout(set=1,binding=3) uniform sampler2D emissive_texture;
layout(push_constant) uniform Sampling {
    uint flags;
    float time;
    float uv_scale;
    float effect_strength;
    float emissive_strength;
    uint display_mode;
    vec2 padding;
} sampling;
struct PointLight { vec4 position; vec4 color; };
struct SpotLight { vec4 position; vec4 direction; vec4 color; vec4 angles; };
layout(set=0,binding=1,std430) readonly buffer Points { PointLight points[]; };
layout(set=0,binding=2,std430) readonly buffer Spots { SpotLight spots[]; };
vec3 safe_normalize(vec3 v) { return v*inversesqrt(max(dot(v,v),1e-12)); }
vec3 direction_or_default(vec3 v) { return dot(v,v)>1e-10 ? normalize(v):vec3(0,0,1); }
// Veekay uses a UNORM swapchain with SRGB_NONLINEAR presentation, so encode explicitly.
vec3 display_color(vec3 linear_color) {
    vec3 x=max(linear_color,vec3(0));
    return mix(12.92*x,1.055*pow(x,vec3(1.0/2.4))-.055,greaterThan(x,vec3(.0031308)));
}
vec3 blinn_phong(vec3 N,vec3 V,vec3 L,vec3 radiance,vec3 albedo,vec3 specular_mask) {
    float diffuse=max(dot(N,L),0);
    vec3 H=safe_normalize(L+V);
    float highlight=diffuse>0 ? pow(max(dot(N,H),0),object.specular.w):0;
    return radiance*(albedo*diffuse+object.specular.rgb*specular_mask*highlight);
}
void main() {
    vec3 N=safe_normalize(world_normal);
    vec3 V=safe_normalize(scene.camera.xyz-world_position);
    vec2 texcoord=uv*sampling.uv_scale;
    vec3 albedo_texel=texture(albedo_texture,texcoord).rgb;
    // Two samples of the SAME image, at independent time-dependent coordinates.
    // The switch and all effect parameters come from push constants, not the UBO.
    if((sampling.flags&1u)!=0u) {
        float t=sampling.time;
        vec2 distortion=.04*sin(texcoord.yx*12.0+vec2(t,-t*1.3));
        vec2 uv_a=texcoord+vec2(.10*t,.04*t)+distortion;
        vec2 uv_b=texcoord*1.7+vec2(-.07*t,.09*t)-distortion;
        vec3 first=texture(albedo_texture,uv_a).rgb;
        vec3 second=texture(albedo_texture,uv_b).rgb;
        float blend=.5+.25*sin(t);
        vec3 modulation=.72+.28*cos(vec3(0,2.1,4.2)+t);
        albedo_texel=mix(albedo_texel,mix(first,second,blend)*modulation,sampling.effect_strength);
    }
    vec3 albedo=object.albedo.rgb*albedo_texel;
    // Disabled maps contribute zero. Missing maps are bound to a real black 1x1 texture.
    vec3 specular_mask=(sampling.flags&2u)!=0u?texture(specular_texture,texcoord).rgb:vec3(0);
    vec3 emission=(sampling.flags&4u)!=0u?
        texture(emissive_texture,texcoord).rgb*sampling.emissive_strength:vec3(0);
    if(sampling.display_mode==1u) {out_color=vec4(display_color(albedo_texel),1);return;}
    if(sampling.display_mode==2u) {out_color=vec4(display_color(specular_mask),1);return;}
    if(sampling.display_mode==3u) {out_color=vec4(display_color(emission),1);return;}
    vec3 color=albedo*scene.ambient.rgb*scene.ambient.a;
    color+=blinn_phong(N,V,-direction_or_default(scene.direction.xyz),
        scene.directional_color.rgb*scene.directional_color.a,albedo,specular_mask);
    for(uint i=0;i<scene.counts.x;++i) {
        vec3 delta=points[i].position.xyz-world_position;
        // Защита от особенности в самой точке источника; вне её — строго 1/r^2.
        float distance_squared=max(dot(delta,delta),1e-4);
        color+=blinn_phong(N,V,safe_normalize(delta),
            points[i].color.rgb*points[i].color.a/distance_squared,albedo,specular_mask);
    }
    for(uint i=0;i<scene.counts.y;++i) {
        vec3 delta=spots[i].position.xyz-world_position;
        vec3 L=safe_normalize(delta);
        float cosine=dot(-L,direction_or_default(spots[i].direction.xyz));
        float inner=cos(radians(spots[i].angles.x));
        float outer=cos(radians(spots[i].angles.y));
        float cone=inner-outer>1e-6 ? smoothstep(outer,inner,cosine):step(outer,cosine);
        color+=blinn_phong(N,V,L,spots[i].color.rgb*spots[i].color.a*
            cone/max(dot(delta,delta),1e-4),albedo,specular_mask);
    }
    // Emission bypasses Blinn-Phong and remains visible when every light is off.
    out_color=vec4(display_color(color+emission),1);
}
