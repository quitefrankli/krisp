#pragma once

// Experimental backend ABI. Only C types and raw Vulkan handles cross this
// interface; the backend owns its modern Vulkan headers, loader and NR types.
#include <stddef.h>
#include <stdint.h>
#include <vulkan/vulkan_core.h>

#define KRISP_NR_ABI_VERSION 1u

typedef struct KrispNrApi
{
	uint32_t abi_version;
	// Accepts the engine's Features2 -> Vulkan13 -> remaining-features chain.
	// Adds NR requirements without changing the caller's create info or chain.
	int (*create_device)(VkInstance, VkPhysicalDevice, const VkDeviceCreateInfo*,
		VkDevice*, char* error, size_t error_capacity);
	// Scene views are immutable, shader-read-only RGBA16F images, all at extent.
	// All recorded work must execute on queue_family/index 0, in submission order.
	void* (*create_pass)(VkInstance, VkPhysicalDevice, VkDevice, uint32_t queue_family,
		const char* model_directory, const char* kernel_directory,
		uint32_t width, uint32_t height, const VkImageView* scene_views,
		uint32_t scene_count, char* error, size_t error_capacity);
	// Caller must wait for all uses before destruction (including resize).
	void (*destroy_pass)(void*);
	// Backend-owned RGBA16F image/view on the engine device, layout GENERAL.
	VkImageView (*output_view)(void*);
	// Outside a rendering scope. Records preprocess -> network -> composite and
	// barriers to fragment sampling; no submit, wait, CPU readback or history.
	int (*record)(void*, VkCommandBuffer, uint32_t scene_index,
		float exposure_ev, float strength, char* error, size_t error_capacity);
} KrispNrApi;

typedef const KrispNrApi* (*KrispNrGetApi)(uint32_t abi_version);
