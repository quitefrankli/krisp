#include "image_asset.hpp"
#include "file_output.hpp"
#include "optimizer_error.hpp"

#include <fmt/core.h>
#include <stb_image.h>

#include <limits>
#include <memory>

namespace AssetOptimizer
{
ImageAsset decode_image(const std::span<const std::byte> bytes, std::string label)
{
	if (bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
		throw OptimizerError(fmt::format("{} is too large to decode", label));
	int width = 0;
	int height = 0;
	int channels = 0;
	const std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> pixels(stbi_load_from_memory(
		reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()),
		&width, &height, &channels, STBI_rgb_alpha), &stbi_image_free);
	if (!pixels)
		throw OptimizerError(fmt::format("cannot decode {}: {}", label, stbi_failure_reason()));
	ImageAsset image;
	image.label = std::move(label);
	image.width = static_cast<uint32_t>(width);
	image.height = static_cast<uint32_t>(height);
	const auto* begin = reinterpret_cast<const std::byte*>(pixels.get());
	image.rgba.assign(begin, begin + static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
	return image;
}

ImageAsset ImageAsset::load(const std::filesystem::path& path)
{
	return decode_image(read_file(path), path.filename().string());
}

size_t ImageAsset::write(const std::filesystem::path& path) const
{
	if (path.extension() != ".dds")
		throw OptimizerError(fmt::format("image output must be .dds: '{}'", path.string()));
	if (dds.empty())
		throw OptimizerError("image output requires the textures pass");
	replace_file(path, dds);
	return dds.size();
}
}
