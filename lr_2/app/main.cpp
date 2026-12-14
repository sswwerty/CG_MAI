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

namespace {
constexpr float pi = 3.14159265358979323846f;
constexpr size_t object_count = 2;
float radians(float x) { return x * pi / 180.0f; }
void check(VkResult r, const char* message) { if (r != VK_SUCCESS) throw std::runtime_error(message); }

struct Vertex { veekay::vec3 position, normal, color; };
struct SceneUniform {
    veekay::mat4 view_projection;
    veekay::vec4 camera, ambient, direction, directional_color;
    alignas(16) uint32_t counts[4]{};
};
struct PointLight { veekay::vec4 position{0, -1, -2, 1}, color{1, .7f, .4f, 5}; };
struct SpotLight {
    veekay::vec4 position{0, -2, -3, 1}, direction{0, .4f, 1, 0};
    veekay::vec4 color{.5f, .7f, 1, 12}, angles{15, 25, 0, 0};
};
struct DebugPush { veekay::mat4 model; veekay::vec4 color; };
static_assert(sizeof(PointLight)==32 && sizeof(SpotLight)==64);
static_assert(offsetof(SceneUniform, counts)==128);
struct ModelUniform { veekay::mat4 model, rotation; veekay::vec4 tint, specular; };
static_assert(sizeof(SceneUniform) == 144);
static_assert(sizeof(ModelUniform) == 160);
struct Object {
    float position[3]{}, rotation[3]{}, scale[3]{1,1,1}, tint[3]{1,1,1};
    float specular[3]{1,1,1}, shininess=48;
    veekay::graphics::Buffer* uniform = nullptr;
    VkDescriptorSet set = VK_NULL_HANDLE;
};
std::array<Object, object_count> objects{};
veekay::graphics::Buffer *vertices = nullptr, *indices = nullptr, *scene_buffer = nullptr;
VkShaderModule vertex_shader = VK_NULL_HANDLE, fragment_shader = VK_NULL_HANDLE;
VkDescriptorPool descriptor_pool = VK_NULL_HANDLE;
VkDescriptorSetLayout scene_layout = VK_NULL_HANDLE, model_layout = VK_NULL_HANDLE;
VkDescriptorSet scene_set = VK_NULL_HANDLE;
VkPipelineLayout pipeline_layout = VK_NULL_HANDLE;
VkPipeline pipeline = VK_NULL_HANDLE;
uint32_t index_count = 0;
bool perspective = true, animate = true, vertex_colors = false;
int selected = 0;
float fov = 60.0f, ortho_size = 2.2f;
float phase = 0.0f, speed = 1.0f;
float radius[3]{0.65f, 0.45f, 0.55f};
float frequency[3]{1.0f, 2.0f, 1.5f};
float spin[3]{45.0f, 70.0f, 25.0f};

// Мировые координаты согласованы с исходным проектом: камера смотрит вдоль +Z.
float camera_position[3]{0,0,-6}, camera_rotation[3]{};
float ambient[4]{1,1,1,.08f}, light_direction[3]{.4f,.6f,1};
float directional_color[4]{1,1,1,.6f};
bool show_lights=true;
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

veekay::mat4 rotation_matrix(const float angles[3]) {
    return veekay::mat4::rotation({0,0,1}, radians(angles[2])) *
           veekay::mat4::rotation({0,1,0}, radians(angles[1])) *
           veekay::mat4::rotation({1,0,0}, radians(angles[0]));
}
SceneUniform scene_data() {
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
    return {projection * view, {camera_position[0],camera_position[1],camera_position[2],1},
        {ambient[0],ambient[1],ambient[2],ambient[3]},
        {light_direction[0],light_direction[1],light_direction[2],0},
        {directional_color[0],directional_color[1],directional_color[2],directional_color[3]},
        {uint32_t(point_lights.size()),uint32_t(spot_lights.size()),0,0}};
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
    return {model, rotation, {o.tint[0],o.tint[1],o.tint[2],vertex_colors ? 1.0f : 0.0f},
        {o.specular[0],o.specular[1],o.specular[2],o.shininess}};
}
void create_cube() {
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
            const veekay::vec3 color{0.2f+0.8f*(p.x+0.5f),
                                     0.2f+0.8f*(p.y+0.5f),
                                     0.2f+0.8f*(p.z+0.5f)};
            verts.push_back({p,veekay::vec3::normalized(veekay::vec3::cross(f.right,f.up)),color});
        }
        for (uint32_t n : {0u,1u,2u,0u,2u,3u}) inds.push_back(first+n);
    }
    index_count = static_cast<uint32_t>(inds.size());
    vertices = new veekay::graphics::Buffer(verts.size()*sizeof(Vertex), verts.data(), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    indices = new veekay::graphics::Buffer(inds.size()*sizeof(uint32_t), inds.data(), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
}
void initialize(VkCommandBuffer) {
    VkDevice device = veekay::app.vk_device;
    vertex_shader = load_shader(LR2_SHADER_DIR "/lighting.vert.spv");
    fragment_shader = load_shader(LR2_SHADER_DIR "/lighting.frag.spv");
    create_cube();
    VkDescriptorPoolSize pool_size[2]{{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,3},{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,2}};
    VkDescriptorPoolCreateInfo pool_info{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=3,.poolSizeCount=2,.pPoolSizes=pool_size};
    check(vkCreateDescriptorPool(device,&pool_info,nullptr,&descriptor_pool),"Descriptor pool failed");
    VkDescriptorSetLayoutBinding binding{.binding=0,.descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,
        .descriptorCount=1,.stageFlags=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT};
    VkDescriptorSetLayoutCreateInfo layout_info{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1,.pBindings=&binding};
    const VkDescriptorSetLayoutBinding scene_bindings[3]{binding,
        {1,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr},
        {2,VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,1,VK_SHADER_STAGE_FRAGMENT_BIT,nullptr}};
    auto scene_info=layout_info; scene_info.bindingCount=3; scene_info.pBindings=scene_bindings;
    check(vkCreateDescriptorSetLayout(device,&scene_info,nullptr,&scene_layout),"Scene layout failed");
    check(vkCreateDescriptorSetLayout(device,&layout_info,nullptr,&model_layout),"Model layout failed");
    const VkDescriptorSetLayout layouts[2]{scene_layout,model_layout};
    VkPushConstantRange push{VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT,0,sizeof(DebugPush)};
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
        {2,0,VK_FORMAT_R32G32B32_SFLOAT,offsetof(Vertex,color)}};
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
    debug_vertex=load_shader(LR2_SHADER_DIR "/debug.vert.spv");
    debug_fragment=load_shader(LR2_SHADER_DIR "/debug.frag.spv");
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
    cone_buffer=new veekay::graphics::Buffer(cone.size()*sizeof(veekay::vec3),cone.data(),VK_BUFFER_USAGE_VERTEX_BUFFER_BIT);
    scene_buffer = new veekay::graphics::Buffer(sizeof(SceneUniform),nullptr,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    objects[0].tint[0]=0.95f; objects[0].tint[1]=0.85f;
    objects[0].rotation[0]=20.0f; objects[0].rotation[1]=25.0f;
    objects[1].position[0]=1.55f;
    for (float& component : objects[1].scale) component=0.55f;
    objects[1].rotation[1]=25.0f;
    objects[1].tint[0]=0.55f; objects[1].tint[1]=0.85f;
    for (auto& object : objects)
        object.uniform=new veekay::graphics::Buffer(sizeof(ModelUniform),nullptr,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
    const VkDescriptorSetLayout set_layouts[3]{scene_layout,model_layout,model_layout};
    VkDescriptorSet sets[3]{};
    VkDescriptorSetAllocateInfo alloc{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=descriptor_pool,.descriptorSetCount=3,.pSetLayouts=set_layouts};
    check(vkAllocateDescriptorSets(device,&alloc,sets),"Descriptor allocation failed");
    scene_set=sets[0];
    for (size_t i=0;i<object_count;++i) objects[i].set=sets[i+1];
    VkDescriptorBufferInfo buffer_info[3]{{scene_buffer->buffer,0,sizeof(SceneUniform)},
        {objects[0].uniform->buffer,0,sizeof(ModelUniform)},
        {objects[1].uniform->buffer,0,sizeof(ModelUniform)}};
    VkWriteDescriptorSet writes[3]{};
    for (size_t i=0;i<3;++i) {
        writes[i].sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
        writes[i].dstSet=sets[i];
        writes[i].dstBinding=0;
        writes[i].descriptorCount=1;
        writes[i].descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
        writes[i].pBufferInfo=&buffer_info[i];
    }
    vkUpdateDescriptorSets(device,3,writes,0,nullptr);
}
void shutdown() {
    VkDevice device=veekay::app.vk_device;
    for (auto& o:objects) delete o.uniform;
    delete scene_buffer; delete indices; delete vertices;
    delete point_buffer; delete spot_buffer; delete cone_buffer;
    vkDestroyPipeline(device,debug_pipeline,nullptr);
    vkDestroyPipeline(device,line_pipeline,nullptr);
    vkDestroyShaderModule(device,debug_vertex,nullptr);
    vkDestroyShaderModule(device,debug_fragment,nullptr);
    vkDestroyPipeline(device,pipeline,nullptr);
    vkDestroyPipelineLayout(device,pipeline_layout,nullptr);
    vkDestroyDescriptorPool(device,descriptor_pool,nullptr);
    vkDestroyDescriptorSetLayout(device,model_layout,nullptr);
    vkDestroyDescriptorSetLayout(device,scene_layout,nullptr);
    vkDestroyShaderModule(device,fragment_shader,nullptr);
    vkDestroyShaderModule(device,vertex_shader,nullptr);
}
void update(double time) {
    static double previous=time;
    const float dt=static_cast<float>(std::fmax(0.0,std::fmin(time-previous,0.1)));
    previous=time;
    if (animate) phase+=speed*dt;
    ImGui::Begin("Lab 2 - Camera, lights and materials");
    ImGui::Checkbox("Perspective projection",&perspective);
    if (perspective) ImGui::SliderFloat("Field of view",&fov,25.0f,100.0f);
    else ImGui::SliderFloat("Orthographic size",&ortho_size,1.0f,5.0f);
    ImGui::DragFloat3("Camera position",camera_position,.03f);
    ImGui::DragFloat3("Camera rotation (deg)",camera_rotation,.3f);
    if(ImGui::Button("Reset camera")) {
        camera_position[0]=camera_position[1]=0;camera_position[2]=-6;
        for(float& a:camera_rotation) a=0;
    }
    ImGui::Separator();
    ImGui::Combo("Object",&selected,"Animated cube\0Second cube\0");
    Object& o=objects[static_cast<size_t>(selected)];
    ImGui::DragFloat3("Position",o.position,0.02f,-5.0f,5.0f);
    ImGui::DragFloat3("Rotation (degrees)",o.rotation,0.5f,-360.0f,360.0f);
    ImGui::DragFloat3("Scale",o.scale,0.01f,0.1f,3.0f);
    ImGui::ColorEdit3("Albedo",o.tint);
    ImGui::ColorEdit3("Specular color",o.specular);
    ImGui::SliderFloat("Shininess",&o.shininess,1,256);
    ImGui::Checkbox("Procedural vertex colors",&vertex_colors);
    ImGui::Separator();
    ImGui::Checkbox("Play animation",&animate);
    ImGui::SliderFloat("Animation speed",&speed,-3.0f,3.0f);
    ImGui::DragFloat3("Orbit radii",radius,0.01f,0.0f,2.0f);
    ImGui::DragFloat3("Orbit frequencies",frequency,0.01f,0.0f,5.0f);
    ImGui::DragFloat3("Spin speed (deg/s)",spin,0.5f,-180.0f,180.0f);
    if (ImGui::Button("Reset animation phase")) phase=0.0f;
    ImGui::TextUnformatted("The first cube follows a 3D harmonic orbit and spins.");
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
void draw_lights(VkCommandBuffer cmd) {
    const auto flags=VK_SHADER_STAGE_VERTEX_BIT|VK_SHADER_STAGE_FRAGMENT_BIT;
    auto marker=[&](veekay::vec4 p,veekay::vec4 c) {
        DebugPush push{veekay::mat4::translation({p.x,p.y,p.z})*
            veekay::mat4::scaling({.12f,.12f,.12f}),{c.x,c.y,c.z,1}};
        vkCmdPushConstants(cmd,pipeline_layout,flags,0,sizeof(push),&push);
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
            DebugPush push{veekay::mat4::translation({l.position.x,l.position.y,l.position.z})*
                basis*veekay::mat4::scaling({r,r,length}),{1,1,1,1}};
            vkCmdPushConstants(cmd,pipeline_layout,flags,0,sizeof(push),&push);
            vkCmdDraw(cmd,cone_count,1,0,0);
        }
    }
}
void render(VkCommandBuffer cmd,VkFramebuffer framebuffer) {
    // Starter frames share mapped buffers. Finish old reads before changing them.
    check(vkDeviceWaitIdle(veekay::app.vk_device),"Device wait failed");
    upload_lights(point_lights,point_buffer,point_capacity,1);
    upload_lights(spot_lights,spot_buffer,spot_capacity,2);
    const SceneUniform scene=scene_data();
    std::memcpy(scene_buffer->mapped_region,&scene,sizeof(scene));
    for (size_t i=0;i<object_count;++i) {
        const ModelUniform model=model_data(i);
        std::memcpy(objects[i].uniform->mapped_region,&model,sizeof(model));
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
    for (const auto& o:objects) {
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_layout,1,1,&o.set,0,nullptr);
        vkCmdDrawIndexed(cmd,index_count,1,0,0,0);
    }
    if(show_lights) draw_lights(cmd);
    vkCmdEndRenderPass(cmd);
    check(vkEndCommandBuffer(cmd),"Command buffer end failed");
}
}
int main() { return veekay::run({.init=initialize,.shutdown=shutdown,.update=update,.render=render}); }
