#include "graphics_engine/queues.hpp"

#include <gtest/gtest.h>

#include <vector>


namespace
{
VkQueueFamilyProperties family(const VkQueueFlags flags)
{
	VkQueueFamilyProperties properties{};
	properties.queueFlags = flags;
	properties.queueCount = 1;
	return properties;
}
}

TEST(QueueFamilySelection, uses_the_graphics_family_for_presentation_when_it_can_present)
{
	const std::vector families{ family(VK_QUEUE_GRAPHICS_BIT), family(VK_QUEUE_TRANSFER_BIT) };
	const auto indices = select_queue_families(families, [](uint32_t index) { return index == 0; });
	EXPECT_EQ(indices.graphicsFamily, 0u);
	EXPECT_EQ(indices.presentFamily, 0u);
}

TEST(QueueFamilySelection, prefers_a_family_supporting_both_operations)
{
	const std::vector families{
		family(VK_QUEUE_GRAPHICS_BIT), family(VK_QUEUE_COMPUTE_BIT), family(VK_QUEUE_GRAPHICS_BIT) };
	const auto indices = select_queue_families(families, [](uint32_t index) { return index != 0; });
	EXPECT_EQ(indices.graphicsFamily, 2u);
	EXPECT_EQ(indices.presentFamily, 2u);
}

TEST(QueueFamilySelection, falls_back_to_separate_families)
{
	const std::vector families{ family(VK_QUEUE_GRAPHICS_BIT), family(VK_QUEUE_COMPUTE_BIT) };
	const auto indices = select_queue_families(families, [](uint32_t index) { return index == 1; });
	EXPECT_EQ(indices.graphicsFamily, 0u);
	EXPECT_EQ(indices.presentFamily, 1u);
	EXPECT_FALSE(select_queue_families(families, [](uint32_t) { return false; }).isComplete());
}
