#pragma once

#include "identifications.hpp"
#include "entity_component_system/material_system.hpp"
#include "entity_component_system/mesh_system.hpp"

#include <filesystem>
#include <optional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Identity of data loaded from an external model or texture. Runtime IDs are
// not stable across a scene reload; this record is the stable identity used by
// the scene serializer.
enum class EExternalResourceKind
{
	Model,
	Texture,
};

struct ImportedResourceProvenance
{
	EExternalResourceKind kind = EExternalResourceKind::Model;
	std::string source;
	std::string member;
	std::shared_ptr<const std::string> registration;
	int scene = -1;
	int node = -1;
	int primitive = -1;
	int material = -1;
	int image = -1;
	int texture_semantic = -1;
	int skin = -1;
	int animation = -1;
};

std::string_view registration_text(const ImportedResourceProvenance& provenance);
bool same_registration(
	const ImportedResourceProvenance& left, const ImportedResourceProvenance& right);

struct PbrTextureOverride
{
	enum class Mode
	{
		Cleared,
		Replaced,
	};

	Mode mode = Mode::Cleared;
	MaterialID texture{0};
	PbrMaterial::TextureSampler sampler = PbrMaterial::TextureSampler::repeat();
};

struct ImportedPbrMaterialOverride
{
	struct SourceMaterial
	{
		glm::vec4 base_color_factor{1.0f};
		float metallic_factor = 1.0f;
		float roughness_factor = 1.0f;
		float normal_scale = 1.0f;
		PbrMaterial::Properties properties;
		PbrMaterial::TextureSlots textures;
	};

	ImportedResourceProvenance source;
	SourceMaterial original;
	std::optional<glm::vec4> base_color_factor;
	std::optional<float> metallic_factor;
	std::optional<float> roughness_factor;
	std::optional<float> normal_scale;
	std::optional<EAlphaMode> alpha_mode;
	std::optional<float> alpha_cutoff;
	std::optional<bool> double_sided;
	std::optional<glm::vec3> emissive_factor;
	std::optional<float> occlusion_strength;
	std::optional<PbrTextureOverride> base_color_texture;
	std::optional<PbrTextureOverride> metallic_roughness_texture;
	std::optional<PbrTextureOverride> normal_texture;
	std::optional<PbrTextureOverride> emissive_texture;
	std::optional<PbrTextureOverride> occlusion_texture;
};

// Stable identities of the external resources one ECS has loaded. Lookups
// accept the owning stores so entries whose runtime resource has been released
// are not matched.
class ResourceProvenance
{
public:
	void register_mesh(MeshID id, ImportedResourceProvenance provenance);
	void register_material(MaterialID id, ImportedResourceProvenance provenance);
	void register_material_override(MaterialID id, ImportedPbrMaterialOverride material_override);
	void register_skeleton(SkeletonID id, ImportedResourceProvenance provenance);
	void register_animation(AnimationID id, ImportedResourceProvenance provenance);

	const ImportedResourceProvenance* mesh(MeshID id) const;
	const ImportedResourceProvenance* material(MaterialID id) const;
	const ImportedPbrMaterialOverride* material_override(MaterialID id) const;
	const ImportedResourceProvenance* skeleton(SkeletonID id) const;
	const ImportedResourceProvenance* animation(AnimationID id) const;
	std::optional<MeshID> find_mesh(
		const MeshSystem& meshes, const ImportedResourceProvenance& provenance) const;
	std::optional<MaterialID> find_material(
		const MaterialSystem& materials, const ImportedResourceProvenance& provenance) const;
	std::optional<SkeletonID> find_skeleton(const ImportedResourceProvenance& provenance) const;
	std::optional<AnimationID> find_animation(const ImportedResourceProvenance& provenance) const;

	void erase_skeleton(SkeletonID id);
	void erase_animation(AnimationID id);

private:
	std::unordered_map<MeshID, ImportedResourceProvenance> meshes;
	std::unordered_map<MaterialID, std::vector<ImportedResourceProvenance>> materials;
	std::unordered_map<MaterialID, ImportedPbrMaterialOverride> material_overrides;
	std::unordered_map<SkeletonID, ImportedResourceProvenance> skeletons;
	std::unordered_map<AnimationID, ImportedResourceProvenance> animations;
};
