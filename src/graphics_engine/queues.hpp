/*
	Everything in Vulkan uses a queue, for piping commands around etc
*/

#pragma once

#include <vulkan/vulkan.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <span>


struct QueueFamilyIndices {
	std::optional<uint32_t> graphicsFamily;
	std::optional<uint32_t> presentFamily; // as in present image to the window surface

	bool isComplete() const
	{
		return graphicsFamily.has_value() && presentFamily.has_value();
	}
};

// Prefers one family that supports both graphics and presentation, so images
// need no ownership transfer; otherwise picks the first family of each kind.
inline QueueFamilyIndices select_queue_families(
	const std::span<const VkQueueFamilyProperties> families,
	const std::function<bool(uint32_t)>& supports_present)
{
	QueueFamilyIndices indices;
	for (uint32_t index = 0; index < families.size(); ++index)
	{
		const bool graphics = (families[index].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0;
		const bool present = supports_present(index);
		if (graphics && present)
			return { index, index };
		if (graphics && !indices.graphicsFamily)
			indices.graphicsFamily = index;
		if (present && !indices.presentFamily)
			indices.presentFamily = index;
	}
	return indices;
}
