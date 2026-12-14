#pragma once

#include <veekay/veekay.hpp>
#include <array>
#include <functional>

namespace shadow {

// Column vectors, forward +Z, Vulkan depth interval [0,1].
veekay::mat4 look_at(veekay::vec3 eye, veekay::vec3 target);
veekay::mat4 orthographic(float half_size, float near_plane, float far_plane);

class Renderer {
public:
    static constexpr uint32_t size=2048;
    using DrawScene=std::function<void(VkCommandBuffer,VkPipelineLayout)>;

    Renderer(VkDescriptorSetLayout model_layout, uint32_t vertex_stride, const char* shader_path);
    ~Renderer();
    Renderer(const Renderer&)=delete;
    Renderer& operator=(const Renderer&)=delete;

    void bind_maps(VkDescriptorSet scene_set, uint32_t sun_binding, uint32_t spot_binding);
    // The caller waits for previous GPU work before updating the shared resources.
    void record(VkCommandBuffer cmd, const std::array<veekay::mat4,2>& matrices,
                const DrawScene& draw_scene, float constant_bias, float slope_bias);
    bool linear_filter() const { return linear_; }

private:
    struct Map {
        VkImage image=VK_NULL_HANDLE;
        VkDeviceMemory memory=VK_NULL_HANDLE;
        VkImageView view=VK_NULL_HANDLE;
        veekay::graphics::Buffer* uniform=nullptr;
        VkDescriptorSet set=VK_NULL_HANDLE;
        bool initialized=false;
    };
    std::array<Map,2> maps_{}; // Directional sun, selected spotlight.
    VkFormat format_=VK_FORMAT_UNDEFINED;
    bool linear_=false;
    VkSampler sampler_=VK_NULL_HANDLE;
    VkDescriptorPool pool_=VK_NULL_HANDLE;
    VkDescriptorSetLayout scene_layout_=VK_NULL_HANDLE;
    VkPipelineLayout layout_=VK_NULL_HANDLE;
    VkPipeline pipeline_=VK_NULL_HANDLE;
    VkShaderModule vertex_=VK_NULL_HANDLE;

    void create_map(Map& map);
};

} // namespace shadow
