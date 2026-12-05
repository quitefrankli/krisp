#pragma once

// BC3 and BC5 block compression of tightly packed RGBA8 images. Sizes that are
// not multiples of four are padded by repeating edge texels.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace AssetProcessing
{
// Bytes of a 16-byte-per-block image of the given size.
size_t block_compressed_size(uint32_t width, uint32_t height);

std::vector<std::byte> encode_bc3(uint32_t width, uint32_t height, std::span<const std::byte> rgba);
// Encodes the R and G channels.
std::vector<std::byte> encode_bc5(uint32_t width, uint32_t height, std::span<const std::byte> rgba);

std::vector<std::byte> decode_bc3(uint32_t width, uint32_t height, std::span<const std::byte> blocks);
// Decodes to RGBA8 with B = 0 and A = 255.
std::vector<std::byte> decode_bc5(uint32_t width, uint32_t height, std::span<const std::byte> blocks);
}
