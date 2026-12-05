#pragma once

// Decoding of EXT_meshopt_compression / KHR_meshopt_compression buffer views.

#include <cstddef>
#include <span>
#include <vector>

namespace AssetProcessing
{
enum class MeshoptMode
{
	Attributes,
	Triangles,
	Indices,
};

enum class MeshoptFilter
{
	None,
	Octahedral,
	Quaternion,
	Exponential,
	Color,
};

// Decodes count elements of byte_stride bytes each and applies the filter.
std::vector<std::byte> decode_meshopt_view(
	std::span<const std::byte> compressed,
	size_t count,
	size_t byte_stride,
	MeshoptMode mode,
	MeshoptFilter filter);
}
