#include "graphics_engine_texture_manager.hpp"
#include "graphics_engine/graphics_engine.hpp"
#include "environment_map_asset.hpp"
#include "environment_map_processor.hpp"
#include "entity_component_system/material_system.hpp"

#include <fmt/format.h>

#include <array>
#include <numeric>


namespace
{
VkFormat texture_format(const TextureMaterial& material)
{
	const bool linear = material.semantic != ETextureSemantic::COLOR;
	switch (material.format)
	{
	case ETextureFormat::RGBA8:
		return linear ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_R8G8B8A8_SRGB;
	case ETextureFormat::BC3:
		return linear ? VK_FORMAT_BC3_UNORM_BLOCK : VK_FORMAT_BC3_SRGB_BLOCK;
	case ETextureFormat::BC4:
		return VK_FORMAT_BC4_UNORM_BLOCK;
	case ETextureFormat::BC5:
		return VK_FORMAT_BC5_UNORM_BLOCK;
	}
	throw std::runtime_error("GraphicsEngineTextureManager: unknown texture format");
}

const TextureMaterial& require_texture_material(const MaterialHandle& owner)
{
	const auto* material = dynamic_cast<const TextureMaterial*>(&owner->get());
	if (!material)
		throw std::runtime_error(fmt::format(
			"GraphicsEngineTextureManager: material {} is not a TextureMaterial",
			owner->get_id().get_underlying()));
	return *material;
}

ProcessedEnvironmentImage make_neutral_environment_image(const uint32_t layer_count)
{
	ProcessedEnvironmentImage image{
		.width = 1,
		.height = 1,
		.layer_count = layer_count,
		.mip_sizes = { static_cast<size_t>(layer_count) * 4 },
	};
	image.rgba8_linear.resize(image.mip_sizes.front(), std::byte{0});
	for (uint32_t layer = 0; layer < layer_count; ++layer)
		image.rgba8_linear[layer * 4 + 3] = std::byte{255};
	return image;
}
}


GraphicsEngineTextureManager::GraphicsEngineTextureManager(GraphicsEngine& engine) :
	GraphicsEngineBaseModule(engine)
{
	LOG_INFO(Utility::get_logger(),
			 "GraphicsEngineTextureManager: chosen max anisotropy:={}",
			 engine.get_device_module().get_physical_device_properties().properties.limits.maxSamplerAnisotropy);
}

GraphicsEngineTextureManager::~GraphicsEngineTextureManager()
{
	for (auto& [texture_id, texture_unit] : texture_units)
	{
		texture_unit.destroy(get_logical_device(), get_graphics_engine().get_allocator());
	}
	for (auto& [semantic, texture_unit] : neutral_textures)
		texture_unit.destroy(get_logical_device(), get_graphics_engine().get_allocator());
	for (auto& entry : environment_lighting)
		entry.second.destroy(get_logical_device(), get_graphics_engine().get_allocator());
	if (neutral_environment_lighting)
		neutral_environment_lighting->destroy(get_logical_device(), get_graphics_engine().get_allocator());

	for (auto& [sampler_type, sampler] : samplers)
	{
		vkDestroySampler(get_logical_device(), sampler, nullptr);
	}
}

GraphicsEngineTexture& GraphicsEngineTextureManager::fetch_texture(
	const MaterialHandle& material_owner,
	PbrMaterial::TextureSampler sampler_type)
{
	const MaterialID id = material_owner->get_id();
	if (texture_units.contains(id))
	{
		auto& texture = texture_units.at(id);
		texture.set_texture_sampler(fetch_sampler(sampler_type));
		return texture;
	}

	const auto& material = require_texture_material(material_owner);
	// TODO: Release CPU-side texture data after a successful upload. Cubemap uploads
	// currently depend on retaining their six source materials and must be handled first.
	return texture_units.emplace(id, create_texture(material, sampler_type)).first->second;
}

VkSampler GraphicsEngineTextureManager::fetch_sampler(PbrMaterial::TextureSampler sampler_type)
{
	auto it = samplers.find(sampler_type);
	if (it != samplers.end())
	{
		return it->second;
	}

	return samplers.emplace(sampler_type, create_texture_sampler(sampler_type)).first->second;
}

