#include "shadows.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <limits>
#include <stdexcept>
#include <vector>

namespace shadow {
namespace {
void check(VkResult result, const char* message) {
    if(result!=VK_SUCCESS) throw std::runtime_error(message);
}
veekay::vec3 normalized(veekay::vec3 v) {
    return veekay::vec3::squaredLength(v)>1e-10f
        ?veekay::vec3::normalized(v):veekay::vec3{0,0,1};
}
VkShaderModule load_vertex(const char* path) {
    std::ifstream file(path,std::ios::binary|std::ios::ate);
    if(!file) throw std::runtime_error("Shadow vertex shader is missing");
    const auto bytes=file.tellg();
    if(bytes<=0 || bytes%4) throw std::runtime_error("Invalid shadow SPIR-V");
    std::vector<uint32_t> code(static_cast<size_t>(bytes)/4);
    file.seekg(0);file.read(reinterpret_cast<char*>(code.data()),bytes);
    if(!file) throw std::runtime_error("Cannot read shadow SPIR-V");
    VkShaderModuleCreateInfo info{.sType=VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO,
        .codeSize=static_cast<size_t>(bytes),.pCode=code.data()};
    VkShaderModule result=VK_NULL_HANDLE;
    check(vkCreateShaderModule(veekay::app.vk_device,&info,nullptr,&result),"Shadow shader creation failed");
    return result;
}
}

veekay::mat4 look_at(veekay::vec3 eye,veekay::vec3 target) {
    const auto forward=normalized(target-eye);
    // World Y points down in this project. Choose another up near the pole.
    const veekay::vec3 helper=std::abs(forward.y)<.99f
        ?veekay::vec3{0,-1,0}:veekay::vec3{1,0,0};
    const auto right=normalized(veekay::vec3::cross(helper,forward));
    const auto up=veekay::vec3::cross(forward,right);
    auto view=veekay::mat4::identity();
    view[0]={right.x,up.x,forward.x,0};
    view[1]={right.y,up.y,forward.y,0};
    view[2]={right.z,up.z,forward.z,0};
    view[3]={-veekay::vec3::dot(right,eye),-veekay::vec3::dot(up,eye),
             -veekay::vec3::dot(forward,eye),1};
    return view;
}

veekay::mat4 orthographic(float half_size,float near_plane,float far_plane) {
    veekay::mat4 result{};
    result[0][0]=result[1][1]=1.0f/half_size;
    result[2][2]=1.0f/(far_plane-near_plane);
    result[3][2]=-near_plane/(far_plane-near_plane);
    result[3][3]=1;
    return result;
}

Renderer::Renderer(VkDescriptorSetLayout model_layout,uint32_t vertex_stride,const char* shader_path) {
    const VkDevice device=veekay::app.vk_device;
    // A format must support BOTH rendering depth and sampling it.
    for(VkFormat candidate:{VK_FORMAT_D32_SFLOAT,VK_FORMAT_D16_UNORM}) {
        VkFormatProperties properties{};
        vkGetPhysicalDeviceFormatProperties(veekay::app.vk_physical_device,candidate,&properties);
        const VkFormatFeatureFlags needed=VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT|
                                          VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT;
        if((properties.optimalTilingFeatures&needed)==needed) {
            format_=candidate;
            linear_=(properties.optimalTilingFeatures&VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT)!=0;
            break;
        }
    }
    if(format_==VK_FORMAT_UNDEFINED) throw std::runtime_error("No sampleable shadow depth format");
    for(auto& map:maps_) create_map(map);

    VkSamplerCreateInfo sampler{.sType=VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO,
        .magFilter=linear_?VK_FILTER_LINEAR:VK_FILTER_NEAREST,
        .minFilter=linear_?VK_FILTER_LINEAR:VK_FILTER_NEAREST,
        .mipmapMode=VK_SAMPLER_MIPMAP_MODE_NEAREST,
        .addressModeU=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeV=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER,
        .addressModeW=VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE,
        .compareEnable=VK_TRUE,.compareOp=VK_COMPARE_OP_LESS,
        .minLod=0,.maxLod=0,.borderColor=VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE};
    check(vkCreateSampler(device,&sampler,nullptr,&sampler_),"Comparison sampler creation failed");

    const VkDescriptorPoolSize pool_size{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,2};
    VkDescriptorPoolCreateInfo pool{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO,
        .maxSets=2,.poolSizeCount=1,.pPoolSizes=&pool_size};
    check(vkCreateDescriptorPool(device,&pool,nullptr,&pool_),"Shadow descriptor pool failed");
    const VkDescriptorSetLayoutBinding binding{0,VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,1,VK_SHADER_STAGE_VERTEX_BIT,nullptr};
    VkDescriptorSetLayoutCreateInfo set_info{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO,
        .bindingCount=1,.pBindings=&binding};
    check(vkCreateDescriptorSetLayout(device,&set_info,nullptr,&scene_layout_),"Shadow layout failed");
    const VkDescriptorSetLayout set_layouts[]{scene_layout_,scene_layout_};
    VkDescriptorSet sets[2]{};
    VkDescriptorSetAllocateInfo allocate{.sType=VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO,
        .descriptorPool=pool_,.descriptorSetCount=2,.pSetLayouts=set_layouts};
    check(vkAllocateDescriptorSets(device,&allocate,sets),"Shadow descriptor allocation failed");
    for(size_t i=0;i<maps_.size();++i) {
        maps_[i].set=sets[i];
        maps_[i].uniform=new veekay::graphics::Buffer(sizeof(veekay::mat4),nullptr,VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT);
        const VkDescriptorBufferInfo buffer{maps_[i].uniform->buffer,0,sizeof(veekay::mat4)};
        const VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet=sets[i],.dstBinding=0,.descriptorCount=1,
            .descriptorType=VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER,.pBufferInfo=&buffer};
        vkUpdateDescriptorSets(device,1,&write,0,nullptr);
    }
    const VkDescriptorSetLayout layouts[]{scene_layout_,model_layout};
    VkPipelineLayoutCreateInfo layout{.sType=VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO,
        .setLayoutCount=2,.pSetLayouts=layouts};
    check(vkCreatePipelineLayout(device,&layout,nullptr,&layout_),"Shadow pipeline layout failed");
    vertex_=load_vertex(shader_path);
    const VkPipelineShaderStageCreateInfo stage{.sType=VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO,
        .stage=VK_SHADER_STAGE_VERTEX_BIT,.module=vertex_,.pName="main"};
    const VkVertexInputBindingDescription vertex_binding{0,vertex_stride,VK_VERTEX_INPUT_RATE_VERTEX};
    const VkVertexInputAttributeDescription position{0,0,VK_FORMAT_R32G32B32_SFLOAT,0};
    const VkPipelineVertexInputStateCreateInfo input{.sType=VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO,
        .vertexBindingDescriptionCount=1,.pVertexBindingDescriptions=&vertex_binding,
        .vertexAttributeDescriptionCount=1,.pVertexAttributeDescriptions=&position};
    const VkPipelineInputAssemblyStateCreateInfo assembly{.sType=VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
        .topology=VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST};
    const VkPipelineViewportStateCreateInfo viewport{.sType=VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO,
        .viewportCount=1,.scissorCount=1};
    const VkPipelineRasterizationStateCreateInfo raster{.sType=VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO,
        .polygonMode=VK_POLYGON_MODE_FILL,.cullMode=VK_CULL_MODE_NONE,
        .frontFace=VK_FRONT_FACE_COUNTER_CLOCKWISE,.depthBiasEnable=VK_TRUE,.lineWidth=1};
    const VkPipelineMultisampleStateCreateInfo multisample{.sType=VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO,
        .rasterizationSamples=VK_SAMPLE_COUNT_1_BIT};
    const VkPipelineDepthStencilStateCreateInfo depth{.sType=VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO,
        .depthTestEnable=VK_TRUE,.depthWriteEnable=VK_TRUE,.depthCompareOp=VK_COMPARE_OP_LESS};
    const VkPipelineColorBlendStateCreateInfo blend{.sType=VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    const VkDynamicState dynamic_states[]{VK_DYNAMIC_STATE_VIEWPORT,VK_DYNAMIC_STATE_SCISSOR,VK_DYNAMIC_STATE_DEPTH_BIAS};
    const VkPipelineDynamicStateCreateInfo dynamic{.sType=VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO,
        .dynamicStateCount=3,.pDynamicStates=dynamic_states};
    // Dynamic Rendering: a format description, no VkRenderPass and no color attachment.
    const VkPipelineRenderingCreateInfo formats{.sType=VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO,
        .depthAttachmentFormat=format_};
    const VkGraphicsPipelineCreateInfo pipeline{.sType=VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO,
        .pNext=&formats,.stageCount=1,.pStages=&stage,.pVertexInputState=&input,
        .pInputAssemblyState=&assembly,.pViewportState=&viewport,.pRasterizationState=&raster,
        .pMultisampleState=&multisample,.pDepthStencilState=&depth,.pColorBlendState=&blend,
        .pDynamicState=&dynamic,.layout=layout_,.renderPass=VK_NULL_HANDLE};
    check(vkCreateGraphicsPipelines(device,VK_NULL_HANDLE,1,&pipeline,nullptr,&pipeline_),"Dynamic shadow pipeline failed");
}

void Renderer::create_map(Map& map) {
    const VkDevice device=veekay::app.vk_device;
    const VkImageCreateInfo image{.sType=VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO,
        .imageType=VK_IMAGE_TYPE_2D,.format=format_,.extent={size,size,1},.mipLevels=1,.arrayLayers=1,
        .samples=VK_SAMPLE_COUNT_1_BIT,.tiling=VK_IMAGE_TILING_OPTIMAL,
        .usage=VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT|VK_IMAGE_USAGE_SAMPLED_BIT,
        .sharingMode=VK_SHARING_MODE_EXCLUSIVE,.initialLayout=VK_IMAGE_LAYOUT_UNDEFINED};
    check(vkCreateImage(device,&image,nullptr,&map.image),"Shadow depth image creation failed");
    VkMemoryRequirements requirements{};vkGetImageMemoryRequirements(device,map.image,&requirements);
    VkPhysicalDeviceMemoryProperties properties{};
    vkGetPhysicalDeviceMemoryProperties(veekay::app.vk_physical_device,&properties);
    uint32_t index=std::numeric_limits<uint32_t>::max();
    for(uint32_t i=0;i<properties.memoryTypeCount;++i)
        if((requirements.memoryTypeBits&(1u<<i)) &&
           (properties.memoryTypes[i].propertyFlags&VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {index=i;break;}
    if(index==std::numeric_limits<uint32_t>::max()) throw std::runtime_error("No GPU memory for shadow map");
    const VkMemoryAllocateInfo allocation{.sType=VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO,
        .allocationSize=requirements.size,.memoryTypeIndex=index};
    check(vkAllocateMemory(device,&allocation,nullptr,&map.memory),"Shadow memory allocation failed");
    check(vkBindImageMemory(device,map.image,map.memory,0),"Shadow memory binding failed");
    const VkImageViewCreateInfo view{.sType=VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO,
        .image=map.image,.viewType=VK_IMAGE_VIEW_TYPE_2D,.format=format_,
        .subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1}};
    check(vkCreateImageView(device,&view,nullptr,&map.view),"Shadow depth view failed");
}

void Renderer::bind_maps(VkDescriptorSet scene_set,uint32_t sun_binding,uint32_t spot_binding) {
    const uint32_t bindings[]{sun_binding,spot_binding};
    for(size_t i=0;i<maps_.size();++i) {
        const VkDescriptorImageInfo image{sampler_,maps_[i].view,VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        const VkWriteDescriptorSet write{.sType=VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET,
            .dstSet=scene_set,.dstBinding=bindings[i],.descriptorCount=1,
            .descriptorType=VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER,.pImageInfo=&image};
        vkUpdateDescriptorSets(veekay::app.vk_device,1,&write,0,nullptr);
    }
}

void Renderer::record(VkCommandBuffer cmd,const std::array<veekay::mat4,2>& matrices,
    const DrawScene& draw_scene,float constant_bias,float slope_bias) {
    for(size_t i=0;i<maps_.size();++i) {
        auto& map=maps_[i];
        std::memcpy(map.uniform->mapped_region,&matrices[i],sizeof(veekay::mat4));
        VkImageMemoryBarrier barrier{.sType=VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
            .srcAccessMask=map.initialized?VK_ACCESS_SHADER_READ_BIT:0u,
            .dstAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT|VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
            .oldLayout=map.initialized?VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL:VK_IMAGE_LAYOUT_UNDEFINED,
            .newLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .srcQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,.dstQueueFamilyIndex=VK_QUEUE_FAMILY_IGNORED,
            .image=map.image,.subresourceRange={VK_IMAGE_ASPECT_DEPTH_BIT,0,1,0,1}};
        vkCmdPipelineBarrier(cmd,map.initialized?VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT:VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            0,0,nullptr,0,nullptr,1,&barrier);
        const VkRenderingAttachmentInfo depth{.sType=VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO,
            .imageView=map.view,.imageLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL,
            .loadOp=VK_ATTACHMENT_LOAD_OP_CLEAR,.storeOp=VK_ATTACHMENT_STORE_OP_STORE,
            .clearValue={.depthStencil={1,0}}};
        const VkRenderingInfo rendering{.sType=VK_STRUCTURE_TYPE_RENDERING_INFO,
            .renderArea={.offset={0,0},.extent={size,size}},.layerCount=1,.pDepthAttachment=&depth};
        vkCmdBeginRendering(cmd,&rendering);
        const VkViewport viewport{0,0,float(size),float(size),0,1};
        const VkRect2D scissor{{0,0},{size,size}};
        vkCmdSetViewport(cmd,0,1,&viewport);vkCmdSetScissor(cmd,0,1,&scissor);
        vkCmdSetDepthBias(cmd,constant_bias,0,slope_bias);
        vkCmdBindPipeline(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,pipeline_);
        vkCmdBindDescriptorSets(cmd,VK_PIPELINE_BIND_POINT_GRAPHICS,layout_,0,1,&map.set,0,nullptr);
        draw_scene(cmd,layout_);
        vkCmdEndRendering(cmd);
        barrier.srcAccessMask=VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        barrier.dstAccessMask=VK_ACCESS_SHADER_READ_BIT;
        barrier.oldLayout=VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        barrier.newLayout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT|VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT,
            VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,0,0,nullptr,0,nullptr,1,&barrier);
        map.initialized=true;
    }
}

Renderer::~Renderer() {
    const VkDevice device=veekay::app.vk_device;
    vkDestroyPipeline(device,pipeline_,nullptr);vkDestroyPipelineLayout(device,layout_,nullptr);
    vkDestroyShaderModule(device,vertex_,nullptr);vkDestroyDescriptorPool(device,pool_,nullptr);
    vkDestroyDescriptorSetLayout(device,scene_layout_,nullptr);vkDestroySampler(device,sampler_,nullptr);
    for(auto& map:maps_) {
        delete map.uniform;vkDestroyImageView(device,map.view,nullptr);
        vkDestroyImage(device,map.image,nullptr);vkFreeMemory(device,map.memory,nullptr);
    }
}

} // namespace shadow
