#pragma once

#include <vulkan/vulkan.h>
#include <fmt/core.h>

#include <stdexcept>
#include <string_view>

// Throws when a Vulkan call did not succeed. `operation` names the call.
inline void check_vk(const VkResult result, const std::string_view operation)
{
	if (result != VK_SUCCESS)
		throw std::runtime_error(fmt::format("{} failed with VkResult {}", operation, static_cast<int>(result)));
}