GraphicsEngineTexture& GraphicsEngineTextureManager::fetch_neutral_texture(
	const ETextureSemantic semantic)
{
	if (semantic == ETextureSemantic::COUNT)
		throw std::invalid_argument("invalid neutral texture semantic");
	if (neutral_textures.contains(semantic))
		return neutral_textures.at(semantic);

	std::vector<std::byte> pixel{
		std::byte{255}, std::byte{255}, std::byte{255}, std::byte{255} };
	if (semantic == ETextureSemantic::NORMAL)
		pixel = { std::byte{128}, std::byte{128}, std::byte{255}, std::byte{255} };
	TextureMaterial material;
	material.data = std::make_unique<OwnedTextureData>(std::move(pixel));
	material.data_len = 4;
	material.width = 1;
	material.height = 1;
	material.channels = 4;
	material.mip_sizes = { 4 };
	material.semantic = semantic;
	material.source = "(neutral PBR binding)";
	return neutral_textures.emplace(
		semantic, create_texture(material, PbrMaterial::TextureSampler::repeat())).first->second;
}

GraphicsEngineTexture& GraphicsEngineTextureManager::fetch_cubemap_texture(
	const CubeMapMatGroup& material_group)
{
	// We assume the first image is representative of the entire cubemap
	// However we should also note that there is an edge case where there exists another cubemap
	// such that it contains the same first image but the rest of the images are different
	// I really don't ever see this ever happening but it's a possibility
	const auto representative_id = material_group.get_material_id(0);
	if (texture_units.contains(representative_id))
	{
		return texture_units.at(representative_id);
	}

	const auto& representative_material = material_group.get_material(0);
	const auto* representative_texture =
		dynamic_cast<const TextureMaterial*>(&representative_material);
	if (!representative_texture)
		throw std::runtime_error("GraphicsEngineTextureManager: cubemap material is not a texture");
	const auto& representative_texture_material = *representative_texture;
	const uint32_t width = representative_texture_material.width;
	const uint32_t height = representative_texture_material.height;
	const uint32_t channels = representative_texture_material.channels;
	if (channels != 4)
		throw std::runtime_error(fmt::format(
			"GraphicsEngineTextureManager: cubemap material {} has {} channels; expected 4",
			representative_id.get_underlying(), channels));
	for (size_t index = 0; index < material_group.size(); ++index)
	{
		const auto* material =
			dynamic_cast<const TextureMaterial*>(&material_group.get_material(index));
		if (!material)
			throw std::runtime_error(
				"GraphicsEngineTextureManager: cubemap material is not a texture");
		if (width != material->width || height != material->height || channels != material->channels)
			throw std::runtime_error(
				"GraphicsEngineTextureManager: cubemap textures do not have matching dimensions and channels");
	}

	VkImage texture_image = VK_NULL_HANDLE;
	VmaAllocation allocation = nullptr;
	create_cubemap_texture_image(material_group, texture_image, allocation);
	VkImageView texture_image_view = VK_NULL_HANDLE;
	try
	{
		texture_image_view = get_graphics_engine().create_image_view(
			texture_image,
			VK_FORMAT_R8G8B8A8_SRGB, // assume textures are gamma corrected
			VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_VIEW_TYPE_CUBE,
			material_group.size());
		VkSampler texture_sampler = fetch_sampler(PbrMaterial::TextureSampler::repeat());

		return texture_units.try_emplace(
			representative_id,
			texture_image,
			allocation,
			texture_image_view,
			texture_sampler,
			glm::uvec3(width, height, channels)).first->second;
	}
	catch (...)
	{
		if (texture_image_view)
			vkDestroyImageView(get_logical_device(), texture_image_view, nullptr);
		if (texture_image && allocation)
			vmaDestroyImage(get_graphics_engine().get_allocator(), texture_image, allocation);
		throw;
	}
}

