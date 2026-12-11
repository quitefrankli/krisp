#include "graphics_buffer_manager.hpp"
#include "graphics_engine/graphics_engine.hpp"
#include "graphics_engine/vulkan_result.hpp"
#include "renderable/mesh.hpp"

#include <fmt/core.h>

#include <algorithm>
#include <limits>
#include <numeric>
#include <utility>


GraphicsBufferManager::GraphicsBufferManager(GraphicsEngine& engine) :
	GraphicsEngineBaseModule(engine),
	vertex_buffer(create_buffer(
		engine.get_runtime_options().vertex_buffer_bytes.value_or(VERTEX_BUFFER_CAPACITY),
		VERTEX_BUFFER_USAGE_FLAGS, 
		VERTEX_BUFFER_MEMORY_FLAGS, 
		4, 
		"vertex_buffer")),
	index_buffer(create_buffer(
		engine.get_runtime_options().index_buffer_bytes.value_or(INDEX_BUFFER_CAPACITY),
		INDEX_BUFFER_USAGE_FLAGS, 
		INDEX_BUFFER_MEMORY_FLAGS, 
		4, 
		"index_buffer")),
	uniform_buffer(create_buffer(
		UNIFORM_BUFFER_CAPACITY, 
		UNIFORM_BUFFER_USAGE_FLAGS, 
		UNIFORM_BUFFER_MEMORY_FLAGS, 
		engine.get_device_module().get_physical_device_properties().properties.limits.minUniformBufferOffsetAlignment,
		"uniform_buffer")),
	materials_buffer(create_buffer(
		MATERIALS_BUFFER_CAPACITY, 
		MATERIALS_BUFFER_USAGE_FLAGS, 
		MATERIALS_BUFFER_MEMORY_FLAGS, 
		engine.get_device_module().get_physical_device_properties().properties.limits.minStorageBufferOffsetAlignment,
		"materials_buffer")),
	global_uniform_buffer(create_buffer(
		GLOBAL_UNIFORM_BUFFER_CAPACITY, 
		GLOBAL_UNIFORM_BUFFER_USAGE_FLAGS, 
		GLOBAL_UNIFORM_BUFFER_MEMORY_FLAGS,
		engine.get_device_module().get_physical_device_properties().properties.limits.minUniformBufferOffsetAlignment,
		"global_uniform_buffer")),
	// For ray tracing:
	// mapping_buffer(create_buffer(
	// 	MAPPING_BUFFER_CAPACITY,
	// 	MAPPING_BUFFER_USAGE_FLAGS,
	// 	MAPPING_BUFFER_MEMORY_FLAGS,
	// 	1,
	// 	"mapping_buffer"), sizeof(SDS::BufferMapEntry)),
	staging_buffer(create_buffer(
		INITIAL_STAGING_BUFFER_CAPACITY, 
		STAGING_BUFFER_USAGE_FLAGS, 
		STAGING_BUFFER_MEMORY_FLAGS, 
		1, 
		"staging_buffer")),
	bone_buffer(create_buffer(
		BONE_BUFFER_CAPACITY, 
		BONE_BUFFER_USAGE_FLAGS, 
		BONE_BUFFER_MEMORY_FLAGS, 
		engine.get_device_module().get_physical_device_properties().properties.limits.minStorageBufferOffsetAlignment,
		"bone_buffer"))
{
	// reserve the first slot in the global uniform buffer for gubo (we only ever use 1 slot)
	for (uint32_t frame_idx = 0; frame_idx < CSTS::UPPERBOUND_SWAPCHAIN_IMAGES; ++frame_idx)
	{
		global_uniform_buffer.reserve_slot(frame_idx, sizeof(SDS::GlobalData));
	}

	const VkFenceCreateInfo fence_info{ .sType = VK_STRUCTURE_TYPE_FENCE_CREATE_INFO };
	check_vk(vkCreateFence(get_logical_device(), &fence_info, nullptr, &upload_fence), "vkCreateFence");
}

// An unsubmitted upload batch is discarded: its command buffer is freed with the command pool.
GraphicsBufferManager::~GraphicsBufferManager()
{
	vkDestroyFence(get_logical_device(), upload_fence, nullptr);
}

