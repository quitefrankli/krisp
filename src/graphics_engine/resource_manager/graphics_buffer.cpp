#include "graphics_buffer.hpp"

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <stdexcept>
#include <utility>


GraphicsBuffer::GraphicsBuffer(
	VkBuffer buffer,
	VmaAllocation allocation,
	VmaAllocator allocator,
	uint32_t capacity,
	uint32_t alignment,
	std::string name) :
	buffer(buffer),
	allocation(allocation),
	allocator(allocator),
	filled_capacity(0),
	capacity(capacity),
	alignment(alignment),
	name(std::move(name))
{
	insert_free_range(0, capacity);
}

GraphicsBuffer::GraphicsBuffer(GraphicsBuffer&& other) noexcept :
	filled_slots(std::move(other.filled_slots)),
	free_ranges(std::move(other.free_ranges)),
	free_ranges_by_size(std::move(other.free_ranges_by_size)),
	buffer(other.buffer),
	allocation(other.allocation),
	allocator(other.allocator),
	mapped_data(other.mapped_data),
	filled_capacity(other.filled_capacity),
	capacity(other.capacity),
	alignment(other.alignment),
	name(std::move(other.name))
{
	other.buffer = nullptr;
	other.allocation = nullptr;
	other.allocator = nullptr;
	other.mapped_data = nullptr;
	other.filled_capacity = 0;
	other.capacity = 0;
}

GraphicsBuffer& GraphicsBuffer::operator=(GraphicsBuffer&& other) noexcept
{
	if (this == &other)
	{
		return *this;
	}

	destroy();
	buffer = other.buffer;
	allocation = other.allocation;
	allocator = other.allocator;
	mapped_data = other.mapped_data;
	capacity = other.capacity;
	filled_capacity = other.filled_capacity;
	alignment = other.alignment;
	name = std::move(other.name);
	filled_slots = std::move(other.filled_slots);
	free_ranges = std::move(other.free_ranges);
	free_ranges_by_size = std::move(other.free_ranges_by_size);

	other.buffer = VK_NULL_HANDLE;
	other.allocation = VK_NULL_HANDLE;
	other.allocator = VK_NULL_HANDLE;
	other.mapped_data = nullptr;
	other.filled_capacity = 0;
	other.capacity = 0;
	return *this;
}

GraphicsBuffer::~GraphicsBuffer()
{
	destroy();
}

void GraphicsBuffer::destroy()
{
	if (mapped_data && allocation && allocator)
	{
		vmaUnmapMemory(allocator, allocation);
	}
	if (buffer && allocation && allocator)
	{
		vmaDestroyBuffer(allocator, buffer, allocation);
	}

	buffer = VK_NULL_HANDLE;
	allocation = VK_NULL_HANDLE;
	allocator = VK_NULL_HANDLE;
	mapped_data = nullptr;
}

void GraphicsBuffer::free_slot(const SlotID slot_id)
{
	auto it = filled_slots.find(slot_id);
	if (it == filled_slots.end())
	{
		throw std::runtime_error("GraphicsBuffer::free_slot: Slot not found!");
	}

	const Slot slot = it->second;
	filled_slots.erase(it);
	filled_capacity -= slot.capacity;
	release_range(slot.offset, slot.capacity);
}

void GraphicsBuffer::insert_free_range(const uint32_t offset, const uint32_t size)
{
	free_ranges.emplace(offset, size);
	free_ranges_by_size.emplace(size, offset);
}

void GraphicsBuffer::erase_free_range(const FreeRanges::iterator range)
{
	free_ranges_by_size.erase({ range->second, range->first });
	free_ranges.erase(range);
}

void GraphicsBuffer::release_range(uint32_t offset, uint32_t size)
{
	if (const auto after = free_ranges.lower_bound(offset);
		after != free_ranges.end() && after->first == offset + size)
	{
		size += after->second;
		erase_free_range(after);
	}
	if (const auto after = free_ranges.lower_bound(offset); after != free_ranges.begin())
	{
		const auto before = std::prev(after);
		if (before->first + before->second == offset)
		{
			offset = before->first;
			size += before->second;
			erase_free_range(before);
		}
	}
	insert_free_range(offset, size);
}