const EnvironmentLightingTextures& GraphicsEngineTextureManager::fetch_environment_lighting(
	const RenderableID source,
	const CubeMapMatGroup& material_group,
	const std::optional<std::filesystem::path>& asset_path)
{
	if (environment_lighting.contains(source))
		return environment_lighting.at(source);

	std::array<EnvironmentFace, 6> faces;
	for (size_t index = 0; index < faces.size(); ++index)
	{
		const auto* material = dynamic_cast<const TextureMaterial*>(
			&material_group.get_material(index));
		if (!material || !material->data || material->format != ETextureFormat::RGBA8
			|| material->mip_sizes.size() != 1)
		{
			throw std::runtime_error(
				"GraphicsEngineTextureManager: environment source must be a decoded, single-level RGBA8 cubemap");
		}
		faces[index] = {
			.width = material->width,
			.height = material->height,
			.rgba8_srgb = { material->data->get(), material->data_len },
		};
	}

	ProcessedEnvironment processed;
	if (asset_path)
	{
		LOG_INFO(Utility::get_logger(),
			"GraphicsEngineTextureManager: loading precomputed image-based lighting from '{}'",
			asset_path->string());
		processed = EnvironmentMapAsset::read(*asset_path, faces);
	}
	else
	{
		LOG_INFO(Utility::get_logger(),
			"GraphicsEngineTextureManager: generating image-based lighting for cubemap renderable {}",
			source.get_underlying());
		processed = EnvironmentMapProcessor::process(faces);
	}
	return environment_lighting.emplace(
		source, create_environment_lighting(processed)).first->second;
}

const EnvironmentLightingTextures&
	GraphicsEngineTextureManager::fetch_neutral_environment_lighting()
{
	if (neutral_environment_lighting)
		return *neutral_environment_lighting;

	ProcessedEnvironment environment{
		.irradiance = make_neutral_environment_image(6),
		.prefiltered_specular = make_neutral_environment_image(6),
		.brdf_lut = make_neutral_environment_image(1),
	};
	// A=1, B=0 is the neutral split-sum response; the black specular map still
	// makes the entire specular environment term zero.
	environment.brdf_lut.rgba8_linear[0] = std::byte{255};
	neutral_environment_lighting.emplace(create_environment_lighting(environment));
	return *neutral_environment_lighting;
}

void GraphicsEngineTextureManager::free_texture(MaterialID id)
{
	if (!texture_units.contains(id))
	{
		return;
	}

	texture_units.at(id).destroy(get_logical_device(), get_graphics_engine().get_allocator());
	texture_units.erase(id);
}

GraphicsEngineTexture GraphicsEngineTextureManager::create_texture(
	const TextureMaterial& material,
	PbrMaterial::TextureSampler sampler_type)
{
	const VkFormat format = texture_format(material);
	VkFormatProperties format_properties;
	vkGetPhysicalDeviceFormatProperties(get_physical_device(), format, &format_properties);
	if (!(format_properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT))
		throw std::runtime_error("GraphicsEngineTextureManager: texture format is not supported by this device");
	VkImage texture_image = VK_NULL_HANDLE;
	VmaAllocation allocation = nullptr;
	const auto dim = create_texture_image(material, texture_image, allocation);
	VkImageView texture_image_view = VK_NULL_HANDLE;
	try
	{
		texture_image_view = get_graphics_engine().create_image_view(
			texture_image,
			format,
			VK_IMAGE_ASPECT_COLOR_BIT,
			VK_IMAGE_VIEW_TYPE_2D,
			1,
			material.mip_sizes.empty() ? 1 : static_cast<uint32_t>(material.mip_sizes.size()));
		VkSampler texture_sampler = fetch_sampler(sampler_type);
		return GraphicsEngineTexture(texture_image, allocation, texture_image_view, texture_sampler, dim);
	}
	catch (...)
	{
		if (texture_image_view)
			vkDestroyImageView(get_logical_device(), texture_image_view, nullptr);
		if (texture_image && allocation)
			vmaDestroyImage(get_graphics_engine().get_allocator(), texture_image, allocation);
		throw;
	}
}

