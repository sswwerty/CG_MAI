#include <veekay/veekay.hpp>
#include <imgui.h>
#include <vulkan/vulkan_core.h>
#include <array>
#include <algorithm>
#include <string>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>
#include <vector>
#include <memory>
#include <iostream>
#include <filesystem>
#include "lodepng.h"
#include "shadows.hpp"

namespace {
constexpr float pi = 3.14159265358979323846f;
constexpr size_t object_count = 3;
constexpr size_t floor_index = 2;
float radians(float x) { return x * pi / 180.0f; }
void check(VkResult r, const char* message) { if (r != VK_SUCCESS) throw std::runtime_error(message); }

struct Vertex { veekay::vec3 position, normal; veekay::vec2 uv; };
struct SceneUniform {
    veekay::mat4 view_projection;
    veekay::mat4 sun_view_projection, spot_view_projection;
    veekay::vec4 camera, ambient, direction, directional_color;
    alignas(16) uint32_t counts[4]{};
};
struct PointLight { veekay::vec4 position{0, -1, -2, 1}, color{1, .7f, .4f, 5}; };
struct SpotLight {
    veekay::vec4 position{0, -2, -3, 1}, direction{0, .4f, 1, 0};
    veekay::vec4 color{.5f, .7f, 1, 12}, angles{15, 25, 0, 0};
};
// Only sampling controls use push constants. Model/material properties stay in the UBO.
struct SamplingPush {
    uint32_t flags; // bit 0: animated sampling, bit 1: specular map, bit 2: emissive map.
    float time, uv_scale, effect_strength;
    float emissive_strength;
    uint32_t display_mode; // 0: lit, 1: albedo, 2: specular, 3: emissive.
    float padding[2]{};
};
static_assert(sizeof(SamplingPush)==32 && offsetof(SamplingPush, display_mode)==20);
static_assert(sizeof(PointLight)==32 && sizeof(SpotLight)==64);
static_assert(offsetof(SceneUniform, counts)==256);
struct ModelUniform { veekay::mat4 model, rotation; veekay::vec4 tint, specular; };
static_assert(sizeof(SceneUniform) == 272);
static_assert(sizeof(ModelUniform) == 160);
struct Object {
    float position[3]{}, rotation[3]{}, scale[3]{1,1,1}, tint[3]{1,1,1};
    float specular[3]{1,1,1}, shininess=48;
    int material=0;
    bool animated_sampling=false, use_specular=true, use_emissive=true;
    float uv_scale=1, effect_strength=.55f, emissive_strength=1.2f;
};
struct Material {
    const char* name;
    const char* albedo_file;
    const char* specular_file;
    const char* emissive_file;
    veekay::graphics::Texture *albedo=nullptr, *specular=nullptr, *emissive=nullptr;
    VkDescriptorSet set=VK_NULL_HANDLE;
};
std::array<Material,4> materials{{
    {"Circuit", "circuit_albedo.png", "circuit_specular.png", "circuit_emissive.png"},
    {"Ceramic", "ceramic_albedo.png", "ceramic_specular.png", nullptr},
    {"Fabric (no extra maps)", "fabric_albedo.png", nullptr, nullptr},
    {"Lava", "lava_albedo.png", nullptr, "lava_emissive.png"}
}};
std::vector<std::unique_ptr<veekay::graphics::Texture>> textures;
std::vector<std::unique_ptr<veekay::graphics::Buffer>> geometry_staging;
veekay::graphics::Buffer* models_buffer=nullptr;
size_t model_stride=0;
size_t model_capacity=object_count;
VkSampler sampler=VK_NULL_HANDLE;
bool upload_finished=false;
bool play_texture=true, smoke_test=false, demo_test=false;
float texture_time=0, texture_speed=1;
int display_mode=0;
uint32_t test_frame=0;
std::array<Object, object_count> objects{};
veekay::graphics::Buffer *vertices = nullptr, *indices = nullptr, *scene_buffer = nullptr;
VkShaderModule vertex_shader = VK_NULL_HANDLE, fragment_shader = VK_NULL_HANDLE;
VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSetLayout scene_layout = VK_NULL_HANDLE, model_layout = VK_NULL_HANDLE;
VkDescriptorSet scene_set = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
VkPipeline pipeline = VK_NULL_HANDLE;
uint32_t index_count = 0;
veekay::graphics::Buffer *floor_vertices=nullptr, *floor_indices=nullptr;
uint32_t floor_index_count=6;
std::unique_ptr<shadow::Renderer> shadows;
bool sun_shadows=true, spot_shadows=true, soft_shadows=true;
float shadow_extent=6, depth_bias=1.25f, slope_bias=1.75f;
int shadow_spot=0;
void demo_preset(int preset);
veekay::vec3 safe_direction(veekay::vec3 d);
bool perspective = true, animate = false;
int selected = 0;
float fov = 60.0f, ortho_size = 2.2f;
float phase = 0.0f, speed = 1.0f;
float radius[3]{0.65f, 0.45f, 0.55f};
float frequency[3]{1.0f, 2.0f, 1.5f};
float spin[3]{45.0f, 70.0f, 25.0f};

// Мировые координаты согласованы с исходным проектом: камера смотрит вдоль +Z.
float camera_position[3]{0,-3.4f,-7.5f}, camera_rotation[3]{-24,0,0};
float ambient[4]{1,1,1,.08f}, light_direction[3]{.4f,.6f,1};
float directional_color[4]{1,1,1,.6f};
bool show_lights=false;
std::vector<PointLight> point_lights{PointLight{}};
std::vector<SpotLight> spot_lights{SpotLight{}};
veekay::graphics::Buffer *point_buffer=nullptr, *spot_buffer=nullptr, *cone_buffer=nullptr;
size_t point_capacity=0, spot_capacity=0;
uint32_t cone_count=0;
VkPipeline debug_pipeline=VK_NULL_HANDLE, line_pipeline=VK_NULL_HANDLE;
VkShaderModule debug_vertex=VK_NULL_HANDLE, debug_fragment=VK_NULL_HANDLE;

VkShaderModule load_shader(const char* path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file) throw std::runtime_error("Shader missing: build shaders and run from project root");
    const std::streamoff size = file.tellg();
    if (size <= 0 || size % 4 != 0) throw std::runtime_error("Invalid SPIR-V shader");
    std::vector<uint32_t> code(static_cast<size_t>(size) / 4);
    file.seekg(0);
    file.read(reinterpret_cast<char*>(code.data()), size);
    if (!file) throw std::runtime_error("Failed to read shader");
    VkShaderModuleCreateInfo info{.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
                                  .codeSize = static_cast<size_t>(size), .pCode = code.data()};
    VkShaderModule result = VK_NULL_HANDLE;
    check(vkCreateShaderModule(veekay::app.vk_device, &info, nullptr, &result), "Shader module creation failed");
    return result;
}

