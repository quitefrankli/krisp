#pragma once

#include <vulkan/vulkan.hpp>
#include <vk_mem_alloc.h>
#include <glm/ext/vector_uint3.hpp>


class GraphicsEngineTextureManager;

// A GPU image and its view. Samplers are shared by the texture manager and chosen
// by each binding, since one texture can be sampled in several ways.
struct GraphicsEngineTexture
{
public:
	GraphicsEngineTexture(
		VkImage texture_image,
		VmaAllocation allocation,
		VkImageView texture_image_view,
		const glm::uvec3& dimensions);
	GraphicsEngineTexture(GraphicsEngineTexture&& other) noexcept;
	~GraphicsEngineTexture();

	void destroy(VkDevice device, VmaAllocator allocator);

	VkImageView get_texture_image_view() const { return texture_image_view; }

	uint32_t get_width() const { return dimensions.x; }
	uint32_t get_height() const { return dimensions.y; }
	uint32_t get_depth() const { return dimensions.z; }

private:
	// while shaders can access pixel values in the buffer,
	// it's better to use Vk Image Objects as there are some optimisations due
	// to the 2D nature of textures
	VkImage texture_image = nullptr;
	
	VkImageView texture_image_view = nullptr;
	VmaAllocation allocation = nullptr;
	const glm::uvec3 dimensions;
};