EnvironmentLightingTextures GraphicsEngineTextureManager::create_environment_lighting(
	const ProcessedEnvironment& environment)
{
	auto irradiance = create_environment_texture(
		environment.irradiance,
		VK_IMAGE_VIEW_TYPE_CUBE,
		PbrMaterial::TextureSampler::clamp_to_edge(
			PbrMaterial::TextureSampler::MipmapMode::NONE));
	try
	{
		auto prefiltered_specular = create_environment_texture(
			environment.prefiltered_specular,
			VK_IMAGE_VIEW_TYPE_CUBE,
			PbrMaterial::TextureSampler::clamp_to_edge(
				PbrMaterial::TextureSampler::MipmapMode::LINEAR));
		try
		{
			auto brdf_lut = create_environment_texture(
				environment.brdf_lut,
				VK_IMAGE_VIEW_TYPE_2D,
				PbrMaterial::TextureSampler::clamp_to_edge(
					PbrMaterial::TextureSampler::MipmapMode::NONE));
			return EnvironmentLightingTextures(
				std::move(irradiance),
				std::move(prefiltered_specular),
				std::move(brdf_lut));
		}
		catch (...)
		{
			prefiltered_specular.destroy(get_logical_device(), get_graphics_engine().get_allocator());
			throw;
		}
	}
	catch (...)
	{
		irradiance.destroy(get_logical_device(), get_graphics_engine().get_allocator());
		throw;
	}
}

GraphicsEngineTexture GraphicsEngineTextureManager::create_environment_texture(
	const ProcessedEnvironmentImage& image,
	const VkImageViewType view_type,
	const PbrMaterial::TextureSampler sampler_type)
{
	if (image.width == 0 || image.height == 0 || image.layer_count == 0
		|| image.mip_sizes.empty())
		throw std::invalid_argument("environment texture metadata is invalid");
	const size_t total_size = std::accumulate(
		image.mip_sizes.begin(), image.mip_sizes.end(), size_t{0});
	if (total_size == 0 || total_size != image.rgba8_linear.size())
		throw std::invalid_argument("environment texture byte layout is invalid");
	if ((view_type == VK_IMAGE_VIEW_TYPE_CUBE) != (image.layer_count == 6))
		throw std::invalid_argument("environment texture layer count does not match its view type");

	VkImage texture_image = VK_NULL_HANDLE;
	VmaAllocation allocation = nullptr;
	VkImageView texture_image_view = VK_NULL_HANDLE;
	const uint32_t mip_levels = static_cast<uint32_t>(image.mip_sizes.size());
	try
	{
		get_graphics_engine().create_image(
			image.width,
			image.height,
			VK_FORMAT_R8G8B8A8_UNORM,
			VK_IMAGE_TILING_OPTIMAL,
			VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT,
			VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
			texture_image,
			allocation,
			VK_SAMPLE_COUNT_1_BIT,
			image.layer_count,
			view_type == VK_IMAGE_VIEW_TYPE_CUBE ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0,
			mip_levels);
		get_graphics_engine().transition_image_layout(
			texture_image,
			VK_IMAGE_LAYOUT_UNDEFINED,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			nullptr,
			image.layer_count,
			mip_levels);
		get_rsrc_mgr().stage_data_to_image(
			texture_image,
			image.width,
			image.height,
			total_size,
			[&image](std::byte* destination)
			{
				std::memcpy(destination, image.rgba8_linear.data(), image.rgba8_linear.size());
			},
			image.layer_count,
			image.mip_sizes);
		get_graphics_engine().transition_image_layout(
			texture_image,
			VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			nullptr,
			image.layer_count,
			mip_levels);
		texture_image_view = get_graphics_engine().create_image_view(
			texture_image,
			VK_FORMAT_R8G8B8A8_UNORM,
			VK_IMAGE_ASPECT_COLOR_BIT,
			view_type,
			image.layer_count,
			mip_levels);
		return GraphicsEngineTexture(
			texture_image,
			allocation,
			texture_image_view,
			fetch_sampler(sampler_type),
			glm::uvec3(image.width, image.height, image.layer_count));
	}
	catch (...)
	{
		// The pending upload batch may reference the image, so it must complete before destruction.
		get_rsrc_mgr().flush_uploads();
		if (texture_image_view)
			vkDestroyImageView(get_logical_device(), texture_image_view, nullptr);
		if (texture_image && allocation)
			vmaDestroyImage(get_graphics_engine().get_allocator(), texture_image, allocation);
		throw;
	}
}