// The init command buffer is submitted once by Veekay. Keep staging alive until it finishes.
veekay::graphics::Buffer* upload_geometry(VkCommandBuffer cmd, size_t bytes,
    const void* data, VkBufferUsageFlags usage) {
    auto staging=std::make_unique<veekay::graphics::Buffer>(
        bytes,data,VK_BUFFER_USAGE_TRANSFER_SRC_BIT);
    auto* gpu=new veekay::graphics::Buffer(bytes,nullptr,usage|VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                         VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    const VkBufferCopy copy{0,0,bytes};
    vkCmdCopyBuffer(cmd,staging->buffer,gpu->buffer,1,&copy);
    const VkAccessFlags read_access=(usage&VK_BUFFER_USAGE_INDEX_BUFFER_BIT)
        ? VK_ACCESS_INDEX_READ_BIT : VK_ACCESS_VERTEX_ATTRIBUTE_READ_BIT;
    const VkBufferMemoryBarrier barrier{
        .sType=VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER,
        .srcAccessMask=VK_ACCESS_TRANSFER_WRITE_BIT,.dstAccessMask=read_access,
        .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
        .buffer=gpu->buffer,.offset=0,.size=bytes};
    vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_VERTEX_INPUT_BIT,
                         0,0,nullptr,1,&barrier,0,nullptr);
    geometry_staging.push_back(std::move(staging));
    return gpu;
}

veekay::graphics::Texture* load_texture(VkCommandBuffer cmd, const char* filename, bool srgb) {
    const auto path=std::filesystem::path(LR4_ASSET_DIR)/filename;
    std::vector<unsigned char> pixels;
    unsigned width=0,height=0;
    const unsigned error=lodepng::decode(pixels,width,height,path.string());
    if(error) throw std::runtime_error("Cannot decode "+path.string()+": "+lodepng_error_text(error));
    VkPhysicalDeviceProperties properties{};
    vkGetPhysicalDeviceProperties(veekay::app.vk_physical_device,&properties);
    if(!width || !height || width>properties.limits.maxImageDimension2D ||
       height>properties.limits.maxImageDimension2D)
        throw std::runtime_error("Unsupported texture dimensions: "+path.string());
    auto texture=std::make_unique<veekay::graphics::Texture>(cmd,width,height,
        srgb?VK_FORMAT_R8G8B8A8_SRGB:VK_FORMAT_R8G8B8A8_UNORM,pixels.data());
    auto* result=texture.get();
    textures.push_back(std::move(texture));
    return result;
}

void create_materials(VkCommandBuffer cmd) {
    auto* black=load_texture(cmd,"black.png",false);
    uint32_t max_mips=1;
    for(auto& material:materials) {
        material.albedo=load_texture(cmd,material.albedo_file,true);
        material.specular=material.specular_file?load_texture(cmd,material.specular_file,false):black;
        material.emissive=material.emissive_file?load_texture(cmd,material.emissive_file,true):black;
        max_mips=std::max(max_mips,material.albedo->mip_levels);
    }
    VkSamplerCreateInfo info{.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter=VK_FILTER_LINEAR,.minFilter=VK_FILTER_LINEAR,
        .mipmapMode=VK_SAMPLER_MIPMAP_MODE_LINEAR,
        .addressModeU=VK_SAMPLER_ADDRESS_MODE_REPEAT,.addressModeV=VK_SAMPLER_ADDRESS_MODE_REPEAT,
        .addressModeW=VK_SAMPLER_ADDRESS_MODE_REPEAT,.minLod=0,.maxLod=float(max_mips-1)};
    check(vkCreateSampler(veekay::app.vk_device,&info,nullptr,&sampler),"Sampler creation failed");
}