VkCommandBuffer GraphicsBufferManager::upload_commands()
{
	if (upload_command_buffer == VK_NULL_HANDLE)
	{
		VkCommandBuffer command_buffer = get_graphics_engine().get_rsrc_mgr().create_command_buffer();
		const VkCommandBufferBeginInfo begin_info{
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO,
			.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT };
		check_vk(vkBeginCommandBuffer(command_buffer, &begin_info), "vkBeginCommandBuffer");
		upload_command_buffer = command_buffer;
		return upload_command_buffer;
	}

	// Later uploads may rewrite what earlier ones in the batch wrote, such as a reused slot.
	const VkMemoryBarrier2 barrier{
		.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER_2,
		.srcStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
		.srcAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT,
		.dstStageMask = VK_PIPELINE_STAGE_2_COPY_BIT,
		.dstAccessMask = VK_ACCESS_2_TRANSFER_WRITE_BIT };
	const VkDependencyInfo dependency{
		.sType = VK_STRUCTURE_TYPE_DEPENDENCY_INFO,
		.memoryBarrierCount = 1,
		.pMemoryBarriers = &barrier };
	vkCmdPipelineBarrier2(upload_command_buffer, &dependency);
	return upload_command_buffer;
}

void GraphicsBufferManager::flush_uploads()
{
	if (upload_command_buffer == VK_NULL_HANDLE)
		return;

	// Clear the batch first so that a failure cannot leave a half-submitted batch to reuse.
	const VkCommandBuffer command_buffer = std::exchange(upload_command_buffer, VK_NULL_HANDLE);
	staging_used = 0;
	const VkDevice device = get_logical_device();
	const auto free_command_buffer = [&]
	{
		vkFreeCommandBuffers(device, get_graphics_engine().get_command_pool(), 1, &command_buffer);
	};
	try
	{
		check_vk(vkEndCommandBuffer(command_buffer), "vkEndCommandBuffer");
		const VkCommandBufferSubmitInfo command_buffer_info{
			.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO,
			.commandBuffer = command_buffer };
		const VkSubmitInfo2 submit_info{
			.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO_2,
			.commandBufferInfoCount = 1,
			.pCommandBufferInfos = &command_buffer_info };
		check_vk(vkResetFences(device, 1, &upload_fence), "vkResetFences");
		check_vk(vkQueueSubmit2(get_graphics_engine().get_graphics_queue(), 1, &submit_info, upload_fence),
			"vkQueueSubmit2");
		check_vk(vkWaitForFences(device, 1, &upload_fence, VK_TRUE, std::numeric_limits<uint64_t>::max()),
			"vkWaitForFences");
	}
	catch (...)
	{
		free_command_buffer();
		throw;
	}
	free_command_buffer();
}

VkDeviceSize GraphicsBufferManager::allocate_staging(const size_t size)
{
	// Satisfies the 4-byte buffer-to-image offset rule and the block size of common formats.
	constexpr VkDeviceSize alignment = 16;
	VkDeviceSize offset = (staging_used + alignment - 1) & ~(alignment - 1);
	if (offset + size > staging_buffer.get_capacity())
	{
		// Copies already recorded read the staging buffer, so it is reused or replaced only
		// once they complete.
		flush_uploads();
		offset = 0;
		if (staging_buffer.get_capacity() < size)
		{
			staging_buffer = create_buffer(
				std::max<size_t>(size, staging_buffer.get_capacity() * 2),
				STAGING_BUFFER_USAGE_FLAGS,
				STAGING_BUFFER_MEMORY_FLAGS,
				1,
				"staging_buffer");
		}
	}
	staging_used = offset + size;
	return offset;
}

void GraphicsBufferManager::write_to_buffer(RenderableFrameID id, const SDS::ObjectData& ubos)
{
	std::byte* mapped_memory = uniform_buffer.map_slot(id.get_underlying());
	*reinterpret_cast<SDS::ObjectData*>(mapped_memory) = ubos;
	uniform_buffer.flush_slot(id.get_underlying());
}

void GraphicsBufferManager::write_to_global_uniform_buffer(uint32_t id, const SDS::GlobalData& ubo)
{
	std::byte* mapped_memory = global_uniform_buffer.map_slot(id);
	*reinterpret_cast<SDS::GlobalData*>(mapped_memory) = ubo;
	global_uniform_buffer.flush_slot(id);
}

// For ray tracing:
// void GraphicsBufferManager::write_to_mapping_buffer(
// 	ObjectID id, const SDS::BufferMapEntry& entry)
// {
// 	mapping_buffer.decrease_free_capacity(sizeof(entry));
// 	stage_data_to_buffer(
// 		mapping_buffer.get_buffer(),
// 		mapping_buffer.get_slot_offset(id.get_underlying()),
// 		sizeof(entry),
// 		[&entry](std::byte* destination)
// 		{
// 			std::memcpy(destination, &entry, sizeof(entry));
// 		});
// 	update_buffer_stats();
// }

void GraphicsBufferManager::write_to_buffer(SkeletonFrameID id, const std::vector<SDS::Bone>& bones)
{
	assert(!bones.empty());
	std::byte* mapped_memory = bone_buffer.map_slot(id.get_underlying());
	std::memcpy(mapped_memory, bones.data(), bones.size() * sizeof(bones[0]));
	bone_buffer.flush_slot(id.get_underlying());
}

