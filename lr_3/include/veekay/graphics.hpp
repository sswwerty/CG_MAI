#pragma once

#include <vulkan/vulkan_core.h>

namespace veekay::graphics {

struct Buffer {
	VkBuffer buffer;
	VkDeviceMemory memory;
	void* mapped_region;

	Buffer(size_t size, const void* data,
	       VkBufferUsageFlags usage,
	       VkMemoryPropertyFlags memory_flags = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
	                                          VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
	~Buffer();

	static size_t structureAlignment(size_t struct_size);
};

struct Texture {
	uint32_t width;
	uint32_t height;
	uint32_t mip_levels;
	VkFormat format;

	VkImage image;
	VkImageView view;
	VkDeviceMemory memory;

	Buffer* staging;

	Texture(VkCommandBuffer cmd,
	        uint32_t width, uint32_t height,
	        VkFormat format,
	        const void* pixels);
	~Texture();
};

} // namespace veekay::graphics
