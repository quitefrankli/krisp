#include "gltf_document.hpp"
#include "gltf_import.hpp"
#include "resource_loader.hpp"
#include "renderable/material.hpp"
#include "entity_component_system/material_system.hpp"
#include "asset_processing/asset_processing_error.hpp"
#include "asset_processing/dds.hpp"
#include "asset_processing/normal_maps.hpp"

#include <stb_image.h>
#include <fmt/core.h>
#include <fmt/format.h>

#include <array>
#include <algorithm>
#include <cstring>
#include <limits>
#include <optional>
#include <span>
#include <unordered_set>


struct RawTextureDataSTB : public TextureData
{
	RawTextureDataSTB(stbi_uc* data) : data(reinterpret_cast<std::byte*>(data)) {}

	virtual ~RawTextureDataSTB() override
	{
		stbi_image_free(data);
	}

	virtual std::byte* get() override
	{
		return data;
	}

private:
	std::byte* data;
};

struct RawTextureDataDDS : public TextureData
{
	explicit RawTextureDataDDS(std::vector<std::byte> data) : data(std::move(data)) {}
	std::byte* get() override { return data.data(); }

private:
	std::vector<std::byte> data;
};

namespace
{
// Runs a shared asset-processing step, reporting its failures against source.
template <typename Process>
auto process_texture_asset(const std::string_view source, Process process)
{
	try
	{
		return process();
	}
	catch (const AssetProcessingError& error)
	{
		throw ResourceLoadError(fmt::format("ResourceLoader: {}: {}", error.what(), source));
	}
}

void store_rgba8_texture_data(TextureMaterial& material, std::vector<std::byte> rgba)
{
	if (material.semantic == ETextureSemantic::NORMAL)
		rgba = process_texture_asset(material.source, [&]
		{
			return AssetProcessing::build_normal_mip_chain(
				material.width, material.height, std::move(rgba), material.mip_sizes);
		});
	else
		material.mip_sizes = { rgba.size() };
	material.data_len = rgba.size();
	material.data = std::make_unique<OwnedTextureData>(std::move(rgba));
}

enum class ImageFormat
{
	Png,
	Jpeg,
	Dds,
	Unsupported,
};

ImageFormat sniff_image_format(const std::span<const std::byte> bytes)
{
	const auto starts_with = [bytes](const auto& magic)
	{
		return bytes.size() >= magic.size() && std::ranges::equal(
			magic, bytes.first(magic.size()),
			[](const unsigned char expected, const std::byte actual)
			{ return std::byte{ expected } == actual; });
	};
	constexpr std::array<unsigned char, 8> PNG_MAGIC{ 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	constexpr std::array<unsigned char, 3> JPEG_MAGIC{ 0xff, 0xd8, 0xff };
	constexpr std::array<unsigned char, 4> DDS_MAGIC{ 'D', 'D', 'S', ' ' };
	if (starts_with(PNG_MAGIC))
		return ImageFormat::Png;
	if (starts_with(JPEG_MAGIC))
		return ImageFormat::Jpeg;
	if (starts_with(DDS_MAGIC))
		return ImageFormat::Dds;
	return ImageFormat::Unsupported;
}

std::string_view image_format_name(const ImageFormat format)
{
	switch (format)
	{
	case ImageFormat::Png: return "image/png";
	case ImageFormat::Jpeg: return "image/jpeg";
	case ImageFormat::Dds: return "image/vnd-ms.dds";
	case ImageFormat::Unsupported: break;
	}
	return "unknown";
}

bool is_png_or_jpeg(const ImageFormat format)
{
	return format == ImageFormat::Png || format == ImageFormat::Jpeg;
}

TextureMaterial load_dds_texture_data(const std::span<const std::byte> bytes, const std::string_view source)
{
	auto image = process_texture_asset(source, [bytes] { return AssetProcessing::read_dds(bytes); });

	TextureMaterial material;
	material.width = image.width;
	material.height = image.height;
	material.channels = 4;
	switch (image.format)
	{
	case AssetProcessing::DdsFormat::BC3: material.format = ETextureFormat::BC3; break;
	case AssetProcessing::DdsFormat::BC4: material.format = ETextureFormat::BC4; break;
	case AssetProcessing::DdsFormat::BC5: material.format = ETextureFormat::BC5; break;
	}
	material.source = std::string(source);
	material.mip_sizes = std::move(image.mip_sizes);
	material.data_len = image.payload.size();
	material.data = std::make_unique<RawTextureDataDDS>(
		std::vector<std::byte>(image.payload.begin(), image.payload.end()));
	return material;
}

// Decodes DDS (BC3, BC4 or BC5) or any stb_image-supported file into a texture.
TextureMaterial decode_texture_bytes(
	const std::span<const std::byte> bytes,
	const ETextureSemantic semantic,
	const std::string_view source)
{
	if (sniff_image_format(bytes) == ImageFormat::Dds)
	{
		auto material = load_dds_texture_data(bytes, source);
		if (material.format == ETextureFormat::BC5 && semantic != ETextureSemantic::NORMAL)
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: BC5 image is only supported as a normal map: {}", source));
		if (material.format == ETextureFormat::BC4 && semantic != ETextureSemantic::LINEAR)
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: BC4 image is only supported as an occlusion map: {}", source));
		material.semantic = semantic;
		return material;
	}
	if (bytes.empty() || bytes.size() > static_cast<size_t>(std::numeric_limits<int>::max()))
		throw ResourceLoadError(fmt::format("failed to load texture image! {}", source));

	TextureMaterial material;
	material.semantic = semantic;
	material.source = source;
	int width = 0;
	int height = 0;
	int channels = 0;
	auto* decoded = stbi_load_from_memory(
		reinterpret_cast<const stbi_uc*>(bytes.data()), static_cast<int>(bytes.size()),
		&width, &height, &channels, STBI_rgb_alpha);
	if (!decoded)
		throw ResourceLoadError(fmt::format("failed to load texture image! {}", source));
	material.data = std::make_unique<RawTextureDataSTB>(decoded);
	material.width = static_cast<uint32_t>(width);
	material.height = static_cast<uint32_t>(height);
	material.channels = 4;
	const size_t rgba_size = static_cast<size_t>(material.width) * material.height * material.channels;
	if (semantic == ETextureSemantic::NORMAL)
	{
		std::vector<std::byte> rgba(rgba_size);
		std::memcpy(rgba.data(), decoded, rgba_size);
		store_rgba8_texture_data(material, std::move(rgba));
	}
	else
	{
		material.data_len = rgba_size;
		material.mip_sizes = { material.data_len };
	}
	return material;
}
}

TextureMaterial make_gltf_image_texture(
	const GltfDocument& document,
	const size_t image_index,
	const ETextureSemantic semantic,
	const std::string_view source)
{
	ResourceLoadObservation::Stage stage(ResourceLoadStage::ImageDecode);
	const auto bytes = GltfImport::image_bytes(document, image_index);
	if (sniff_image_format(bytes) == ImageFormat::Unsupported)
		throw ResourceLoadError(fmt::format("ResourceLoader: unsupported glTF image format: {}", source));
	return decode_texture_bytes(bytes, semantic, source);
}

namespace
{
std::string gltf_material_label(const fastgltf::Material& material, const size_t index)
{
	return material.name.empty()
		? fmt::format("{}", index)
		: fmt::format("{} ('{}')", index, material.name);
}

[[noreturn]] void reject_material_feature(const std::string_view label, const std::string_view feature)
{
	throw ResourceLoadError(fmt::format(
		"ResourceLoader: material {} uses unsupported feature {}", label, feature));
}

struct ResolvedMinFilter
{
	PbrMaterial::TextureSampler::FilterMode filter;
	PbrMaterial::TextureSampler::MipmapMode mipmap;
};

std::optional<ResolvedMinFilter> resolve_min_filter(const fastgltf::Filter filter)
{
	using FilterMode = PbrMaterial::TextureSampler::FilterMode;
	using MipmapMode = PbrMaterial::TextureSampler::MipmapMode;
	switch (filter)
	{
	case fastgltf::Filter::LinearMipMapLinear: return ResolvedMinFilter{ FilterMode::LINEAR, MipmapMode::LINEAR };
	case fastgltf::Filter::LinearMipMapNearest: return ResolvedMinFilter{ FilterMode::LINEAR, MipmapMode::NEAREST };
	case fastgltf::Filter::NearestMipMapLinear: return ResolvedMinFilter{ FilterMode::NEAREST, MipmapMode::LINEAR };
	case fastgltf::Filter::NearestMipMapNearest: return ResolvedMinFilter{ FilterMode::NEAREST, MipmapMode::NEAREST };
	case fastgltf::Filter::Linear: return ResolvedMinFilter{ FilterMode::LINEAR, MipmapMode::NONE };
	case fastgltf::Filter::Nearest: return ResolvedMinFilter{ FilterMode::NEAREST, MipmapMode::NONE };
	}
	return std::nullopt;
}

bool is_supported_mag_filter(const fastgltf::Filter filter)
{
	return filter == fastgltf::Filter::Nearest || filter == fastgltf::Filter::Linear;
}

bool is_supported_wrap(const fastgltf::Wrap wrap)
{
	return wrap == fastgltf::Wrap::Repeat || wrap == fastgltf::Wrap::ClampToEdge;
}

PbrMaterial::TextureSampler resolve_gltf_sampler(
	const fastgltf::Asset& asset,
	const fastgltf::Texture& texture,
	const size_t texture_index,
	const std::string& label)
{
	auto resolved = PbrMaterial::TextureSampler::repeat();
	if (!texture.samplerIndex)
		return resolved;
	if (*texture.samplerIndex >= asset.samplers.size())
		reject_material_feature(label, fmt::format("texture {} with invalid sampler", texture_index));
	const auto& sampler = asset.samplers[*texture.samplerIndex];
	if (sampler.magFilter)
	{
		if (!is_supported_mag_filter(*sampler.magFilter))
			reject_material_feature(label, fmt::format("texture {} magnification filter {}",
				texture_index, fmt::underlying(*sampler.magFilter)));
		if (*sampler.magFilter == fastgltf::Filter::Nearest)
			resolved.mag_filter = PbrMaterial::TextureSampler::FilterMode::NEAREST;
	}
	const auto min_filter = resolve_min_filter(
		sampler.minFilter.value_or(fastgltf::Filter::LinearMipMapLinear));
	if (!min_filter)
		reject_material_feature(label, fmt::format("texture {} minification filter {}",
			texture_index, fmt::underlying(*sampler.minFilter)));
	resolved.min_filter = min_filter->filter;
	resolved.mipmap_mode = min_filter->mipmap;
	if (sampler.wrapS != sampler.wrapT)
		reject_material_feature(label, fmt::format("texture {} with different S/T wrap modes", texture_index));
	if (!is_supported_wrap(sampler.wrapS))
		reject_material_feature(label, fmt::format("texture {} wrap mode {}",
			texture_index, fmt::underlying(sampler.wrapS)));
	resolved.address_mode = sampler.wrapS == fastgltf::Wrap::Repeat
		? PbrMaterial::TextureSampler::AddressMode::REPEAT
		: PbrMaterial::TextureSampler::AddressMode::CLAMP_TO_EDGE;
	return resolved;
}

struct ResolvedGltfTexture
{
	size_t image_index;
	PbrMaterial::TextureSampler sampler;
};

bool has_extension_declaration(
	const std::vector<std::string>& declarations,
	const std::string_view extension)
{
	return std::ranges::find(declarations, extension) != declarations.end();
}

ImageFormat gltf_image_format(const GltfDocument& document, const size_t image_index)
{
	return sniff_image_format(GltfImport::image_bytes(document, image_index));
}

ResolvedGltfTexture resolve_gltf_texture(
	const GltfDocument& document,
	const size_t texture_index,
	const std::string& label)
{
	const auto& asset = document.asset;
	const auto& texture = asset.textures.at(texture_index);
	const auto reject = [&label](const std::string_view feature) { reject_material_feature(label, feature); };

	if (texture.basisuImageIndex)
		reject("texture extension 'KHR_texture_basisu'");
	if (texture.webpImageIndex)
		reject("texture extension 'EXT_texture_webp'");
	if (texture.avifImageIndex)
		reject("texture extension 'EXT_texture_avif'");

	const auto fallback_index = texture.imageIndex;
	if (fallback_index && *fallback_index >= asset.images.size())
		reject(fmt::format("texture {} with invalid fallback image", texture_index));
	const bool dds = texture.ddsImageIndex.has_value();
	if (dds)
	{
		constexpr std::string_view DDS_EXTENSION = "MSFT_texture_dds";
		if (!has_extension_declaration(asset.extensionsUsed, DDS_EXTENSION))
			reject("MSFT_texture_dds missing from extensionsUsed");
		if (!fallback_index && !has_extension_declaration(asset.extensionsRequired, DDS_EXTENSION))
			reject("MSFT_texture_dds without a fallback or extensionsRequired declaration");
		if (fallback_index && !is_png_or_jpeg(gltf_image_format(document, *fallback_index)))
			reject(fmt::format("texture {} invalid PNG/JPEG fallback image", texture_index));
	}

	const auto image_index = dds ? texture.ddsImageIndex : fallback_index;
	if (!image_index || *image_index >= asset.images.size())
		reject(fmt::format("texture {} with invalid image", texture_index));
	const auto format = gltf_image_format(document, *image_index);
	if (dds && format != ImageFormat::Dds)
		reject(fmt::format("texture {} MSFT_texture_dds image format '{}'",
			texture_index, image_format_name(format)));
	if (!dds && !is_png_or_jpeg(format))
		reject(fmt::format("texture {} image format '{}'", texture_index, image_format_name(format)));

	return {
		.image_index = *image_index,
		.sampler = resolve_gltf_sampler(asset, texture, texture_index, label),
	};
}

ResolvedGltfTexture resolve_gltf_texture_info(
	const GltfDocument& document,
	const fastgltf::TextureInfo& texture_info,
	const std::string_view name,
	const std::string& label)
{
	if (texture_info.texCoordIndex != 0)
		reject_material_feature(label, fmt::format("{} TEXCOORD_{}", name, texture_info.texCoordIndex));
	if (texture_info.transform)
		reject_material_feature(label, fmt::format("{} extension 'KHR_texture_transform'", name));
	if (texture_info.textureIndex >= document.asset.textures.size())
		reject_material_feature(label, fmt::format("{} with invalid texture", name));
	return resolve_gltf_texture(document, texture_info.textureIndex, label);
}

EAlphaMode gltf_alpha_mode(const fastgltf::AlphaMode mode)
{
	switch (mode)
	{
	case fastgltf::AlphaMode::Opaque: return EAlphaMode::OPAQUE;
	case fastgltf::AlphaMode::Mask: return EAlphaMode::MASK;
	case fastgltf::AlphaMode::Blend: return EAlphaMode::BLEND;
	}
	throw ResourceLoadError("ResourceLoader: unknown glTF alphaMode");
}

// Name of the first unsupported material extension that fastgltf parsed into
// this material. Scalar extension values are only detectable when they differ
// from the glTF default.
std::optional<std::string_view> unsupported_material_extension(const fastgltf::Material& material)
{
	const std::array<std::pair<bool, std::string_view>, 15> extensions{ {
		{ static_cast<bool>(material.anisotropy), "KHR_materials_anisotropy" },
		{ static_cast<bool>(material.clearcoat), "KHR_materials_clearcoat" },
		{ static_cast<bool>(material.diffuseTransmission), "KHR_materials_diffuse_transmission" },
		{ material.dispersion != 0.0f, "KHR_materials_dispersion" },
		{ material.emissiveStrength != 1.0f, "KHR_materials_emissive_strength" },
		{ material.ior != 1.5f, "KHR_materials_ior" },
		{ static_cast<bool>(material.iridescence), "KHR_materials_iridescence" },
		{ static_cast<bool>(material.specularGlossiness), "KHR_materials_pbrSpecularGlossiness" },
		{ static_cast<bool>(material.sheen), "KHR_materials_sheen" },
		{ static_cast<bool>(material.specular), "KHR_materials_specular" },
		{ static_cast<bool>(material.transmission), "KHR_materials_transmission" },
		{ material.unlit, "KHR_materials_unlit" },
		{ static_cast<bool>(material.volume), "KHR_materials_volume" },
		{ static_cast<bool>(material.packedNormalMetallicRoughnessTexture),
			"MSFT_packing_normalRoughnessMetallic" },
		{ static_cast<bool>(material.packedOcclusionRoughnessMetallicTextures),
			"MSFT_packing_occlusionRoughnessMetallic" },
	} };
	for (const auto& [present, name] : extensions)
		if (present)
			return name;
	return std::nullopt;
}

void validate_gltf_material(const GltfDocument& document, const size_t index)
{
	const auto& material = document.asset.materials[index];
	const auto label = gltf_material_label(material, index);
	const auto reject = [&label](const std::string_view feature) { reject_material_feature(label, feature); };
	const auto& pbr = material.pbrData;
	if (const auto extension = unsupported_material_extension(material))
		reject(fmt::format("extension '{}'", *extension));

	const auto valid_factor = [](const float factor)
	{
		return std::isfinite(factor) && factor >= 0.0f && factor <= 1.0f;
	};
	const auto valid_factors = [&valid_factor](const auto& factors)
	{
		for (size_t component = 0; component < factors.size(); ++component)
			if (!valid_factor(factors[component]))
				return false;
		return true;
	};
	if (!valid_factors(pbr.baseColorFactor))
		reject("baseColorFactor outside [0, 1]");
	if (!valid_factor(pbr.metallicFactor))
		reject("metallicFactor outside [0, 1]");
	if (!valid_factor(pbr.roughnessFactor))
		reject("roughnessFactor outside [0, 1]");
	if (!valid_factors(material.emissiveFactor))
		reject("emissiveFactor outside [0, 1]");
	if (!std::isfinite(material.alphaCutoff) || material.alphaCutoff < 0.0f)
		reject("alphaCutoff must be finite and non-negative");
	if (material.normalTexture && !std::isfinite(material.normalTexture->scale))
		reject("non-finite normalTexture.scale");
	if (material.occlusionTexture && !valid_factor(material.occlusionTexture->strength))
		reject("occlusionTexture.strength outside [0, 1]");

	if (pbr.baseColorTexture)
		resolve_gltf_texture_info(document, *pbr.baseColorTexture, "baseColorTexture", label);
	if (pbr.metallicRoughnessTexture)
		resolve_gltf_texture_info(document, *pbr.metallicRoughnessTexture, "metallicRoughnessTexture", label);
	if (material.normalTexture)
		resolve_gltf_texture_info(document, *material.normalTexture, "normalTexture", label);
	if (material.emissiveTexture)
		resolve_gltf_texture_info(document, *material.emissiveTexture, "emissiveTexture", label);
	if (material.occlusionTexture)
		resolve_gltf_texture_info(document, *material.occlusionTexture, "occlusionTexture", label);
}

bool is_supported_sampler(const fastgltf::Sampler& sampler)
{
	return (!sampler.magFilter || is_supported_mag_filter(*sampler.magFilter))
		&& (!sampler.minFilter || resolve_min_filter(*sampler.minFilter))
		&& sampler.wrapS == sampler.wrapT
		&& is_supported_wrap(sampler.wrapS);
}
}

void validate_gltf_materials(
	const GltfDocument& document,
	const std::unordered_set<size_t>& used_materials,
	std::vector<ResourceLoader::ImportWarning>& warnings,
	const bool strict)
{
	const auto& asset = document.asset;
	for (size_t index = 0; index < asset.materials.size(); ++index)
	{
		try
		{
			validate_gltf_material(document, index);
		}
		catch (const ResourceLoadError& error)
		{
			if (used_materials.contains(index))
				throw;
			if (strict)
				throw ResourceLoadError(fmt::format(
					"{}; unused material warning promoted by strict mode", error.what()));
			warnings.push_back({ fmt::format("{}; unused material was skipped", error.what()) });
		}
	}

	std::unordered_set<size_t> material_textures;
	for (const auto& material : asset.materials)
	{
		const auto retain = [&material_textures](const auto& texture_info)
		{
			if (texture_info)
				material_textures.insert(texture_info->textureIndex);
		};
		retain(material.pbrData.baseColorTexture);
		retain(material.pbrData.metallicRoughnessTexture);
		retain(material.normalTexture);
		retain(material.occlusionTexture);
		retain(material.emissiveTexture);
	}
	const auto report_unused = [&warnings, strict](
		const ResourceLoadError& error, const std::string_view declaration)
	{
		if (strict)
			throw ResourceLoadError(fmt::format(
				"{}; unused {} warning promoted by strict mode", error.what(), declaration));
		warnings.push_back({ fmt::format(
			"{}; unused {} was skipped", error.what(), declaration) });
	};
	for (size_t index = 0; index < asset.textures.size(); ++index)
	{
		if (material_textures.contains(index))
			continue;
		try
		{
			resolve_gltf_texture(document, index, "unused declaration");
		}
		catch (const ResourceLoadError& error)
		{
			report_unused(error, "texture");
		}
	}

	std::unordered_set<size_t> texture_images;
	std::unordered_set<size_t> texture_samplers;
	for (const auto& texture : asset.textures)
	{
		for (const auto& image_index : { texture.imageIndex, texture.ddsImageIndex })
			if (image_index)
				texture_images.insert(*image_index);
		if (texture.samplerIndex)
			texture_samplers.insert(*texture.samplerIndex);
	}
	for (size_t index = 0; index < asset.images.size(); ++index)
	{
		if (texture_images.contains(index))
			continue;
		const auto format = gltf_image_format(document, index);
		if (is_png_or_jpeg(format))
			continue;
		report_unused(ResourceLoadError(fmt::format(
			"ResourceLoader: unused image uses unsupported format '{}'", image_format_name(format))), "image");
	}
	for (size_t index = 0; index < asset.samplers.size(); ++index)
	{
		if (texture_samplers.contains(index) || is_supported_sampler(asset.samplers[index]))
			continue;
		report_unused(ResourceLoadError(fmt::format(
			"ResourceLoader: unused sampler {} uses unsupported settings", index)), "sampler");
	}
}

ResourceLoader::LoadedMaterial ResourceLoader::load_material(
	MaterialSystem& materials,
	const std::optional<size_t> material_index,
	const GltfDocument& document,
	std::vector<MaterialHandle>& owners)
{
	ResourceLoadObservation::Stage stage(ResourceLoadStage::MaterialConstruction);
	if (!material_index)
	{
		owners.push_back(materials.add(std::make_unique<PbrMaterial>()));
		return { .ids = { owners.back()->get_id() } };
	}

	const auto& asset = document.asset;
	if (*material_index >= asset.materials.size())
		throw ResourceLoadError(fmt::format(
			"ResourceLoader: primitive references invalid material {}", *material_index));
	if (const auto cached = gltf_material_to_material.find(*material_index);
		cached != gltf_material_to_material.end())
	{
		for (const auto material_id : cached->second.ids)
			owners.push_back(materials.acquire(material_id));
		return cached->second;
	}

	const auto& mat = asset.materials[*material_index];
	const auto& pbr = mat.pbrData;
	const auto label = gltf_material_label(mat, *material_index);
	PbrMaterial::TextureSlots slots;
	std::vector<MaterialHandle> texture_owners;
	std::vector<std::pair<MaterialID, int>> image_sources;
	const auto load_gltf_texture = [&](
		const fastgltf::TextureInfo& texture_info, const ETextureSemantic semantic, const std::string_view slot)
	{
		const auto resolved = resolve_gltf_texture(document, texture_info.textureIndex, label);
		const uint64_t cache_key =
			static_cast<uint64_t>(resolved.image_index) * static_cast<uint64_t>(ETextureSemantic::COUNT) +
			static_cast<uint64_t>(semantic);
		MaterialHandle owner;
		if (const auto cached = gltf_image_to_material.find(cache_key); cached != gltf_image_to_material.end())
		{
			owner = materials.acquire(cached->second);
		}
		else
		{
			const auto& uri = document.image_uris.at(resolved.image_index);
			const auto source = uri.empty() ? fmt::format("glTF image {}", resolved.image_index) : uri;
			auto loaded = [&]
			{
				try
				{
					return make_gltf_image_texture(document, resolved.image_index, semantic, source);
				}
				catch (const ResourceLoadError& error)
				{
					throw ResourceLoadError(fmt::format("{} (material {}, {})", error.what(), label, slot));
				}
			}();
			owner = materials.add(std::make_unique<TextureMaterial>(std::move(loaded)));
			gltf_image_to_material.emplace(cache_key, owner->get_id());
		}
		// Metallic-roughness shares the linear semantic but needs G and B, which BC4 lacks.
		if (slot != "occlusionTexture"
			&& static_cast<const TextureMaterial&>(owner->get()).format == ETextureFormat::BC4)
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: BC4 image is only supported as an occlusion map (material {}, {})",
				label, slot));
		const auto binding = PbrMaterial::TextureBinding{ owner->get_id(), resolved.sampler };
		// Slots that read one image the same way (e.g. packed ORM) share one texture.
		if (std::ranges::none_of(texture_owners, [&](const MaterialHandle& existing)
			{ return existing->get_id() == owner->get_id(); }))
		{
			image_sources.emplace_back(owner->get_id(), static_cast<int>(resolved.image_index));
			texture_owners.push_back(std::move(owner));
		}
		return binding;
	};

	if (pbr.baseColorTexture)
		slots.base_color = load_gltf_texture(*pbr.baseColorTexture, ETextureSemantic::COLOR, "baseColorTexture");
	if (pbr.metallicRoughnessTexture)
		slots.metallic_roughness = load_gltf_texture(
			*pbr.metallicRoughnessTexture, ETextureSemantic::LINEAR, "metallicRoughnessTexture");
	if (mat.normalTexture)
		slots.normal = load_gltf_texture(*mat.normalTexture, ETextureSemantic::NORMAL, "normalTexture");
	if (mat.emissiveTexture)
		slots.emissive = load_gltf_texture(*mat.emissiveTexture, ETextureSemantic::COLOR, "emissiveTexture");
	if (mat.occlusionTexture)
		slots.occlusion = load_gltf_texture(*mat.occlusionTexture, ETextureSemantic::LINEAR, "occlusionTexture");

	auto material = std::make_unique<PbrMaterial>(
		glm::vec4(pbr.baseColorFactor[0], pbr.baseColorFactor[1], pbr.baseColorFactor[2], pbr.baseColorFactor[3]),
		pbr.metallicFactor,
		pbr.roughnessFactor,
		std::move(slots),
		mat.normalTexture ? mat.normalTexture->scale : 1.0f,
		PbrMaterial::Properties{
			.alpha_mode = gltf_alpha_mode(mat.alphaMode),
			.alpha_cutoff = mat.alphaCutoff,
			.double_sided = mat.doubleSided,
			.emissive_factor = glm::vec3(mat.emissiveFactor[0], mat.emissiveFactor[1], mat.emissiveFactor[2]),
			.occlusion_strength = mat.occlusionTexture ? mat.occlusionTexture->strength : 1.0f,
		});
	owners.push_back(materials.add(std::move(material)));
	LoadedMaterial loaded{
		.ids = { owners.back()->get_id() },
		.image_sources = std::move(image_sources),
	};
	for (auto& texture_owner : texture_owners)
	{
		loaded.ids.push_back(texture_owner->get_id());
		owners.push_back(std::move(texture_owner));
	}
	gltf_material_to_material[*material_index] = loaded;
	for (const auto& owner : owners)
		cached_material_owners.push_back(owner);
	return loaded;
}

MaterialHandle ResourceLoader::load_texture_bytes(
	MaterialSystem& materials,
	const std::span<const unsigned char> bytes,
	const std::string_view logical_resource_name,
	const ETextureSemantic semantic)
{
	if (semantic == ETextureSemantic::COUNT)
		throw ResourceLoadError("ResourceLoader: invalid texture semantic");
	return materials.add(std::make_unique<TextureMaterial>(
		decode_texture_bytes(std::as_bytes(bytes), semantic, logical_resource_name)));
}