void GraphicsBufferManager::write_to_buffer(MaterialID id, const SDS::MaterialData& material)
{
	if (materials_buffer.has_slot(id.get_underlying()))
	{
		return;
	}

	reserve_buffer(materials_buffer, id.get_underlying(), sizeof(material));

	const auto slot = materials_buffer.get_slot(id.get_underlying());
	stage_data_to_buffer(materials_buffer.get_buffer(), slot.offset, slot.size,
	[&material](std::byte* destination)
	{
		std::memcpy(destination, &material, sizeof(material));
	});
}

void GraphicsBufferManager::write_to_buffer(MeshID id, const Mesh& mesh) 
{
	if (vertex_buffer.has_slot(id.get_underlying()))
	{
		return;
	}

	reserve_growable_buffer(vertex_buffer, id.get_underlying(), mesh.get_vertices_data_size(),
		VERTEX_BUFFER_USAGE_FLAGS, VERTEX_BUFFER_MEMORY_FLAGS);
	try
	{
		reserve_growable_buffer(index_buffer, id.get_underlying(), mesh.get_indices_data_size(),
			INDEX_BUFFER_USAGE_FLAGS, INDEX_BUFFER_MEMORY_FLAGS);
	}
	catch (...)
	{
		// The vertex slot marks the mesh as uploaded, so release it to allow a retry.
		free_buffer(vertex_buffer, id.get_underlying());
		throw;
	}

	const auto vertex_slot = vertex_buffer.get_slot(id.get_underlying());
	const auto index_slot = index_buffer.get_slot(id.get_underlying());

	stage_data_to_buffer(vertex_buffer.get_buffer(), vertex_slot.offset, vertex_slot.size,
	[&mesh](std::byte* destination)
	{
		std::memcpy(destination, mesh.get_vertices_data(), mesh.get_vertices_data_size());
	});

	stage_data_to_buffer(index_buffer.get_buffer(), index_slot.offset, index_slot.size,
	[&mesh](std::byte* destination)
	{
		std::memcpy(destination, mesh.get_indices_data(), mesh.get_indices_data_size());
	});
}

GraphicsBuffer GraphicsBufferManager::create_buffer(
	size_t size,
	VkBufferUsageFlags usage_flags,
	VkMemoryPropertyFlags memory_flags,
	uint32_t alignment,
	std::string name)
{
	VkBufferCreateInfo buffer_create_info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
	buffer_create_info.size = size;
	buffer_create_info.usage = usage_flags;
	buffer_create_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE; // will only be used in graphics queue

	VmaAllocationCreateInfo allocation_create_info{};
	allocation_create_info.usage = VMA_MEMORY_USAGE_AUTO;
	allocation_create_info.requiredFlags = memory_flags;
	if ((memory_flags & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) != 0)
	{
		allocation_create_info.flags =
			(usage_flags & VK_BUFFER_USAGE_TRANSFER_DST_BIT) != 0
				? VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT
				: VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
		if ((usage_flags & VK_BUFFER_USAGE_TRANSFER_DST_BIT) != 0)
		{
			allocation_create_info.preferredFlags = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
		}
	}

	VkBuffer buffer = VK_NULL_HANDLE;
	VmaAllocation allocation = VK_NULL_HANDLE;
	const VkResult result = vmaCreateBuffer(
		get_graphics_engine().get_allocator(),
		&buffer_create_info,
		&allocation_create_info,
		&buffer,
		&allocation,
		nullptr);
	if (result != VK_SUCCESS)
	{
		throw std::runtime_error(fmt::format(
			"GraphicsBufferManager::create_buffer: failed to create {} ({} bytes)", name, size));
	}

	return GraphicsBuffer(
		buffer, allocation, get_graphics_engine().get_allocator(), size, alignment, std::move(name));
}

void GraphicsBufferManager::stage_data_to_buffer(
	VkBuffer destination_buffer,
	const uint32_t destination_buffer_offset,
	const uint32_t size,
	const std::function<void(std::byte*)>& write_function)
{
	const VkDeviceSize staging_offset = allocate_staging(size);
	write_function(static_cast<std::byte*>(staging_buffer.map()) + staging_offset);
	staging_buffer.flush(staging_offset, size);

	const VkBufferCopy copy_region{
		.srcOffset = staging_offset,
		.dstOffset = destination_buffer_offset,
		.size = size };
	vkCmdCopyBuffer(upload_commands(), staging_buffer.get_buffer(), destination_buffer, 1, &copy_region);
}

