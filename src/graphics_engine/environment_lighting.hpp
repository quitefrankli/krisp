#pragma once

#include "graphics_engine_texture.hpp"
#include "renderable/material.hpp"

#include <utility>


struct EnvironmentLightingTextures
{
	EnvironmentLightingTextures(
		GraphicsEngineTexture irradiance_,
		GraphicsEngineTexture prefiltered_specular_,
		GraphicsEngineTexture brdf_lut_) :
		irradiance(std::move(irradiance_)),
		prefiltered_specular(std::move(prefiltered_specular_)),
		brdf_lut(std::move(brdf_lut_))
	{
	}

	EnvironmentLightingTextures(EnvironmentLightingTextures&&) noexcept = default;
	EnvironmentLightingTextures(const EnvironmentLightingTextures&) = delete;
	EnvironmentLightingTextures& operator=(const EnvironmentLightingTextures&) = delete;

	void destroy(const VkDevice device, VmaAllocator allocator)
	{
		irradiance.destroy(device, allocator);
		prefiltered_specular.destroy(device, allocator);
		brdf_lut.destroy(device, allocator);
	}

	// Irradiance and the BRDF LUT are sampled from their base level; the prefiltered
	// specular map blends across its roughness mips.
	static PbrMaterial::TextureSampler base_level_sampler()
	{
		return PbrMaterial::TextureSampler::clamp_to_edge(PbrMaterial::TextureSampler::MipmapMode::NONE);
	}
	static PbrMaterial::TextureSampler mip_chain_sampler()
	{
		return PbrMaterial::TextureSampler::clamp_to_edge(PbrMaterial::TextureSampler::MipmapMode::LINEAR);
	}

	GraphicsEngineTexture irradiance;
	GraphicsEngineTexture prefiltered_specular;
	GraphicsEngineTexture brdf_lut;
};