veekay::mat4 rotation_matrix(const float angles[3]) {
    return veekay::mat4::rotation({0,0,1}, radians(angles[2])) *
           veekay::mat4::rotation({0,1,0}, radians(angles[1])) *
           veekay::mat4::rotation({1,0,0}, radians(angles[0]));
}
std::array<veekay::mat4,2> shadow_matrices() {
    const veekay::vec3 target{0,.5f,0};
    const auto direction=safe_direction({light_direction[0],light_direction[1],light_direction[2]});
    const auto sun_eye=target-direction*12.0f;
    const auto sun=shadow::orthographic(shadow_extent,.1f,30)*shadow::look_at(sun_eye,target);
    const SpotLight& spot=spot_lights.empty()?SpotLight{}:spot_lights[static_cast<size_t>(shadow_spot)];
    const veekay::vec3 position{spot.position.x,spot.position.y,spot.position.z};
    const auto forward=safe_direction({spot.direction.x,spot.direction.y,spot.direction.z});
    const float outer=std::clamp(spot.angles.y,.5f,89.0f);
    const auto projection=veekay::mat4::projection(2*outer,1,.1f,30);
    return {sun,projection*shadow::look_at(position,position+forward)};
}
SceneUniform scene_data(const std::array<veekay::mat4,2>& light_matrices) {
    const float aspect = float(veekay::app.window_width) / float(veekay::app.window_height);
    constexpr float near = 0.1f, far = 100.0f;
    veekay::mat4 projection{};
    if (perspective) projection = veekay::mat4::projection(fov, aspect, near, far);
    else {
        projection[0][0] = 1.0f / (ortho_size * aspect);
        projection[1][1] = 1.0f / ortho_size;
        projection[2][2] = 1.0f / (far - near);
        projection[3][2] = -near / (far - near);
        projection[3][3] = 1.0f;
    }
    // V = inverse(T * R) = transpose(R) * T(-position).
    const auto view = veekay::mat4::transpose(rotation_matrix(camera_rotation)) *
        veekay::mat4::translation({-camera_position[0],-camera_position[1],-camera_position[2]});
    const uint32_t flags=(sun_shadows?1u:0u)|(spot_shadows&&!spot_lights.empty()?2u:0u)|(soft_shadows?4u:0u);
    return {projection * view, light_matrices[0],light_matrices[1],
        {camera_position[0],camera_position[1],camera_position[2],1},
        {ambient[0],ambient[1],ambient[2],ambient[3]},
        {light_direction[0],light_direction[1],light_direction[2],0},
        {directional_color[0],directional_color[1],directional_color[2],directional_color[3]},
        {uint32_t(point_lights.size()),uint32_t(spot_lights.size()),
         spot_lights.empty()?UINT32_MAX:uint32_t(shadow_spot),flags}};
}
ModelUniform model_data(size_t i) {
    const Object& o = objects[i];
    float position[3]{o.position[0], o.position[1], o.position[2]};
    float angles[3]{o.rotation[0], o.rotation[1], o.rotation[2]};
    if (i == 0) {
        position[0] += radius[0] * std::cos(frequency[0] * phase);
        position[1] += radius[1] * std::sin(frequency[1] * phase);
        position[2] += radius[2] * std::sin(frequency[2] * phase);
        for (int axis = 0; axis < 3; ++axis) angles[axis] += spin[axis] * phase;
    }
    const auto rotation = rotation_matrix(angles);
    const auto model = veekay::mat4::translation({position[0],position[1],position[2]}) *
        rotation * veekay::mat4::scaling({o.scale[0],o.scale[1],o.scale[2]});
    return {model, rotation, {o.tint[0],o.tint[1],o.tint[2],1},
        {o.specular[0],o.specular[1],o.specular[2],o.shininess}};
}
void create_cube(VkCommandBuffer cmd) {
    struct Face { veekay::vec3 normal, right, up; };
    const std::array<Face,6> faces{{
        {{ 1,0,0},{0,0,-1},{0,1,0}}, {{-1,0,0},{0,0,1},{0,1,0}},
        {{0, 1,0},{1,0,0},{0,0,-1}}, {{0,-1,0},{1,0,0},{0,0,1}},
        {{0,0, 1},{1,0,0},{0,1,0}}, {{0,0,-1},{-1,0,0},{0,1,0}}
    }};
    std::vector<Vertex> verts;
    std::vector<uint32_t> inds;
    for (const auto& f : faces) {
        const uint32_t first = static_cast<uint32_t>(verts.size());
        for (auto uv : std::array<std::array<float,2>,4>{{{-1,-1},{1,-1},{1,1},{-1,1}}}) {
            const auto p = (f.normal + f.right * uv[0] + f.up * uv[1]) * 0.5f;
            // Separate vertices per face give each face a full [0,1] texture square.
            const veekay::vec2 uv01{(uv[0]+1)*.5f,(uv[1]+1)*.5f};
            verts.push_back({p,veekay::vec3::normalized(veekay::vec3::cross(f.right,f.up)),uv01});
        }
        for (uint32_t n : {0u,1u,2u,0u,2u,3u}) inds.push_back(first+n);
    }
    index_count = static_cast<uint32_t>(inds.size());
    vertices=upload_geometry(cmd,verts.size()*sizeof(Vertex),verts.data(),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    indices=upload_geometry(cmd,inds.size()*sizeof(uint32_t),inds.data(),VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}
void create_floor(VkCommandBuffer cmd) {
    const Vertex verts[]{
        {{-.5f,0,-.5f},{0,-1,0},{0,0}}, {{.5f,0,-.5f},{0,-1,0},{1,0}},
        {{.5f,0,.5f},{0,-1,0},{1,1}}, {{-.5f,0,.5f},{0,-1,0},{0,1}}};
    const uint32_t inds[]{0,1,2,0,2,3};
    floor_vertices=upload_geometry(cmd,sizeof(verts),verts,VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    floor_indices=upload_geometry(cmd,sizeof(inds),inds,VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}
void bind_geometry(VkCommandBuffer cmd,size_t object) {
    const VkDeviceSize zero=0;
    const VkBuffer vertex=(object==floor_index?floor_vertices:vertices)->buffer;
    const VkBuffer index=(object==floor_index?floor_indices:indices)->buffer;
    vkCmdBindVertexBuffers(cmd,0,1,&vertex,&zero);
    vkCmdBindIndexBuffer(cmd,index,0,VK_INDEX_TYPE_UINT32);
}
void draw_shadow_scene(VkCommandBuffer cmd,VkPipelineLayout layout) {
    for(size_t i=0;i<object_count;++i) {
        bind_geometry(cmd,i);
        const auto& material=materials[static_cast<size_t>(objects[i].material)];
        const uint32_t offset=uint32_t(i*model_stride);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout,1,1,&material.set,1,&offset);
        vkCmdDrawIndexed(cmd,i==floor_index?floor_index_count:index_count,1,0,0,0);
    }
}
void initialize(VkCommandBuffer cmd) {
    VkDevice device = veekay::app.vk_device;
    vertex_shader = load_shader(LR4_SHADER_DIR "/lighting.vert.spv");
    fragment_shader = load_shader(LR4_SHADER_DIR "/lighting.frag.spv");
    create_cube(cmd);
    create_floor(cmd);
    create_materials(cmd);
    const uint32_t material_count=uint32_t(materials.size());
    VkDescriptorPoolSize pool_size[]{
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1}, {VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2},
        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,material_count},
        {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,material_count*3+2}};
    VkDescriptorPoolCreateInfo pool_info{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=1+material_count,.poolSizeCount=4,.pPoolSizes=pool_size};
    check(vkCreateDescriptorPool(device,&pool_info,nullptr,&descriptor_pool),"Descriptor pool failed");
    VkDescriptorSetLayoutBinding binding{.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount=1,.stageFlags=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo layout_info{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1,.pBindings=&binding};
    const VkDescriptorSetLayoutBinding scene_bindings[5]{binding,
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {4,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
    auto scene_info=layout_info; scene_info.bindingCount=5; scene_info.pBindings=scene_bindings;
    check(vkCreateDescriptorSetLayout(device,&scene_info,nullptr,&scene_layout),"Scene layout failed");
    const VkDescriptorSetLayoutBinding material_bindings[]{
        {0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,1,VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {1,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {3,VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
    auto model_info=layout_info;model_info.bindingCount=4;model_info.pBindings=material_bindings;
    check(vkCreateDescriptorSetLayout(device,&model_info,nullptr,&model_layout),"Material layout failed");
    const VkDescriptorSetLayout layouts[2]{scene_layout,model_layout};
    VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(SamplingPush)};
    VkPipelineLayoutCreateInfo pl_info{.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=2,.pSetLayouts=layouts,.pushConstantRangeCount=1,.pPushConstantRanges=&push};
    check(vkCreatePipelineLayout(device,&pl_info,nullptr,&pipeline_layout),"Pipeline layout failed");
    VkPipelineShaderStageCreateInfo stages[2]{
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_VERTEX_BIT,
         .module=vertex_shader,.pName="main"},
        {.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,.stage=VK_SHADER_STAGE_FRAGMENT_BIT,
         .module=fragment_shader,.pName="main"}};
    VkVertexInputBindingDescription vb{0,sizeof(Vertex),VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription attrs[3]{
        {0,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,position)},
        {1,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,normal)},
        {2,0,VK_FORMAT_R32G32_SFLOAT,offsetof(Vertex,uv)}};
    VkPipelineVertexInputStateCreateInfo vi{.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount=1,.pVertexBindingDescriptions=&vb,
        .vertexAttributeDescriptionCount=3,.pVertexAttributeDescriptions=attrs};
    VkPipelineInputAssemblyStateCreateInfo ia{.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    VkPipelineViewportStateCreateInfo vp{.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1,.scissorCount=1};
    VkPipelineRasterizationStateCreateInfo rs{.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode=VK_POLYGON_MODE_FILL,.cullMode=VK_CULL_MODE_NONE,
        .frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE,.lineWidth=1.0f};
    VkPipelineMultisampleStateCreateInfo ms{.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    VkPipelineDepthStencilStateCreateInfo ds{.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable=VK_TRUE,.depthWriteEnable=VK_TRUE,.depthCompareOp=VK_COMPARE_OP_LESS};
    VkPipelineColorBlendAttachmentState attachment{.colorWriteMask=VK_COLOR_COMPONENT_R_BIT|
        VK_COLOR_COMPONENT_G_BIT|VK_COLOR_COMPONENT_B_BIT|VK_COLOR_COMPONENT_A_BIT};
    VkPipelineColorBlendStateCreateInfo cb{.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO,
        .attachmentCount=1,.pAttachments=&attachment};
    const VkDynamicState dynamic_states[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR};
    VkPipelineDynamicStateCreateInfo dyn{.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=2,.pDynamicStates=dynamic_states};
    VkGraphicsPipelineCreateInfo gp{.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .stageCount=2,.pStages=stages,.pVertexInputState=&vi,.pInputAssemblyState=&ia,
        .pViewportState=&vp,.pRasterizationState=&rs,.pMultisampleState=&ms,
        .pDepthStencilState=&ds,.pColorBlendState=&cb,.pDynamicState=&dyn,
        .layout=pipeline_layout,.renderPass=veekay::app.vk_render_pass};
    check(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&gp,nullptr,&pipeline),"Graphics pipeline failed");
    debug_vertex=load_shader(LR4_SHADER_DIR "/debug.vert.spv");
    debug_fragment=load_shader(LR4_SHADER_DIR "/debug.frag.spv");
    stages[0].module=debug_vertex; stages[1].module=debug_fragment;
    vi.vertexAttributeDescriptionCount=1; // Marker shader reads position only.
    check(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&gp,nullptr,&debug_pipeline),"Marker pipeline failed");
    ia.topology=VK_PRIMITIVE_TOPOLOGY_LINE_LIST;
    vb.stride=sizeof(veekay::vec3);
    check(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&gp,nullptr,&line_pipeline),"Line pipeline failed");
    std::vector<veekay::vec3> cone;
    for(int i=0;i<48;++i) {
        const float a=2*pi*i/48, b=2*pi*(i+1)/48;
        const veekay::vec3 p{std::cos(a),std::sin(a),1}, q{std::cos(b),std::sin(b),1};
        cone.push_back(p); cone.push_back(q);
        if(i%12==0) {cone.push_back({0,0,0});cone.push_back(p);}
    }
    cone.push_back({0,0,0});cone.push_back({0,0,1});
    cone_count=uint32_t(cone.size());
    cone_buffer=upload_geometry(cmd,cone.size()*sizeof(veekay::vec3),cone.data(),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    scene_buffer = new veekay::graphics::Buffer(sizeof(SceneUniform),nullptr,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    objects[0].position[0]=-1.25f;
    objects[0].rotation[0]=20.0f; objects[0].rotation[1]=25.0f;
    objects[0].animated_sampling=true;
    objects[1].position[0]=1.15f;
    objects[1].material=1;
    for (float& component : objects[1].scale) component=.85f;
    objects[1].rotation[1]=25.0f;
    // One shared array, with stride rounded up to minUniformBufferOffsetAlignment.
    model_stride=veekay::graphics::Buffer::structureAlignment(sizeof(ModelUniform));
    models_buffer=new veekay::graphics::Buffer(model_stride*object_count,nullptr,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    std::vector<VkDescriptorSetLayout> set_layouts(material_count+1,model_layout);
    set_layouts[0]=scene_layout;
    std::vector<VkDescriptorSet> sets(material_count+1);
    VkDescriptorSetAllocateInfo alloc{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=descriptor_pool,.descriptorSetCount=material_count+1,.pSetLayouts=set_layouts.data()};
    check(vkAllocateDescriptorSets(device,&alloc,sets.data()),"Descriptor allocation failed");
    scene_set=sets[0];
    const VkDescriptorBufferInfo scene_info_buffer{scene_buffer->buffer,0,sizeof(SceneUniform)};
    const VkWriteDescriptorSet scene_write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
        .dstSet=scene_set,.dstBinding=0,.descriptorCount=1,
        .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&scene_info_buffer};
    vkUpdateDescriptorSets(device,1,&scene_write,0,nullptr);
    for(size_t i=0;i<materials.size();++i) {
        auto& material=materials[i];material.set=sets[i+1];
        // range is ONE structure, not the whole array. Dynamic offset selects the model.
        const VkDescriptorBufferInfo model_info_buffer{models_buffer->buffer,0,sizeof(ModelUniform)};
        const VkDescriptorImageInfo images[]{
            {sampler,material.albedo->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {sampler,material.specular->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL},
            {sampler,material.emissive->view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL}};
        VkWriteDescriptorSet writes[4]{};
        writes[0]={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=material.set,
            .dstBinding=0,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,
            .pBufferInfo=&model_info_buffer};
        for(uint32_t t=0;t<3;++t) {
            writes[t+1]={.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,.dstSet=material.set,
                .dstBinding=t+1,.descriptorCount=1,.descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,
                .pImageInfo=&images[t]};
        }
        vkUpdateDescriptorSets(device,4,writes,0,nullptr);
    }
    shadows=std::make_unique<shadow::Renderer>(model_layout,sizeof(Vertex),LR4_SHADER_DIR "/shadow.vert.spv");
    shadows->bind_maps(scene_set,3,4);
    if(smoke_test||demo_test)
        ImGui::GetIO().ConfigFlags|=ImGuiConfigFlags_NoMouse|ImGuiConfigFlags_NoKeyboard;
    demo_preset(0);
    std::cout<<"Lab 4: "<<materials.size()<<" materials, "<<textures.size()<<" PNG images; "
             <<"dynamic UBO stride="<<model_stride<<" bytes; geometry=DEVICE_LOCAL + staging\n";
    std::cout<<"Vulkan 1.3 Dynamic Rendering; sun + spotlight maps "<<shadow::Renderer::size
             <<"x"<<shadow::Renderer::size<<"; compareOp=LESS; linear filter="<<shadows->linear_filter()<<"\n";
}
void shutdown() {
    VkDevice device=veekay::app.vk_device;
    shadows.reset();
    delete models_buffer;
    delete floor_vertices;delete floor_indices;
    delete scene_buffer; delete indices; delete vertices;
    delete point_buffer; delete spot_buffer; delete cone_buffer;
    vkDestroyPipeline(device,debug_pipeline,nullptr);
    vkDestroyPipeline(device,line_pipeline,nullptr);
    vkDestroyShaderModule(device,debug_vertex,nullptr);
    vkDestroyShaderModule(device,debug_fragment,nullptr);
    vkDestroyPipeline(device,pipeline,nullptr);
    vkDestroyPipelineLayout(device,pipeline_layout,nullptr);
    vkDestroyDescriptorPool(device,descriptor_pool,nullptr);
    vkDestroySampler(device,sampler,nullptr);
    textures.clear();
    geometry_staging.clear();
    vkDestroyDescriptorSetLayout(device,model_layout,nullptr);
    vkDestroyDescriptorSetLayout(device,scene_layout,nullptr);
    vkDestroyShaderModule(device,fragment_shader,nullptr);
    vkDestroyShaderModule(device,vertex_shader,nullptr);
}
void demo_preset(int preset) {
    // Reproducible scene: buttons isolate the light whose shadow is being demonstrated.
    animate=false;phase=0;display_mode=0;play_texture=true;texture_time=0;
    camera_position[0]=0;camera_position[1]=-3.4f;camera_position[2]=-7.5f;
    camera_rotation[0]=-24;camera_rotation[1]=camera_rotation[2]=0;
    perspective=true;fov=60;shadow_extent=6;depth_bias=1.25f;slope_bias=1.75f;
    sun_shadows=spot_shadows=soft_shadows=true;shadow_spot=0;
    ambient[0]=ambient[1]=ambient[2]=1;ambient[3]=.10f;
    directional_color[0]=directional_color[1]=directional_color[2]=1;
    directional_color[3]=.95f;
    light_direction[0]=.6f;light_direction[1]=.9f;light_direction[2]=.5f;
    for(auto& l:point_lights) l.color.w=0;
    spot_lights.assign(1,SpotLight{});
    auto& spot=spot_lights[0];
    spot.position={-2.8f,-3.5f,-2.2f,1};spot.direction={3.2f,4.5f,2.7f,0};
    spot.color={1,.95f,.86f,0};spot.angles={28,40,0,0};
    for(auto& o:objects) {
        o.animated_sampling=false;o.use_specular=true;o.use_emissive=false;
        o.uv_scale=1;o.emissive_strength=1.2f;
        for(float& c:o.tint) c=1;
        for(float& c:o.specular) c=1;
    }
    objects[0].position[0]=-1.3f;objects[0].position[1]=.4f;objects[0].position[2]=0;
    objects[0].rotation[0]=20;objects[0].rotation[1]=25;objects[0].rotation[2]=0;
    for(float& c:objects[0].scale) c=1;
    objects[0].material=0;
    objects[1].position[0]=1.4f;objects[1].position[1]=.675f;objects[1].position[2]=.3f;
    objects[1].rotation[0]=objects[1].rotation[2]=0;objects[1].rotation[1]=25;
    for(float& c:objects[1].scale) c=.85f;
    objects[1].material=2;
    auto& floor=objects[floor_index];
    floor.position[0]=floor.position[2]=0;floor.position[1]=1.1f;
    for(float& c:floor.rotation) c=0;
    floor.scale[0]=floor.scale[2]=10;floor.scale[1]=1;
    floor.material=1;floor.uv_scale=3;floor.use_specular=false;
    if(preset==1) {directional_color[3]=0;spot.color.w=55;}
    if(preset==2) {directional_color[3]=.5f;spot.color.w=35;}
    if(preset==3) {directional_color[3]=.5f;spot.color.w=35;animate=true;}
}
void update(double time) {
    static double previous=time;
    const float dt=static_cast<float>(std::fmax(0.0,std::fmin(time-previous,0.1)));
    previous=time;
    if (animate) phase+=speed*dt;
    if(play_texture) texture_time+=texture_speed*dt;
    if(demo_test) {
        const uint32_t stage=test_frame/30;
        if(test_frame%30==0) {
            if(stage==0 || stage==1) {demo_preset(0);sun_shadows=stage==0;}
            if(stage==2 || stage==3) {demo_preset(1);spot_shadows=stage==2;}
            if(stage==4) demo_preset(2);
            if(stage==5) demo_preset(3);
        }
        if(++test_frame>=180) veekay::app.running=false;
    }
    if(smoke_test) {
        if(test_frame==0) demo_preset(2);
        objects[0].material=int((test_frame/20)%materials.size());
        objects[2].material=int((test_frame/30)%materials.size());
        objects[0].animated_sampling=(test_frame/20)%2==0;
        show_lights=true;
        soft_shadows=(test_frame/20)%2==0;
        shadow_extent=3+float(test_frame%70)*.08f;
        depth_bias=1+float(test_frame%20)*.1f;
        light_direction[0]=.4f+.2f*std::sin(float(time));
        if(test_frame==30) {point_lights.resize(5);spot_lights.resize(3);shadow_spot=1;}
        if(test_frame==80) {point_lights.clear();spot_lights.clear();}
        if(test_frame==100) spot_lights.emplace_back();
        if(++test_frame>=180) veekay::app.running=false;
    }
    shadow_spot=spot_lights.empty()?0:std::clamp(shadow_spot,0,int(spot_lights.size())-1);
    ImGui::SetNextWindowPos(ImVec2(12,12),ImGuiCond_Once);
    ImGui::SetNextWindowSize(ImVec2(430,690),ImGuiCond_Once);
    ImGui::Begin("Lab 4 - Shadow mapping");
    ImGui::PushItemWidth(225);
    ImGui::TextUnformatted("Shadow demonstrations");
    if(ImGui::Button("Sun shadows")) demo_preset(0);
    ImGui::SameLine();if(ImGui::Button("Spotlight shadows")) demo_preset(1);
    if(ImGui::Button("Both lights")) demo_preset(2);
    ImGui::SameLine();if(ImGui::Button("Moving cube")) demo_preset(3);
    if(ImGui::Button("Disable shadows")) sun_shadows=spot_shadows=false;
    ImGui::Checkbox("Sun shadows enabled",&sun_shadows);
    ImGui::Checkbox("Spot shadows enabled",&spot_shadows);
    ImGui::Checkbox("Soft shadows (3x3 PCF)",&soft_shadows);
    ImGui::SliderFloat("Sun coverage (half-size)",&shadow_extent,2,15);
    ImGui::Text("Coverage: %.1f x %.1f world units",2*shadow_extent,2*shadow_extent);
    ImGui::DragFloat("Depth bias constant",&depth_bias,.05f,0,10);
    ImGui::DragFloat("Depth bias slope",&slope_bias,.05f,0,8);
    if(ImGui::Button("Reset depth bias")) {depth_bias=1.25f;slope_bias=1.75f;}
    if(!spot_lights.empty()) {
        int number=shadow_spot+1;
        if(ImGui::SliderInt("Shadow spotlight",&number,1,int(spot_lights.size()))) shadow_spot=number-1;
    } else ImGui::TextUnformatted("No spotlights: add one below to enable its shadow.");
    ImGui::Text("Two depth maps: %u x %u, regenerated every frame",shadow::Renderer::size,shadow::Renderer::size);
    ImGui::Separator();
    ImGui::Checkbox("Perspective projection",&perspective);
    if (perspective) ImGui::SliderFloat("Field of view",&fov,25.0f,100.0f);
    else ImGui::SliderFloat("Orthographic size",&ortho_size,1.0f,5.0f);
    ImGui::DragFloat3("Camera position",camera_position,.03f);
    ImGui::DragFloat3("Camera rotation (deg)",camera_rotation,.3f);
    if(ImGui::Button("Reset camera")) {
        camera_position[0]=0;camera_position[1]=-3.4f;camera_position[2]=-7.5f;
        camera_rotation[0]=-24;camera_rotation[1]=camera_rotation[2]=0;
    }
    ImGui::Separator();
    ImGui::Combo("Object",&selected,"First cube\0Second cube\0Floor\0");
    Object& o=objects[static_cast<size_t>(selected)];
    ImGui::DragFloat3("Position",o.position,0.02f,-5.0f,5.0f);
    ImGui::DragFloat3("Rotation (degrees)",o.rotation,0.5f,-360.0f,360.0f);
    ImGui::DragFloat3("Scale",o.scale,0.01f,0.1f,selected==int(floor_index)?20.0f:3.0f);
    ImGui::Combo("Material",&o.material,"Circuit\0Ceramic\0Fabric (no extra maps)\0Lava\0");
    const auto& material=materials[static_cast<size_t>(o.material)];
    ImGui::Text("Albedo: %s",material.albedo_file);
    ImGui::Text("Specular: %s",material.specular_file?material.specular_file:"black.png (1x1 fallback)");
    ImGui::Text("Emissive: %s",material.emissive_file?material.emissive_file:"black.png (1x1 fallback)");
    ImGui::Checkbox("Animated texture sampling",&o.animated_sampling);
    ImGui::SliderFloat("Effect strength",&o.effect_strength,0,1);
    ImGui::SliderFloat("UV tiling",&o.uv_scale,.25f,6);
    ImGui::Checkbox("Use specular map",&o.use_specular);
    ImGui::Checkbox("Use emissive map",&o.use_emissive);
    ImGui::SliderFloat("Emission strength",&o.emissive_strength,0,4);
    ImGui::Combo("Display",&display_mode,"Lit material\0Albedo map\0Specular map\0Emissive map\0");
    ImGui::Checkbox("Play texture animation",&play_texture);
    ImGui::SliderFloat("Texture animation speed",&texture_speed,-3,3);
    ImGui::ColorEdit3("Albedo tint",o.tint);
    ImGui::ColorEdit3("Specular color",o.specular);
    ImGui::SliderFloat("Shininess",&o.shininess,1,256);
    ImGui::Separator();
    ImGui::Checkbox("Play animation",&animate);
    ImGui::SliderFloat("Animation speed",&speed,-3.0f,3.0f);
    ImGui::DragFloat3("Orbit radii",radius,0.01f,0.0f,2.0f);
    ImGui::DragFloat3("Orbit frequencies",frequency,0.01f,0.0f,5.0f);
    ImGui::DragFloat3("Spin speed (deg/s)",spin,0.5f,-180.0f,180.0f);
    if (ImGui::Button("Reset animation phase")) phase=0.0f;
    ImGui::TextUnformatted("The first cube follows a 3D harmonic orbit and spins.");
    ImGui::Text("Shared dynamic UBO: stride %zu bytes",model_stride);
    ImGui::TextUnformatted("Geometry: DEVICE_LOCAL; PNG textures: mipmaps + repeat");
    ImGui::Separator();
    ImGui::ColorEdit3("Ambient color",ambient);
    ImGui::SliderFloat("Ambient intensity",&ambient[3],0,1);
    ImGui::DragFloat3("Directional direction",light_direction,.02f,-1,1);
    ImGui::ColorEdit3("Directional color",directional_color);
    ImGui::SliderFloat("Directional intensity",&directional_color[3],0,5);
    ImGui::Checkbox("Show light markers and cones",&show_lights);
    if(ImGui::CollapsingHeader("Point lights",ImGuiTreeNodeFlags_DefaultOpen)) {
        if(ImGui::Button("Add point")) point_lights.emplace_back();
        for(size_t i=0;i<point_lights.size();) {
            ImGui::PushID(int(i)); bool remove=false;
            if(ImGui::TreeNode("Point", "Point %zu",i+1)) {
                auto& l=point_lights[i];
                ImGui::DragFloat3("Position",l.position.elements,.03f);
                ImGui::ColorEdit3("Color",l.color.elements);
                ImGui::SliderFloat("Intensity",&l.color.w,0,50);
                remove=ImGui::Button("Remove point"); ImGui::TreePop();
            }
            ImGui::PopID();
            if(remove) point_lights.erase(point_lights.begin()+i); else ++i;
        }
    }
    if(ImGui::CollapsingHeader("Spot lights",ImGuiTreeNodeFlags_DefaultOpen)) {
        if(ImGui::Button("Add spot")) spot_lights.emplace_back();
        for(size_t i=0;i<spot_lights.size();) {
            ImGui::PushID(int(i)+100000);bool remove=false;
            if(ImGui::TreeNode("Spot", "Spot %zu",i+1)) {
                auto& l=spot_lights[i];
                ImGui::DragFloat3("Position",l.position.elements,.03f);
                ImGui::DragFloat3("Direction",l.direction.elements,.02f,-1,1);
                ImGui::ColorEdit3("Color",l.color.elements);
                ImGui::SliderFloat("Intensity",&l.color.w,0,100);
                ImGui::SliderFloat("Inner half-angle (deg)",&l.angles.x,0,89);
                ImGui::SliderFloat("Outer half-angle (deg)",&l.angles.y,0,89);
                l.angles.y=std::max(l.angles.x,l.angles.y);
                remove=ImGui::Button("Remove spot");ImGui::TreePop();
            }
            ImGui::PopID();
            if(remove) spot_lights.erase(spot_lights.begin()+i); else ++i;
        }
    }
    shadow_spot=spot_lights.empty()?0:std::clamp(shadow_spot,0,int(spot_lights.size())-1);
    ImGui::PopItemWidth();
    ImGui::End();
}
// Буферы растут по мере добавления света. В шейдере нет фиксированного лимита.
// Вызывать только после ожидания GPU: старый буфер может использоваться предыдущим кадром.
template<class T> void upload_lights(const std::vector<T>& lights,
    veekay::graphics::Buffer*& buffer, size_t& capacity, uint32_t binding) {
    const size_t needed=std::max(size_t(1),lights.size());
    if(needed>capacity) {
        const size_t next=std::max(needed,capacity*2);
        VkPhysicalDeviceProperties properties{};
        vkGetPhysicalDeviceProperties(veekay::app.vk_physical_device,&properties);
        if(next>properties.limits.maxStorageBufferRange/sizeof(T))
            throw std::runtime_error("Device storage buffer limit reached");
        auto* replacement=new veekay::graphics::Buffer(next*sizeof(T),nullptr,VK_BUFFER_USAGE_STORAGE_BUFFER_BIT);
        delete buffer;buffer=replacement;capacity=next;
        VkDescriptorBufferInfo info{buffer->buffer,0,capacity*sizeof(T)};
        VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet=scene_set,.dstBinding=binding,.descriptorCount=1,
            .descriptorType=VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,.pBufferInfo=&info};
        vkUpdateDescriptorSets(veekay::app.vk_device,1,&write,0,nullptr);
    }
    if(!lights.empty()) std::memcpy(buffer->mapped_region,lights.data(),lights.size()*sizeof(T));
}
veekay::vec3 safe_direction(veekay::vec3 d) {
    return veekay::vec3::squaredLength(d)>1e-10f ? veekay::vec3::normalized(d):veekay::vec3{0,0,1};
}
void ensure_model_capacity(size_t needed) {
    if(needed<=model_capacity) return;
    const size_t next=std::max(needed,model_capacity*2);
    if(next>uint64_t(UINT32_MAX)/model_stride)
        throw std::runtime_error("Dynamic UBO offset limit reached");
    auto* replacement=new veekay::graphics::Buffer(next*model_stride,nullptr,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    delete models_buffer;models_buffer=replacement;model_capacity=next;
    const VkDescriptorBufferInfo info{models_buffer->buffer,0,sizeof(ModelUniform)};
    for(auto& material:materials) {
        const VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet=material.set,.dstBinding=0,.descriptorCount=1,
            .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC,.pBufferInfo=&info};
        vkUpdateDescriptorSets(veekay::app.vk_device,1,&write,0,nullptr);
    }
}
void draw_lights(VkCommandBuffer cmd) {
    bind_geometry(cmd,0);
    size_t slot=object_count;
    auto bind_debug_model=[&](const veekay::mat4& model,const veekay::vec4& color) {
        const ModelUniform data{model,veekay::mat4::identity(),color,{}};
        const uint32_t offset=uint32_t(slot++*model_stride);
        std::memcpy(static_cast<char*>(models_buffer->mapped_region)+offset,&data,sizeof(data));
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_layout,
                                1,1,&materials[0].set,1,&offset);
    };
    auto marker=[&](veekay::vec4 p,veekay::vec4 c) {
        bind_debug_model(veekay::mat4::translation({p.x,p.y,p.z})*
            veekay::mat4::scaling({.12f,.12f,.12f}),{c.x,c.y,c.z,1});
        vkCmdDrawIndexed(cmd,index_count,1,0,0,0);
    };
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,debug_pipeline);
    for(const auto& l:point_lights) marker(l.position,l.color);
    for(const auto& l:spot_lights) marker(l.position,l.color);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,line_pipeline);
    const VkDeviceSize zero=0;vkCmdBindVertexBuffers(cmd,0,1,&cone_buffer->buffer,&zero);
    for(const auto& l:spot_lights) {
        const auto d=safe_direction({l.direction.x,l.direction.y,l.direction.z});
        const veekay::vec3 helper=std::abs(d.y)<.99f?veekay::vec3{0,1,0}:veekay::vec3{1,0,0};
        const auto right=veekay::vec3::normalized(veekay::vec3::cross(helper,d));
        const auto up=veekay::vec3::cross(d,right);
        // Локальная ось +Z конуса совпадает с направлением прожектора.
        auto basis=veekay::mat4::identity();
        basis[0]={right.x,right.y,right.z,0};basis[1]={up.x,up.y,up.z,0};basis[2]={d.x,d.y,d.z,0};
        for(float angle:{l.angles.x,l.angles.y}) {
            const float length=1.5f, r=length*std::tan(radians(angle));
            bind_debug_model(veekay::mat4::translation({l.position.x,l.position.y,l.position.z})*
                basis*veekay::mat4::scaling({r,r,length}),{1,1,1,1});
            vkCmdDraw(cmd,cone_count,1,0,0);
        }
    }
}
void render(VkCommandBuffer cmd,VkFramebuffer framebuffer) {
    // Starter frames share mapped buffers. Finish old reads before changing them.
    check(vkDeviceWaitIdle(veekay::app.vk_device),"Device wait failed");
    if(!upload_finished) {
        // Initialization submission has completed: staging memory can now be released.
        geometry_staging.clear();
        for(auto& texture:textures) {delete texture->staging;texture->staging=nullptr;}
        upload_finished=true;
    }
    upload_lights(point_lights,point_buffer,point_capacity,1);
    upload_lights(spot_lights,spot_buffer,spot_capacity,2);
    // Markers and cones also use the shared model UBO: push constants are sampling-only.
    ensure_model_capacity(object_count+(show_lights?point_lights.size()+3*spot_lights.size():0));
    const auto light_matrices=shadow_matrices();
    const SceneUniform scene=scene_data(light_matrices);
    std::memcpy(scene_buffer->mapped_region,&scene,sizeof(scene));
    for (size_t i=0;i<object_count;++i) {
        const ModelUniform model=model_data(i);
        auto* destination=static_cast<char*>(models_buffer->mapped_region)+i*model_stride;
        std::memcpy(destination,&model,sizeof(model));
    }
    check(vkResetCommandBuffer(cmd,0),"Command buffer reset failed");
    VkCommandBufferBeginInfo begin{.sType=VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
        .flags=VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT};
    check(vkBeginCommandBuffer(cmd,&begin),"Command buffer begin failed");
    const VkClearValue clear[2]{{.color={{0.07f,0.09f,0.14f,1.0f}}},{.depthStencil={1.0f,0}}};
    VkRenderPassBeginInfo pass{.sType=VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
        .renderPass=veekay::app.vk_render_pass,.framebuffer=framebuffer,
        .renderArea={.extent={veekay::app.window_width,veekay::app.window_height}},
        .clearValueCount=2,.pClearValues=clear};
    // Both maps are generated BEFORE the main pass, with no render pass/framebuffer objects.
    shadows->record(cmd,light_matrices,draw_shadow_scene,depth_bias,slope_bias);
    vkCmdBeginRenderPass(cmd,&pass,VK_SUBPASS_CONTENTS_INLINE);
    VkViewport viewport{0,0,float(veekay::app.window_width),float(veekay::app.window_height),0,1};
    VkRect2D scissor{{0,0},{veekay::app.window_width,veekay::app.window_height}};
    vkCmdSetViewport(cmd,0,1,&viewport);
    vkCmdSetScissor(cmd,0,1,&scissor);
    vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline);
    const VkDeviceSize zero=0;
    const VkBuffer vertex=vertices->buffer;
    vkCmdBindVertexBuffers(cmd,0,1,&vertex,&zero);
    vkCmdBindIndexBuffer(cmd,indices->buffer,0,VK_INDEX_TYPE_UINT32);
    vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_layout,0,1,&scene_set,0,nullptr);
    for (size_t i=0;i<object_count;++i) {
        const auto& o=objects[i];
        bind_geometry(cmd,i);
        const uint32_t offset=static_cast<uint32_t>(i*model_stride);
        const VkDescriptorSet material_set=materials[static_cast<size_t>(o.material)].set;
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_layout,
                                1,1,&material_set,1,&offset);
        const SamplingPush sampling{
            (o.animated_sampling?1u:0u)|(o.use_specular?2u:0u)|(o.use_emissive?4u:0u),
            texture_time,o.uv_scale,o.effect_strength,o.emissive_strength,uint32_t(display_mode),{}};
        vkCmdPushConstants(cmd,pipeline_layout,VK_SHADER_STAGE_FRAGMENT_BIT,
                           0,sizeof(sampling),&sampling);
        vkCmdDrawIndexed(cmd,i==floor_index?floor_index_count:index_count,1,0,0,0);
    }
    if(show_lights) draw_lights(cmd);
    vkCmdEndRenderPass(cmd);
    check(vkEndCommandBuffer(cmd),"Command buffer end failed");
}
}
int main(int argc,char** argv) {
    smoke_test=argc>1 && std::string(argv[1])=="--smoke-test";
    demo_test=argc>1 && std::string(argv[1])=="--demo-test";
    const int result=veekay::run({.init=initialize,.shutdown=shutdown,.update=update,.render=render});
    if((smoke_test||demo_test) && result==0) {
        if(test_frame<180) {std::cerr<<"FAIL: test window closed before 180 frames\n";return 1;}
        std::cout<<"PASS: 180 frames, sun/spot shadows, floor, dynamic UBO, materials and light lifecycle\n";
    }
    return result;
}