glm::uvec3 GraphicsEngineTextureManager::create_texture_image(
	const TextureMaterial& material,
	VkImage& texture_image,
	VmaAllocation& allocation)
{
	if (material.channels != 4)
		throw std::runtime_error(fmt::format(
			"GraphicsEngineTextureManager: texture '{}' has {} channels; expected 4",
			material.source, material.channels));
	const VkDeviceSize size = material.data_len;
	const uint32_t mip_levels = material.mip_sizes.empty()
		? 1 : static_cast<uint32_t>(material.mip_sizes.size());

	if (size == 0)
	{
		throw std::runtime_error("GraphicsEngineTextureManager::create_texture_image: supplied material texture is invalid, size=0!");
	}

	texture_image = VK_NULL_HANDLE;
	allocation = nullptr;
	get_graphics_engine().create_image(
		material.width,
		material.height,
		texture_format(material),
		VK_IMAGE_TILING_OPTIMAL,
		VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, // we want to use it as dest and be able to access it from shader to colour the mesh
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
		texture_image,
		allocation,
		VkSampleCountFlagBits::VK_SAMPLE_COUNT_1_BIT,
		1,
		0,
		mip_levels);

	try
	{
		// Copy the staging buffer to the texture image; its initial layout is undefined.
		get_graphics_engine().transition_image_layout(
			texture_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			nullptr, 1, mip_levels);
		get_rsrc_mgr().stage_data_to_image(
			texture_image,
			material.width,
			material.height,
			static_cast<size_t>(size),
			[&material, &size](std::byte* destination)
			{
				std::memcpy(destination, material.data->get(), static_cast<size_t>(size));
			},
			1,
			material.mip_sizes);
		get_graphics_engine().transition_image_layout(
			texture_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
			nullptr, 1, mip_levels);
	}
	catch (...)
	{
		// The pending upload batch may reference the image, so it must complete before destruction.
		get_rsrc_mgr().flush_uploads();
		if (texture_image && allocation)
			vmaDestroyImage(get_graphics_engine().get_allocator(), texture_image, allocation);
		texture_image = VK_NULL_HANDLE;
		allocation = nullptr;
		throw;
	}

	return glm::uvec3(material.width, material.height, material.channels);
}

void GraphicsEngineTextureManager::create_cubemap_texture_image(
	const CubeMapMatGroup& material_group,
	VkImage& texture_image,
	VmaAllocation& allocation)
{
	const auto* representative_material =
		dynamic_cast<const TextureMaterial*>(&material_group.get_material(0));
	if (!representative_material)
		throw std::runtime_error(
			"GraphicsEngineTextureManager: cubemap material is not a texture");
	const unsigned num_textures = material_group.size();

	const uint32_t width = representative_material->width;
	const uint32_t height = representative_material->height;
	const uint32_t channels = representative_material->channels;

	VkDeviceSize layer_size = width * height * channels;
	VkDeviceSize image_size = layer_size * material_group.size();
	if (layer_size == 0)
	{
		throw std::runtime_error("GraphicsEngineTextureManager::create_volume_texture: supplied material texture is invalid, size=0!");
	}

	texture_image = VK_NULL_HANDLE;
	allocation = nullptr;
	get_graphics_engine().create_image(
		width,
		height,
		VK_FORMAT_R8G8B8A8_SRGB, // we may want to reconsider SRGB, for other maps such as normal and specular maps they should be linear
		VK_IMAGE_TILING_OPTIMAL,
		VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT, // we want to use it as dest and be able to access it from shader to colour the mesh
		VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT,
		texture_image,
		allocation,
		VkSampleCountFlagBits::VK_SAMPLE_COUNT_1_BIT,
		num_textures,
		VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT);

	try
	{
		get_graphics_engine().transition_image_layout(
			texture_image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			nullptr, num_textures);
		get_rsrc_mgr().stage_data_to_image(
			texture_image,
			width,
			height,
			static_cast<size_t>(image_size),
			[num_textures, &material_group, &layer_size](std::byte* destination)
			{
				for (auto i = 0; i < num_textures; i++)
				{
					const auto* material =
						dynamic_cast<const TextureMaterial*>(&material_group.get_material(i));
					if (!material)
						throw std::runtime_error(
							"GraphicsEngineTextureManager: cubemap material is not a texture");
					std::memcpy(destination + (layer_size * i), material->data->get(),
						static_cast<size_t>(layer_size));
				}
			},
			num_textures);
		get_graphics_engine().transition_image_layout(
			texture_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, nullptr, num_textures);
	}
	catch (...)
	{
		// The pending upload batch may reference the image, so it must complete before destruction.
		get_rsrc_mgr().flush_uploads();
		if (texture_image && allocation)
			vmaDestroyImage(get_graphics_engine().get_allocator(), texture_image, allocation);
		texture_image = VK_NULL_HANDLE;
		allocation = nullptr;
		throw;
	}
}

