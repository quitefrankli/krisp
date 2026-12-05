#include "block_compression.hpp"

#include "asset_processing_error.hpp"

#include <algorithm>
#include <array>
#include <cstring> // stb_dxt uses memcpy without including it.
#include <limits>

#define STB_DXT_IMPLEMENTATION
#include <stb_dxt.h>

namespace AssetProcessing
{
namespace
{
// RGBA8 texels of one 4x4 block, row-major.
using BlockTexels = std::array<unsigned char, 64>;

void validate_dimensions(const uint32_t width, const uint32_t height)
{
	if (width == 0 || height == 0)
		throw AssetProcessingError("block-compressed image has zero width or height");
}

template <typename EncodeBlock>
std::vector<std::byte> encode_blocks(
	const uint32_t width,
	const uint32_t height,
	const std::span<const std::byte> rgba,
	const size_t block_bytes,
	EncodeBlock encode_block)
{
	validate_dimensions(width, height);
	if (rgba.size() % 4 != 0 || rgba.size() / 4 != static_cast<size_t>(width) * height)
		throw AssetProcessingError("RGBA8 image size does not match its dimensions");

	std::vector<std::byte> blocks(block_compressed_size(width, height, block_bytes));
	auto* destination = reinterpret_cast<unsigned char*>(blocks.data());
	BlockTexels texels;
	for (uint32_t block_y = 0; block_y < height; block_y += 4)
		for (uint32_t block_x = 0; block_x < width; block_x += 4)
		{
			for (uint32_t y = 0; y < 4; ++y)
				for (uint32_t x = 0; x < 4; ++x)
				{
					const size_t source_x = std::min(block_x + x, width - 1);
					const size_t source_y = std::min(block_y + y, height - 1);
					const auto* texel = rgba.data() + (source_y * width + source_x) * 4;
					for (uint32_t channel = 0; channel < 4; ++channel)
						texels[(y * 4 + x) * 4 + channel] = std::to_integer<unsigned char>(texel[channel]);
				}
			encode_block(destination, texels);
			destination += block_bytes;
		}
	return blocks;
}

template <typename DecodeBlock>
std::vector<std::byte> decode_blocks(
	const uint32_t width,
	const uint32_t height,
	const std::span<const std::byte> blocks,
	const size_t block_bytes,
	DecodeBlock decode_block)
{
	validate_dimensions(width, height);
	if (blocks.size() != block_compressed_size(width, height, block_bytes))
		throw AssetProcessingError("block-compressed data size does not match its dimensions");

	std::vector<std::byte> rgba(static_cast<size_t>(width) * height * 4);
	const auto* source = reinterpret_cast<const unsigned char*>(blocks.data());
	BlockTexels texels;
	for (uint32_t block_y = 0; block_y < height; block_y += 4)
		for (uint32_t block_x = 0; block_x < width; block_x += 4)
		{
			decode_block(source, texels);
			source += block_bytes;
			for (uint32_t y = 0; y < 4 && block_y + y < height; ++y)
				for (uint32_t x = 0; x < 4 && block_x + x < width; ++x)
				{
					auto* texel = rgba.data() + ((static_cast<size_t>(block_y) + y) * width + block_x + x) * 4;
					for (uint32_t channel = 0; channel < 4; ++channel)
						texel[channel] = static_cast<std::byte>(texels[(y * 4 + x) * 4 + channel]);
				}
		}
	return rgba;
}

// Decodes an 8-byte BC4 block into channel of texels.
void decode_bc4_block(const unsigned char* block, BlockTexels& texels, const size_t channel)
{
	const unsigned int first = block[0];
	const unsigned int second = block[1];
	std::array<unsigned int, 8> palette { first, second };
	if (first > second)
	{
		for (unsigned int step = 1; step < 7; ++step)
			palette[step + 1] = ((7 - step) * first + step * second + 3) / 7;
	}
	else
	{
		for (unsigned int step = 1; step < 5; ++step)
			palette[step + 1] = ((5 - step) * first + step * second + 2) / 5;
		palette[6] = 0;
		palette[7] = 255;
	}

	uint64_t indices = 0;
	for (size_t byte = 0; byte < 6; ++byte)
		indices |= static_cast<uint64_t>(block[2 + byte]) << (byte * 8);
	for (size_t texel = 0; texel < 16; ++texel)
		texels[texel * 4 + channel] = static_cast<unsigned char>(palette[(indices >> (texel * 3)) & 7]);
}

// Decodes the RGB of a BC1 colour block in the four-colour mode BC3 always uses.
void decode_bc3_colour_block(const unsigned char* block, BlockTexels& texels)
{
	std::array<std::array<unsigned int, 3>, 4> palette;
	for (size_t endpoint = 0; endpoint < 2; ++endpoint)
	{
		const unsigned int packed = block[endpoint * 2] | block[endpoint * 2 + 1] << 8;
		const unsigned int red = packed >> 11 & 31;
		const unsigned int green = packed >> 5 & 63;
		const unsigned int blue = packed & 31;
		palette[endpoint] = { red << 3 | red >> 2, green << 2 | green >> 4, blue << 3 | blue >> 2 };
	}
	for (size_t channel = 0; channel < 3; ++channel)
	{
		palette[2][channel] = (2 * palette[0][channel] + palette[1][channel] + 1) / 3;
		palette[3][channel] = (palette[0][channel] + 2 * palette[1][channel] + 1) / 3;
	}

	const uint32_t indices = block[4] | block[5] << 8 | block[6] << 16 | static_cast<uint32_t>(block[7]) << 24;
	for (size_t texel = 0; texel < 16; ++texel)
		for (size_t channel = 0; channel < 3; ++channel)
			texels[texel * 4 + channel] = static_cast<unsigned char>(
				palette[(indices >> (texel * 2)) & 3][channel]);
}
}

size_t block_compressed_size(const uint32_t width, const uint32_t height, const size_t block_bytes)
{
	const size_t blocks_wide = (static_cast<size_t>(width) + 3) / 4;
	const size_t blocks_high = (static_cast<size_t>(height) + 3) / 4;
	if (blocks_high != 0 && blocks_wide > std::numeric_limits<size_t>::max() / blocks_high / block_bytes)
		throw AssetProcessingError("block-compressed image size overflows address space");
	return blocks_wide * blocks_high * block_bytes;
}

std::vector<std::byte> encode_bc3(const uint32_t width, const uint32_t height, const std::span<const std::byte> rgba)
{
	return encode_blocks(width, height, rgba, BC3_BLOCK_BYTES, [](unsigned char* block, const BlockTexels& texels)
	{
		stb_compress_dxt_block(block, texels.data(), 1, STB_DXT_HIGHQUAL);
	});
}

std::vector<std::byte> encode_bc4(const uint32_t width, const uint32_t height, const std::span<const std::byte> rgba)
{
	return encode_blocks(width, height, rgba, BC4_BLOCK_BYTES, [](unsigned char* block, const BlockTexels& texels)
	{
		std::array<unsigned char, 16> red;
		for (size_t texel = 0; texel < 16; ++texel)
			red[texel] = texels[texel * 4];
		stb_compress_bc4_block(block, red.data());
	});
}

std::vector<std::byte> encode_bc5(const uint32_t width, const uint32_t height, const std::span<const std::byte> rgba)
{
	return encode_blocks(width, height, rgba, BC5_BLOCK_BYTES, [](unsigned char* block, const BlockTexels& texels)
	{
		std::array<unsigned char, 32> red_green;
		for (size_t texel = 0; texel < 16; ++texel)
		{
			red_green[texel * 2] = texels[texel * 4];
			red_green[texel * 2 + 1] = texels[texel * 4 + 1];
		}
		stb_compress_bc5_block(block, red_green.data());
	});
}

std::vector<std::byte> decode_bc3(const uint32_t width, const uint32_t height, const std::span<const std::byte> blocks)
{
	return decode_blocks(width, height, blocks, BC3_BLOCK_BYTES, [](const unsigned char* block, BlockTexels& texels)
	{
		decode_bc4_block(block, texels, 3);
		decode_bc3_colour_block(block + 8, texels);
	});
}

std::vector<std::byte> decode_bc4(const uint32_t width, const uint32_t height, const std::span<const std::byte> blocks)
{
	return decode_blocks(width, height, blocks, BC4_BLOCK_BYTES, [](const unsigned char* block, BlockTexels& texels)
	{
		decode_bc4_block(block, texels, 0);
		for (size_t texel = 0; texel < 16; ++texel)
		{
			texels[texel * 4 + 1] = 0;
			texels[texel * 4 + 2] = 0;
			texels[texel * 4 + 3] = 255;
		}
	});
}

std::vector<std::byte> decode_bc5(const uint32_t width, const uint32_t height, const std::span<const std::byte> blocks)
{
	return decode_blocks(width, height, blocks, BC5_BLOCK_BYTES, [](const unsigned char* block, BlockTexels& texels)
	{
		decode_bc4_block(block, texels, 0);
		decode_bc4_block(block + 8, texels, 1);
		for (size_t texel = 0; texel < 16; ++texel)
		{
			texels[texel * 4 + 2] = 0;
			texels[texel * 4 + 3] = 255;
		}
	});
}
}
