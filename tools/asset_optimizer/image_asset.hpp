#pragma once

// A standalone PNG or JPEG image, decoded to RGBA8, that a pass converts to DDS.

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace AssetOptimizer
{
struct ImageAsset
{
	std::string label;
	uint32_t width = 0;
	uint32_t height = 0;
	std::vector<std::byte> rgba;
	// Set by the texture pass; required for writing.
	std::vector<std::byte> dds;

	static ImageAsset load(const std::filesystem::path& path);
	size_t write(const std::filesystem::path& path) const;
};

// Decodes PNG or JPEG bytes to tightly packed RGBA8.
ImageAsset decode_image(std::span<const std::byte> bytes, std::string label);
}
