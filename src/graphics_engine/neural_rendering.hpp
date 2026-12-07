#pragma once

#include "neural_rendering_options.hpp"

#include <vulkan/vulkan_core.h>
#include <memory>
#include <optional>
#include <vector>

// Owns backend loading, device requirements and extent-dependent NR resources.
// All calls are on the graphics thread. release() requires the device to be
// idle and must run before the device is destroyed.
class NeuralRendering
{
public:
	explicit NeuralRendering(const std::optional<NeuralRenderingOptions>& options);
	~NeuralRendering();
	NeuralRendering(const NeuralRendering&) = delete;
	NeuralRendering& operator=(const NeuralRendering&) = delete;
	bool enabled() const { return impl != nullptr; }
	bool allocated() const;
	VkDevice create_device(VkInstance instance, VkPhysicalDevice physical,
		const VkDeviceCreateInfo& info);
	void allocate(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
		uint32_t queue_family, VkExtent2D extent, const std::vector<VkImageView>& scene_views);
	void release();
	VkImageView output_view() const;
	void record(VkCommandBuffer commands, uint32_t scene_index, float exposure_ev, bool active);

private:
	struct Impl;
	std::unique_ptr<Impl> impl;
};
