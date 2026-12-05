#pragma once

// DDS containers for 2D BC3, BC4 and BC5 images.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace AssetProcessing
{
enum class DdsFormat
{
	BC3,
	BC4,
	BC5,
};

struct DdsImage
{
	DdsFormat format = DdsFormat::BC3;
	uint32_t width = 0;
	uint32_t height = 0;
	// Byte size of each supplied level, base first; payload is their concatenation.
	std::vector<size_t> mip_sizes;
	std::span<const std::byte> payload;
};

// Accepts legacy DXT5, ATI1, BC4U, ATI2 and BC5U FourCCs, and DX10 headers with
// BC3_UNORM, BC3_UNORM_SRGB, BC4_UNORM or BC5_UNORM. Rejects cubemaps, volumes,
// arrays and other formats, naming the format. payload views into bytes.
DdsImage read_dds(std::span<const std::byte> bytes);

// Writes BC3 with a legacy DXT5 header, and BC4 and BC5 with DX10 BC4_UNORM and
// BC5_UNORM headers.
std::vector<std::byte> write_dds(
	DdsFormat format,
	uint32_t width,
	uint32_t height,
	std::span<const std::vector<std::byte>> levels);
}