void GraphicsBufferManager::stage_data_to_image(
	VkImage destination_image,
	const uint32_t width,
	const uint32_t height,
	const size_t size,
	const std::function<void(std::byte*)>& write_function,
	const uint32_t layer_count,
	const std::vector<size_t>& mip_sizes)
{
	const VkDeviceSize staging_offset = allocate_staging(size);
	write_function(static_cast<std::byte*>(staging_buffer.map()) + staging_offset);
	staging_buffer.flush(staging_offset, size);

	std::vector<VkBufferImageCopy> regions;
	const size_t region_count = mip_sizes.empty() ? 1 : mip_sizes.size();
	regions.reserve(region_count);
	VkDeviceSize offset = staging_offset;
	for (size_t mip = 0; mip < region_count; ++mip)
	{
		VkBufferImageCopy region{};
		region.bufferOffset = offset;
		region.imageSubresource.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
		region.imageSubresource.mipLevel = static_cast<uint32_t>(mip);
		region.imageSubresource.baseArrayLayer = 0;
		region.imageSubresource.layerCount = layer_count;
		region.imageExtent = {
			std::max(1u, width >> mip),
			std::max(1u, height >> mip),
			1
		};
		regions.push_back(region);
		offset += mip_sizes.empty() ? size : mip_sizes[mip];
	}

	vkCmdCopyBufferToImage(
		upload_commands(),
		staging_buffer.get_buffer(),
		destination_image,
		VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
		static_cast<uint32_t>(regions.size()),
		regions.data()
	);
}

void GraphicsBufferManager::reserve_buffer(
	GraphicsBuffer& buffer, const GraphicsBuffer::SlotID id, const size_t size)
{
	buffer.reserve_slot(id, size);
	update_buffer_stats();
}

void GraphicsBufferManager::reserve_growable_buffer(
	GraphicsBuffer& buffer,
	const GraphicsBuffer::SlotID id,
	const size_t size,
	const VkBufferUsageFlags usage_flags,
	const VkMemoryPropertyFlags memory_flags)
{
	// Slot offsets and sizes are 32-bit, so a buffer cannot exceed 4 GiB.
	constexpr uint64_t max_capacity = std::numeric_limits<uint32_t>::max() & ~uint64_t{ 3 };
	if (size > max_capacity)
		throw std::runtime_error(fmt::format("GraphicsBufferManager: {} cannot hold {} bytes", buffer.get_name(), size));
	if (!buffer.fits(static_cast<uint32_t>(size)))
	{
		const uint64_t capacity = buffer.get_capacity();
		const uint64_t required = capacity + size + buffer.get_alignment();
		if (required > max_capacity)
			throw std::runtime_error(fmt::format(
				"GraphicsBufferManager: {} cannot grow beyond {} bytes to hold {} more bytes",
				buffer.get_name(), max_capacity, size));
		const uint64_t new_capacity = std::min(std::max(capacity * 2, required), max_capacity);
		GraphicsBuffer larger = create_buffer(
			new_capacity, usage_flags, memory_flags, buffer.get_alignment(), buffer.get_name());

		// Single-time commands flush pending uploads into the old buffer and wait for the
		// graphics queue to idle, so once this copy completes no submitted work references
		// the old buffer, and command buffers are recorded afterwards with the new handle.
		VkCommandBuffer command_buffer = get_graphics_engine().begin_single_time_commands();
		const VkBufferCopy copy_region{ .srcOffset = 0, .dstOffset = 0, .size = capacity };
		vkCmdCopyBuffer(command_buffer, buffer.get_buffer(), larger.get_buffer(), 1, &copy_region);
		get_graphics_engine().end_single_time_commands(command_buffer);
		buffer.grow(std::move(larger));
	}
	reserve_buffer(buffer, id, size);
}

void GraphicsBufferManager::free_buffer(
	GraphicsBuffer& buffer, const GraphicsBuffer::SlotID id)
{
	if (!buffer.has_slot(id))
	{
		return;
	}
	
	buffer.free_slot(id);
	update_buffer_stats();
}

void GraphicsBufferManager::update_buffer_stats()
{
	std::vector<UiBufferCapacity> buffer_capacities =
	{
		{ vertex_buffer.get_filled_capacity(), vertex_buffer.get_capacity() },
		{ index_buffer.get_filled_capacity(), index_buffer.get_capacity() },
		{ uniform_buffer.get_filled_capacity(), uniform_buffer.get_capacity() },
		{ materials_buffer.get_filled_capacity(), materials_buffer.get_capacity() },
		// For ray tracing:
		// { mapping_buffer.get_filled_capacity(), mapping_buffer.get_capacity() },
		{ bone_buffer.get_filled_capacity(), bone_buffer.get_capacity() }
	};
	get_graphics_engine().get_ui_renderer().set_buffer_capacities(std::move(buffer_capacities));
}