void GraphicsBuffer::grow(GraphicsBuffer&& larger)
{
	if (larger.capacity <= capacity || larger.filled_capacity != 0 || larger.alignment != alignment)
		throw std::invalid_argument("GraphicsBuffer::grow: replacement must be a larger, empty buffer with the same alignment");

	const size_t old_capacity = capacity;
	destroy();
	buffer = std::exchange(larger.buffer, VK_NULL_HANDLE);
	allocation = std::exchange(larger.allocation, VK_NULL_HANDLE);
	allocator = std::exchange(larger.allocator, VK_NULL_HANDLE);
	capacity = std::exchange(larger.capacity, 0);
	larger.free_ranges.clear();
	larger.free_ranges_by_size.clear();

	release_range(static_cast<uint32_t>(old_capacity), static_cast<uint32_t>(capacity - old_capacity));
}

uint32_t GraphicsBuffer::aligned_size(const uint32_t size) const
{
	// for alignment, we need to round up the size
	// nice trick that only works with powers of 2: https://stackoverflow.com/questions/3407012/rounding-up-to-the-nearest-multiple-of-a-number
	assert(alignment > 0 && (alignment & (alignment - 1)) == 0); // alignment must be a power of 2
	return (size + alignment - 1) & ~(alignment - 1);
}

bool GraphicsBuffer::fits(const uint32_t size) const
{
	return free_ranges_by_size.lower_bound({ aligned_size(size), 0 }) != free_ranges_by_size.end();
}

GraphicsBuffer::offset_t GraphicsBuffer::reserve_slot(const SlotID id, uint32_t size)
{
	if (filled_slots.find(id) != filled_slots.end())
	{
		throw std::runtime_error("Slot already exists!");
	}

	const uint32_t slot_capacity = aligned_size(size);

	// Best fit: the smallest free range that holds the slot, lowest offset among equals.
	const auto best = free_ranges_by_size.lower_bound({ slot_capacity, 0 });
	if (best == free_ranges_by_size.end())
	{
		throw std::runtime_error("No free slot found!");
	}

	const auto [range_size, offset] = *best;
	erase_free_range(free_ranges.find(offset));
	if (range_size > slot_capacity)
		insert_free_range(offset + slot_capacity, range_size - slot_capacity);

	filled_slots[id] = Slot{ .offset = offset, .size = size, .capacity = slot_capacity };
	filled_capacity += slot_capacity;

	return offset;
}

GraphicsBuffer::offset_t GraphicsBuffer::get_offset(const SlotID id) const
{
	auto it = filled_slots.find(id);
	if (it == filled_slots.end())
	{
		throw std::runtime_error("GraphicsBuffer::get_offset: Slot not found!");
	}

	return it->second.offset;
}

GraphicsBuffer::Slot GraphicsBuffer::get_slot(const SlotID id) const
{
	auto it = filled_slots.find(id);
	if (it == filled_slots.end())
	{
		throw std::runtime_error("GraphicsBuffer::get_slot: Slot not found!");
	}

	return it->second;
}

void* GraphicsBuffer::map()
{
	if (!allocation || !allocator)
	{
		throw std::runtime_error("GraphicsBuffer::map: buffer allocation is unavailable!");
	}

	if (!mapped_data && vmaMapMemory(allocator, allocation, &mapped_data) != VK_SUCCESS)
	{
		throw std::runtime_error("GraphicsBuffer::map: failed to map memory!");
	}
	return mapped_data;
}

void GraphicsBuffer::flush(const VkDeviceSize offset, const VkDeviceSize size)
{
	if (!allocation || !allocator || vmaFlushAllocation(allocator, allocation, offset, size) != VK_SUCCESS)
	{
		throw std::runtime_error("GraphicsBuffer::flush: failed to flush allocation!");
	}
}

void GraphicsBuffer::invalidate(const VkDeviceSize offset, const VkDeviceSize size)
{
	if (!allocation || !allocator || vmaInvalidateAllocation(allocator, allocation, offset, size) != VK_SUCCESS)
	{
		throw std::runtime_error("GraphicsBuffer::invalidate: failed to invalidate allocation!");
	}
}

std::byte* GraphicsBuffer::map_slot(const SlotID id)
{
	return static_cast<std::byte*>(map()) + get_slot(id).offset;
}

void GraphicsBuffer::flush_slot(const SlotID id)
{
	const auto slot = get_slot(id);
	flush(slot.offset, slot.size);
}