VkSampler GraphicsEngineTextureManager::create_texture_sampler(PbrMaterial::TextureSampler sampler_type)
{
	VkSamplerAddressMode address_mode;
	switch (sampler_type.address_mode)
	{
	case PbrMaterial::TextureSampler::AddressMode::REPEAT:
		address_mode = VK_SAMPLER_ADDRESS_MODE_REPEAT;
		break;
	case PbrMaterial::TextureSampler::AddressMode::CLAMP_TO_EDGE:
		address_mode = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		break;
	default:
		throw std::invalid_argument("unsupported texture sampler type!");
	}

	VkSamplerCreateInfo sampler_info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
	const auto vk_filter = [](const PbrMaterial::TextureSampler::FilterMode filter)
	{
		switch (filter)
		{
		case PbrMaterial::TextureSampler::FilterMode::NEAREST:
			return VK_FILTER_NEAREST;
		case PbrMaterial::TextureSampler::FilterMode::LINEAR:
			return VK_FILTER_LINEAR;
		}
		throw std::invalid_argument("unsupported texture filter type!");
	};
	sampler_info.magFilter = vk_filter(sampler_type.mag_filter);
	sampler_info.minFilter = vk_filter(sampler_type.min_filter);
	// U,V,W is convention for texture space dimensions
	sampler_info.addressModeU = address_mode;
	sampler_info.addressModeV = address_mode;
	sampler_info.addressModeW = address_mode;
	sampler_info.anisotropyEnable = sampler_type.min_filter == PbrMaterial::TextureSampler::FilterMode::LINEAR
		&& sampler_type.mag_filter == PbrMaterial::TextureSampler::FilterMode::LINEAR;
	sampler_info.maxAnisotropy = sampler_info.anisotropyEnable
		? get_graphics_engine().get_device_module().get_physical_device_properties().properties.limits.maxSamplerAnisotropy
		: 1.0f;
	sampler_info.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
	sampler_info.unnormalizedCoordinates = false; // specifies coordinate system to address texels, in real world this is always true
										  // so that you can use textures of varying resolutions with same coordinates
	sampler_info.compareEnable = false; // if enabled, texels will first be compared to a value and the result of comparison is used in filtering
	sampler_info.compareOp = VK_COMPARE_OP_ALWAYS;
	sampler_info.mipmapMode = sampler_type.mipmap_mode
		== PbrMaterial::TextureSampler::MipmapMode::LINEAR
		? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
	sampler_info.mipLodBias = 0.0f;
	sampler_info.minLod = 0.0f;
	sampler_info.maxLod = sampler_type.mipmap_mode
		== PbrMaterial::TextureSampler::MipmapMode::NONE
		? 0.0f : VK_LOD_CLAMP_NONE;

	VkSampler texture_sampler;
	if (vkCreateSampler(get_logical_device(), &sampler_info, nullptr, &texture_sampler) != VK_SUCCESS)
	{
		throw std::runtime_error("failed to create texture sampler!");
	}

	return texture_sampler;
}
