#include "meshopt.hpp"
#include "asset_processing_error.hpp"

#include <meshoptimizer.h>

#include <limits>

namespace AssetProcessing
{
namespace
{
// The element sizes meshoptimizer's decoders and filters accept.
bool supports_stride(const MeshoptMode mode, const MeshoptFilter filter, const size_t byte_stride)
{
	if (mode != MeshoptMode::Attributes)
		return filter == MeshoptFilter::None && (byte_stride == 2 || byte_stride == 4);
	if (byte_stride == 0 || byte_stride > 256 || byte_stride % 4 != 0)
		return false;
	switch (filter)
	{
	case MeshoptFilter::None:
	case MeshoptFilter::Exponential:
		return true;
	case MeshoptFilter::Octahedral:
	case MeshoptFilter::Color:
		return byte_stride == 4 || byte_stride == 8;
	case MeshoptFilter::Quaternion:
		return byte_stride == 8;
	}
	return false;
}

int decode(
	std::vector<std::byte>& decoded,
	const std::span<const std::byte> compressed,
	const size_t count,
	const size_t byte_stride,
	const MeshoptMode mode)
{
	const auto* input = reinterpret_cast<const unsigned char*>(compressed.data());
	switch (mode)
	{
	case MeshoptMode::Attributes:
		return meshopt_decodeVertexBuffer(decoded.data(), count, byte_stride, input, compressed.size());
	case MeshoptMode::Triangles:
		return meshopt_decodeIndexBuffer(decoded.data(), count, byte_stride, input, compressed.size());
	case MeshoptMode::Indices:
		return meshopt_decodeIndexSequence(decoded.data(), count, byte_stride, input, compressed.size());
	}
	return -1;
}
}

std::vector<std::byte> decode_meshopt_view(
	const std::span<const std::byte> compressed,
	const size_t count,
	const size_t byte_stride,
	const MeshoptMode mode,
	const MeshoptFilter filter)
{
	if (!supports_stride(mode, filter, byte_stride))
		throw AssetProcessingError("meshopt data has an unsupported byte stride or filter");
	if (count > std::numeric_limits<size_t>::max() / byte_stride)
		throw AssetProcessingError("meshopt data has an inconsistent decoded size");

	std::vector<std::byte> decoded(count * byte_stride);
	if (decode(decoded, compressed, count, byte_stride, mode) != 0)
		throw AssetProcessingError("meshopt data could not be decoded");

	switch (filter)
	{
	case MeshoptFilter::None:
		break;
	case MeshoptFilter::Octahedral:
		meshopt_decodeFilterOct(decoded.data(), count, byte_stride);
		break;
	case MeshoptFilter::Quaternion:
		meshopt_decodeFilterQuat(decoded.data(), count, byte_stride);
		break;
	case MeshoptFilter::Exponential:
		meshopt_decodeFilterExp(decoded.data(), count, byte_stride);
		break;
	case MeshoptFilter::Color:
		meshopt_decodeFilterColor(decoded.data(), count, byte_stride);
		break;
	}
	return decoded;
}
}
