#include "dds.hpp"

#include "asset_processing_error.hpp"
#include "block_compression.hpp"

#include <algorithm>
#include <bit>
#include <cctype>
#include <limits>
#include <string>

namespace AssetProcessing
{
namespace
{
constexpr size_t HEADER_SIZE = 128;
constexpr size_t DX10_HEADER_SIZE = HEADER_SIZE + 20;

constexpr uint32_t DDS_MAGIC = 0x20534444; // "DDS "
constexpr uint32_t DDSD_CAPS = 0x1;
constexpr uint32_t DDSD_HEIGHT = 0x2;
constexpr uint32_t DDSD_WIDTH = 0x4;
constexpr uint32_t DDSD_PIXELFORMAT = 0x1000;
constexpr uint32_t DDSD_MIPMAPCOUNT = 0x20000;
constexpr uint32_t DDSD_LINEARSIZE = 0x80000;
constexpr uint32_t DDPF_FOURCC = 0x4;
constexpr uint32_t DDSCAPS_COMPLEX = 0x8;
constexpr uint32_t DDSCAPS_TEXTURE = 0x1000;
constexpr uint32_t DDSCAPS_MIPMAP = 0x400000;
constexpr uint32_t DDSCAPS2_CUBEMAP = 0x200;
constexpr uint32_t DDSCAPS2_VOLUME = 0x200000;

constexpr uint32_t four_cc(const char (&code)[5])
{
	return static_cast<uint32_t>(code[0]) | static_cast<uint32_t>(code[1]) << 8
		| static_cast<uint32_t>(code[2]) << 16 | static_cast<uint32_t>(code[3]) << 24;
}

constexpr uint32_t FOURCC_DXT5 = four_cc("DXT5");
constexpr uint32_t FOURCC_ATI1 = four_cc("ATI1");
constexpr uint32_t FOURCC_BC4U = four_cc("BC4U");
constexpr uint32_t FOURCC_ATI2 = four_cc("ATI2");
constexpr uint32_t FOURCC_BC5U = four_cc("BC5U");
constexpr uint32_t FOURCC_DX10 = four_cc("DX10");

constexpr uint32_t DXGI_FORMAT_BC3_UNORM = 77;
constexpr uint32_t DXGI_FORMAT_BC3_UNORM_SRGB = 78;
constexpr uint32_t DXGI_FORMAT_BC4_UNORM = 80;
constexpr uint32_t DXGI_FORMAT_BC5_UNORM = 83;
constexpr uint32_t D3D10_RESOURCE_DIMENSION_TEXTURE2D = 3;
constexpr uint32_t D3D10_RESOURCE_MISC_TEXTURECUBE = 0x4;

uint32_t read_u32(const std::span<const std::byte> bytes, const size_t offset)
{
	return std::to_integer<uint32_t>(bytes[offset])
		| std::to_integer<uint32_t>(bytes[offset + 1]) << 8
		| std::to_integer<uint32_t>(bytes[offset + 2]) << 16
		| std::to_integer<uint32_t>(bytes[offset + 3]) << 24;
}

void write_u32(std::vector<std::byte>& bytes, const size_t offset, const uint32_t value)
{
	for (size_t byte = 0; byte < 4; ++byte)
		bytes[offset + byte] = static_cast<std::byte>(value >> (byte * 8));
}

std::string four_cc_name(const uint32_t code)
{
	std::string name = "'";
	for (size_t byte = 0; byte < 4; ++byte)
	{
		const auto character = static_cast<unsigned char>(code >> (byte * 8));
		if (!std::isprint(character))
			return std::to_string(code);
		name += static_cast<char>(character);
	}
	return name + "'";
}

size_t block_bytes(const DdsFormat format)
{
	switch (format)
	{
	case DdsFormat::BC3:
		return BC3_BLOCK_BYTES;
	case DdsFormat::BC4:
		return BC4_BLOCK_BYTES;
	case DdsFormat::BC5:
		return BC5_BLOCK_BYTES;
	}
	throw AssetProcessingError("invalid DDS format");
}

uint32_t full_mip_count(const uint32_t width, const uint32_t height)
{
	return static_cast<uint32_t>(std::bit_width(std::max(width, height)));
}

DdsFormat read_dx10_format(const std::span<const std::byte> bytes)
{
	if (bytes.size() < DX10_HEADER_SIZE)
		throw AssetProcessingError("DDS DX10 header is truncated");
	if (read_u32(bytes, 132) != D3D10_RESOURCE_DIMENSION_TEXTURE2D
		|| (read_u32(bytes, 136) & D3D10_RESOURCE_MISC_TEXTURECUBE) != 0
		|| read_u32(bytes, 140) != 1)
		throw AssetProcessingError("only 2D DDS textures are supported, not cubemaps, volumes or arrays");
	switch (const uint32_t dxgi_format = read_u32(bytes, 128))
	{
	case DXGI_FORMAT_BC3_UNORM:
	case DXGI_FORMAT_BC3_UNORM_SRGB:
		return DdsFormat::BC3;
	case DXGI_FORMAT_BC4_UNORM:
		return DdsFormat::BC4;
	case DXGI_FORMAT_BC5_UNORM:
		return DdsFormat::BC5;
	default:
		throw AssetProcessingError("unsupported DDS DXGI format " + std::to_string(dxgi_format)
			+ "; only BC3, BC4 and BC5 are supported");
	}
}
}

DdsImage read_dds(const std::span<const std::byte> bytes)
{
	if (bytes.size() < HEADER_SIZE)
		throw AssetProcessingError("DDS header is truncated");
	if (read_u32(bytes, 0) != DDS_MAGIC || read_u32(bytes, 4) != 124 || read_u32(bytes, 76) != 32)
		throw AssetProcessingError("invalid DDS header");
	if (read_u32(bytes, 112) & (DDSCAPS2_CUBEMAP | DDSCAPS2_VOLUME))
		throw AssetProcessingError("only 2D DDS textures are supported, not cubemaps, volumes or arrays");

	DdsImage image;
	size_t payload_offset = HEADER_SIZE;
	switch (const uint32_t code = read_u32(bytes, 84))
	{
	case FOURCC_DXT5:
		image.format = DdsFormat::BC3;
		break;
	case FOURCC_ATI1:
	case FOURCC_BC4U:
		image.format = DdsFormat::BC4;
		break;
	case FOURCC_ATI2:
	case FOURCC_BC5U:
		image.format = DdsFormat::BC5;
		break;
	case FOURCC_DX10:
		image.format = read_dx10_format(bytes);
		payload_offset = DX10_HEADER_SIZE;
		break;
	default:
		throw AssetProcessingError("unsupported DDS FourCC " + four_cc_name(code)
			+ "; only BC3, BC4 and BC5 are supported");
	}

	image.width = read_u32(bytes, 16);
	image.height = read_u32(bytes, 12);
	if (image.width == 0 || image.height == 0)
		throw AssetProcessingError("DDS texture has invalid dimensions");
	const uint32_t mip_levels = std::max(1u, read_u32(bytes, 28));
	if (mip_levels > full_mip_count(image.width, image.height))
		throw AssetProcessingError("DDS texture has an invalid mip count");

	const size_t available = bytes.size() - payload_offset;
	size_t payload_size = 0;
	image.mip_sizes.reserve(mip_levels);
	for (uint32_t mip = 0; mip < mip_levels; ++mip)
	{
		const size_t size = block_compressed_size(
			std::max(1u, image.width >> mip), std::max(1u, image.height >> mip), block_bytes(image.format));
		if (size > available - payload_size)
			throw AssetProcessingError("DDS mip data is truncated");
		image.mip_sizes.push_back(size);
		payload_size += size;
	}
	image.payload = bytes.subspan(payload_offset, payload_size);
	return image;
}

std::vector<std::byte> write_dds(
	const DdsFormat format,
	const uint32_t width,
	const uint32_t height,
	const std::span<const std::vector<std::byte>> levels)
{
	if (width == 0 || height == 0)
		throw AssetProcessingError("DDS texture has invalid dimensions");
	if (levels.empty() || levels.size() > full_mip_count(width, height))
		throw AssetProcessingError("DDS texture has an invalid mip count");
	if (levels.front().size() > std::numeric_limits<uint32_t>::max())
		throw AssetProcessingError("DDS base level is too large for its header");

	const bool dx10 = format != DdsFormat::BC3;
	const size_t header_size = dx10 ? DX10_HEADER_SIZE : HEADER_SIZE;
	size_t payload_size = 0;
	for (size_t mip = 0; mip < levels.size(); ++mip)
	{
		if (levels[mip].size() != block_compressed_size(
				std::max(1u, width >> mip), std::max(1u, height >> mip), block_bytes(format)))
			throw AssetProcessingError("DDS mip " + std::to_string(mip) + " size does not match its dimensions");
		payload_size += levels[mip].size();
	}

	const bool has_mips = levels.size() > 1;
	std::vector<std::byte> bytes(header_size);
	bytes.reserve(header_size + payload_size);
	write_u32(bytes, 0, DDS_MAGIC);
	write_u32(bytes, 4, 124);
	write_u32(bytes, 8, DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_LINEARSIZE
		| (has_mips ? DDSD_MIPMAPCOUNT : 0));
	write_u32(bytes, 12, height);
	write_u32(bytes, 16, width);
	write_u32(bytes, 20, static_cast<uint32_t>(levels.front().size()));
	write_u32(bytes, 28, static_cast<uint32_t>(levels.size()));
	write_u32(bytes, 76, 32);
	write_u32(bytes, 80, DDPF_FOURCC);
	write_u32(bytes, 84, dx10 ? FOURCC_DX10 : FOURCC_DXT5);
	write_u32(bytes, 108, DDSCAPS_TEXTURE | (has_mips ? DDSCAPS_COMPLEX | DDSCAPS_MIPMAP : 0));
	if (dx10)
	{
		write_u32(bytes, 128, format == DdsFormat::BC4 ? DXGI_FORMAT_BC4_UNORM : DXGI_FORMAT_BC5_UNORM);
		write_u32(bytes, 132, D3D10_RESOURCE_DIMENSION_TEXTURE2D);
		write_u32(bytes, 140, 1);
	}
	for (const auto& level : levels)
		bytes.insert(bytes.end(), level.begin(), level.end());
	return bytes;
}
}
