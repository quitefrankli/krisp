// Converts PNG/JPEG images to GPU-compressed DDS: normal maps to BC5 with
// renormalised mips, occlusion-only images to BC4, and everything else
// (including packed occlusion-roughness-metallic images) to BC3 with sRGB-aware
// or linear mips. Images used in several roles get one variant per role.

#include "../optimizer_error.hpp"
#include "../pipeline.hpp"

#include "asset_processing/asset_processing_error.hpp"
#include "asset_processing/block_compression.hpp"
#include "asset_processing/dds.hpp"
#include "asset_processing/normal_maps.hpp"

#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include <stb_image_resize2.h>
#include <fmt/core.h>

#include <algorithm>
#include <map>
#include <set>
#include <utility>

namespace AssetOptimizer
{
namespace
{
enum class Role
{
	Color,  // sRGB: base colour and emissive
	Linear,    // metallic-roughness, and occlusion packed with it
	Normal,
	Occlusion, // occlusion-only images: red channel
};

std::string_view role_name(const Role role)
{
	switch (role)
	{
	case Role::Color: return "color";
	case Role::Linear: return "linear";
	case Role::Normal: return "normal";
	case Role::Occlusion: return "occlusion";
	}
	return "unknown";
}

struct EncodedTexture
{
	std::vector<std::byte> dds;
	ImageReport report;
};

std::pair<uint32_t, uint32_t> next_mip(const uint32_t width, const uint32_t height)
{
	return { std::max(1u, width / 2), std::max(1u, height / 2) };
}

// Complete RGBA8 chain, base first, downsampled level by level.
std::vector<std::vector<std::byte>> color_mip_chain(const ImageAsset& image, const bool srgb)
{
	std::vector<std::vector<std::byte>> levels{ image.rgba };
	uint32_t width = image.width;
	uint32_t height = image.height;
	while (width > 1 || height > 1)
	{
		const auto [next_width, next_height] = next_mip(width, height);
		std::vector<std::byte> level(static_cast<size_t>(next_width) * next_height * 4);
		const auto* source = reinterpret_cast<const unsigned char*>(levels.back().data());
		auto* destination = reinterpret_cast<unsigned char*>(level.data());
		const auto* resized = srgb
			? stbir_resize_uint8_srgb(source, static_cast<int>(width), static_cast<int>(height), 0,
				destination, static_cast<int>(next_width), static_cast<int>(next_height), 0, STBIR_RGBA)
			: stbir_resize_uint8_linear(source, static_cast<int>(width), static_cast<int>(height), 0,
				destination, static_cast<int>(next_width), static_cast<int>(next_height), 0, STBIR_RGBA);
		if (!resized)
			throw OptimizerError(fmt::format("cannot downsample {}", image.label));
		levels.push_back(std::move(level));
		width = next_width;
		height = next_height;
	}
	return levels;
}

std::vector<std::vector<std::byte>> normal_mip_chain(const ImageAsset& image)
{
	std::vector<size_t> sizes;
	const auto chain = AssetProcessing::build_normal_mip_chain(image.width, image.height, image.rgba, sizes);
	std::vector<std::vector<std::byte>> levels;
	size_t offset = 0;
	for (const size_t size : sizes)
	{
		levels.emplace_back(chain.begin() + static_cast<ptrdiff_t>(offset),
			chain.begin() + static_cast<ptrdiff_t>(offset + size));
		offset += size;
	}
	return levels;
}

AssetProcessing::DdsFormat role_format(const Role role)
{
	switch (role)
	{
	case Role::Color:
	case Role::Linear: return AssetProcessing::DdsFormat::BC3;
	case Role::Normal: return AssetProcessing::DdsFormat::BC5;
	case Role::Occlusion: return AssetProcessing::DdsFormat::BC4;
	}
	throw OptimizerError("unknown texture role");
}

std::vector<std::byte> encode_level(
	const AssetProcessing::DdsFormat format, const uint32_t width, const uint32_t height,
	const std::span<const std::byte> rgba)
{
	switch (format)
	{
	case AssetProcessing::DdsFormat::BC3: return AssetProcessing::encode_bc3(width, height, rgba);
	case AssetProcessing::DdsFormat::BC4: return AssetProcessing::encode_bc4(width, height, rgba);
	case AssetProcessing::DdsFormat::BC5: return AssetProcessing::encode_bc5(width, height, rgba);
	}
	throw OptimizerError("unknown DDS format");
}

std::string_view format_name(const AssetProcessing::DdsFormat format)
{
	switch (format)
	{
	case AssetProcessing::DdsFormat::BC3: return "bc3";
	case AssetProcessing::DdsFormat::BC4: return "bc4";
	case AssetProcessing::DdsFormat::BC5: return "bc5";
	}
	return "unknown";
}

EncodedTexture encode(const ImageAsset& image, const Role role)
{
	const bool normal = role == Role::Normal;
	const auto format = role_format(role);
	const auto levels = normal ? normal_mip_chain(image) : color_mip_chain(image, role == Role::Color);
	std::vector<std::vector<std::byte>> blocks;
	uint32_t width = image.width;
	uint32_t height = image.height;
	for (const auto& level : levels)
	{
		blocks.push_back(encode_level(format, width, height, level));
		std::tie(width, height) = next_mip(width, height);
	}

	EncodedTexture encoded;
	encoded.dds = AssetProcessing::write_dds(format, image.width, image.height, blocks);
	encoded.report = ImageReport{
		.name = image.label,
		.format = std::string(format_name(format)),
		.width = image.width,
		.height = image.height,
		.mip_levels = levels.size(),
	};
	if (normal)
	{
		const auto error = AssetProcessing::angular_error(
			image.rgba, AssetProcessing::decode_bc5(image.width, image.height, blocks.front()));
		encoded.report.angular_error = NormalMapError{ error.median_degrees, error.p95_degrees };
	}
	return encoded;
}

// Every texture slot of every material, with the role its texture plays. An
// occlusion image that is also used as metallic-roughness stays one linear
// image (packed ORM); occlusion-only images get the BC4 occlusion role.
std::vector<std::pair<fastgltf::TextureInfo*, Role>> texture_slots(
	fastgltf::Asset& asset, const std::vector<std::optional<size_t>>& source_images)
{
	std::set<std::optional<size_t>> linear_images;
	for (const auto& material : asset.materials)
		if (material.pbrData.metallicRoughnessTexture)
			linear_images.insert(source_images.at(material.pbrData.metallicRoughnessTexture->textureIndex));

	std::vector<std::pair<fastgltf::TextureInfo*, Role>> slots;
	for (auto& material : asset.materials)
	{
		if (material.pbrData.baseColorTexture)
			slots.emplace_back(&*material.pbrData.baseColorTexture, Role::Color);
		if (material.pbrData.metallicRoughnessTexture)
			slots.emplace_back(&*material.pbrData.metallicRoughnessTexture, Role::Linear);
		if (material.normalTexture)
			slots.emplace_back(&*material.normalTexture, Role::Normal);
		if (material.emissiveTexture)
			slots.emplace_back(&*material.emissiveTexture, Role::Color);
		if (material.occlusionTexture)
			slots.emplace_back(&*material.occlusionTexture,
				linear_images.contains(source_images.at(material.occlusionTexture->textureIndex))
					? Role::Linear : Role::Occlusion);
	}
	return slots;
}

void convert_gltf(GltfAsset& gltf, Report& report)
{
	auto& asset = gltf.asset();
	// Source and existing DDS images before any texture is retargeted, so a
	// texture converted for one slot is still converted for its other slots.
	std::vector<std::optional<size_t>> source_images;
	std::vector<std::optional<size_t>> source_dds_images;
	for (const auto& texture : asset.textures)
	{
		source_images.push_back(texture.imageIndex ? std::optional<size_t>(*texture.imageIndex) : std::nullopt);
		source_dds_images.push_back(texture.ddsImageIndex ? std::optional<size_t>(*texture.ddsImageIndex) : std::nullopt);
	}

	// The first role seen for a texture keeps it; later roles get a copy.
	std::map<size_t, Role> texture_roles;
	std::map<std::pair<size_t, Role>, size_t> role_textures;
	std::map<std::pair<size_t, Role>, size_t> variants;
	for (auto& [slot, role] : texture_slots(asset, source_images))
	{
		const size_t texture_index = slot->textureIndex;
		if (const auto dds = source_dds_images.at(texture_index))
		{
			const auto& name = gltf.images().at(*dds).label;
			if (std::ranges::none_of(report.images, [&](const ImageReport& entry) { return entry.name == name; }))
				report.images.push_back({ .name = name, .format = "passthrough" });
			continue;
		}
		const auto source = source_images.at(texture_index);
		if (!source)
			throw OptimizerError(fmt::format("texture {} has no PNG, JPEG or DDS image", texture_index));

		const auto [first_role, first_use] = texture_roles.emplace(texture_index, role);
		size_t target = texture_index;
		if (!first_use && first_role->second != role)
		{
			auto [copy, created] = role_textures.emplace(std::pair{ texture_index, role }, asset.textures.size());
			if (created)
			{
				fastgltf::Texture texture;
				texture.samplerIndex = asset.textures[texture_index].samplerIndex;
				texture.name = asset.textures[texture_index].name;
				asset.textures.push_back(std::move(texture));
			}
			target = copy->second;
		}
		slot->textureIndex = target;

		auto variant = variants.find({ *source, role });
		if (variant == variants.end())
		{
			const auto& image = gltf.images().at(*source);
			if (image.mime_type != fastgltf::MimeType::PNG && image.mime_type != fastgltf::MimeType::JPEG)
				throw OptimizerError(fmt::format("{} is not a PNG or JPEG image", image.label));
			auto encoded = encode(decode_image(image.bytes, image.label), role);
			auto label = fmt::format("{} ({})", image.label, role_name(role));
			encoded.report.name = label;
			fastgltf::Image entry;
			entry.name = asset.images.at(*source).name;
			asset.images.push_back(std::move(entry));
			gltf.images().push_back({ std::move(encoded.dds), fastgltf::MimeType::DDS, std::move(label) });
			report.images.push_back(std::move(encoded.report));
			variant = variants.emplace(std::pair{ *source, role }, asset.images.size() - 1).first;
		}
		auto& texture = asset.textures[target];
		texture.ddsImageIndex = variant->second;
		texture.imageIndex.reset();
	}
	if (!variants.empty())
		gltf.add_extension("MSFT_texture_dds", true);
}

class TexturePass final : public Pass
{
public:
	std::string_view name() const override { return "textures"; }

	bool applies_to(const AssetKind kind) const override
	{
		return kind == AssetKind::Gltf || kind == AssetKind::Image;
	}

	void run(Asset& asset, Report& report) const override
	{
		try
		{
			if (auto* gltf = std::get_if<GltfAsset>(&asset))
				convert_gltf(*gltf, report);
			else
			{
				auto& image = std::get<ImageAsset>(asset);
				auto encoded = encode(image, Role::Color);
				image.dds = std::move(encoded.dds);
				report.images.push_back(std::move(encoded.report));
			}
		}
		catch (const AssetProcessingError& error)
		{
			throw OptimizerError(error.what());
		}
	}
};
}

const Pass& texture_pass()
{
	static const TexturePass pass;
	return pass;
}
}
