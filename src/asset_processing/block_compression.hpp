#pragma once

// BC3, BC4 and BC5 block compression of tightly packed RGBA8 images. Sizes that
// are not multiples of four are padded by repeating edge texels.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace AssetProcessing
{
// Bytes per 4x4 block of each format.
constexpr size_t BC3_BLOCK_BYTES = 16;
constexpr size_t BC4_BLOCK_BYTES = 8;
constexpr size_t BC5_BLOCK_BYTES = 16;

// Bytes of an image of the given size with block_bytes per 4x4 block.
size_t block_compressed_size(uint32_t width, uint32_t height, size_t block_bytes);

std::vector<std::byte> encode_bc3(uint32_t width, uint32_t height, std::span<const std::byte> rgba);
// Encodes the R channel.
std::vector<std::byte> encode_bc4(uint32_t width, uint32_t height, std::span<const std::byte> rgba);
// Encodes the R and G channels.
std::vector<std::byte> encode_bc5(uint32_t width, uint32_t height, std::span<const std::byte> rgba);

std::vector<std::byte> decode_bc3(uint32_t width, uint32_t height, std::span<const std::byte> blocks);
// Decodes to RGBA8 with G = B = 0 and A = 255.
std::vector<std::byte> decode_bc4(uint32_t width, uint32_t height, std::span<const std::byte> blocks);
// Decodes to RGBA8 with B = 0 and A = 255.
std::vector<std::byte> decode_bc5(uint32_t width, uint32_t height, std::span<const std::byte> blocks);
}
