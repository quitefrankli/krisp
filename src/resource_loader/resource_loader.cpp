#include "resource_loader.hpp"
#include "gltf_document.hpp"
#include "resource_loader_mesh.ipp"
#include "resource_loader_animation.ipp"
#include "resource_loader_material.ipp"
#include "entity_component_system/ecs.hpp"
#include "entity_component_system/material_system.hpp"
#include "entity_component_system/mesh_system.hpp"
#include "serialization/resource_provenance.hpp"
#include "utility.hpp"
#include "asset_processing/asset_processing_error.hpp"
#include "asset_processing/meshopt.hpp"
#include "asset_processing/tangents.hpp"

#include <fmt/core.h>
#include <glm/gtc/type_ptr.hpp>

#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>

namespace
{
using fastgltf::Extensions;

// Extensions the importer decodes.
constexpr Extensions DECODED_EXTENSIONS = Extensions::EXT_meshopt_compression
	| Extensions::KHR_meshopt_compression
	| Extensions::KHR_mesh_quantization
	| Extensions::MSFT_texture_dds;

// Extensions parsed only so that material validation can reject their use with
// a precise diagnostic instead of the parser rejecting the whole document.
constexpr Extensions REJECTED_MATERIAL_EXTENSIONS = Extensions::KHR_texture_transform
	| Extensions::KHR_texture_basisu
	| Extensions::EXT_texture_webp
	| Extensions::EXT_texture_avif
	| Extensions::KHR_materials_anisotropy
	| Extensions::KHR_materials_clearcoat
	| Extensions::KHR_materials_diffuse_transmission
	| Extensions::KHR_materials_dispersion
	| Extensions::KHR_materials_emissive_strength
	| Extensions::KHR_materials_ior
	| Extensions::KHR_materials_iridescence
	| Extensions::KHR_materials_pbrSpecularGlossiness
	| Extensions::KHR_materials_sheen
	| Extensions::KHR_materials_specular
	| Extensions::KHR_materials_transmission
	| Extensions::KHR_materials_unlit
	| Extensions::KHR_materials_variants
	| Extensions::KHR_materials_volume
	| Extensions::MSFT_packing_normalRoughnessMetallic
	| Extensions::MSFT_packing_occlusionRoughnessMetallic;

// Replaces an external URI source with a view of its file contents, which the
// document keeps, and returns the URI; returns an empty string when the source
// is already resident.
std::string resolve_external_source(
	GltfDocument& document,
	fastgltf::DataSource& source,
	const ResourceLoader::DependencyReader& dependency_reader)
{
	const auto* external = std::get_if<fastgltf::sources::URI>(&source);
	if (!external)
		return {};
	std::string uri(external->uri->path());
	if (!dependency_reader)
		throw ResourceLoadError(fmt::format("ResourceLoader: external glTF dependency '{}' has no reader", uri));
	// Moving a vector keeps its heap storage, so the view stays valid.
	const auto& file = document.external_files.emplace_back(dependency_reader(uri));
	if (external->fileByteOffset > file.size())
		throw ResourceLoadError(fmt::format("ResourceLoader: external glTF dependency '{}' is truncated", uri));
	const std::span bytes = std::as_bytes(std::span(file)).subspan(external->fileByteOffset);
	source = fastgltf::sources::ByteView{ .bytes = bytes, .mimeType = external->mimeType };
	return uri;
}

void resolve_external_sources(GltfDocument& document, const ResourceLoader::DependencyReader& dependency_reader)
{
	for (auto& buffer : document.asset.buffers)
		resolve_external_source(document, buffer.data, dependency_reader);
	document.image_uris.reserve(document.asset.images.size());
	for (auto& image : document.asset.images)
		document.image_uris.push_back(resolve_external_source(document, image.data, dependency_reader));
}

AssetProcessing::MeshoptMode meshopt_mode(const fastgltf::MeshoptCompressionMode mode)
{
	switch (mode)
	{
	case fastgltf::MeshoptCompressionMode::Attributes: return AssetProcessing::MeshoptMode::Attributes;
	case fastgltf::MeshoptCompressionMode::Triangles: return AssetProcessing::MeshoptMode::Triangles;
	case fastgltf::MeshoptCompressionMode::Indices: return AssetProcessing::MeshoptMode::Indices;
	}
	throw ResourceLoadError("ResourceLoader: unknown meshopt compression mode");
}

AssetProcessing::MeshoptFilter meshopt_filter(const fastgltf::MeshoptCompressionFilter filter)
{
	switch (filter)
	{
	case fastgltf::MeshoptCompressionFilter::None: return AssetProcessing::MeshoptFilter::None;
	case fastgltf::MeshoptCompressionFilter::Octahedral: return AssetProcessing::MeshoptFilter::Octahedral;
	case fastgltf::MeshoptCompressionFilter::Quaternion: return AssetProcessing::MeshoptFilter::Quaternion;
	case fastgltf::MeshoptCompressionFilter::Exponential: return AssetProcessing::MeshoptFilter::Exponential;
	case fastgltf::MeshoptCompressionFilter::Color: return AssetProcessing::MeshoptFilter::Color;
	}
	throw ResourceLoadError("ResourceLoader: unknown meshopt compression filter");
}

void decode_meshopt_views(GltfDocument& document)
{
	const auto& asset = document.asset;
	document.decoded_views.resize(asset.bufferViews.size());
	for (size_t index = 0; index < asset.bufferViews.size(); ++index)
	{
		const auto& view = asset.bufferViews[index];
		if (!view.meshoptCompression)
			continue;
		const auto& compression = *view.meshoptCompression;
		const auto fail = [index](const std::string_view reason)
		{
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: meshopt buffer view {} {}", index, reason));
		};
		const auto source = GltfImport::source_bytes(asset.buffers.at(compression.bufferIndex).data);
		if (compression.byteOffset > source.size() || compression.byteLength > source.size() - compression.byteOffset)
			fail("is outside its buffer");
		if (compression.byteStride == 0
			|| compression.count > std::numeric_limits<size_t>::max() / compression.byteStride
			|| compression.count * compression.byteStride != view.byteLength)
			fail("has an inconsistent decoded size");

		try
		{
			document.decoded_views[index] = AssetProcessing::decode_meshopt_view(
				source.subspan(compression.byteOffset, compression.byteLength),
				compression.count, compression.byteStride,
				meshopt_mode(compression.mode), meshopt_filter(compression.filter));
		}
		catch (const AssetProcessingError& error)
		{
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: meshopt buffer view {}: {}", index, error.what()));
		}
	}
}

ResourceDocument parse_document(
	const std::span<const unsigned char> bytes,
	const std::string_view logical_name,
	const ResourceLoader::DependencyReader& dependency_reader)
{
	const auto extension = std::filesystem::path(logical_name).extension();
	if (extension != ".glb" && extension != ".gltf")
		throw ResourceLoadError(fmt::format(
			"ResourceLoader: unsupported glTF file format: {}", logical_name));
	if (bytes.empty())
		throw ResourceLoadError(fmt::format("ResourceLoader: invalid document size: {}", logical_name));
	const auto fail = [logical_name](const fastgltf::Error error)
	{
		throw ResourceLoadError(fmt::format(
			"ResourceLoader: failed to load '{}': {}", logical_name, GltfImport::error_message(error)));
	};

	auto data = fastgltf::GltfDataBuffer::FromBytes(
		reinterpret_cast<const std::byte*>(bytes.data()), bytes.size());
	if (data.error() != fastgltf::Error::None)
		fail(data.error());
	fastgltf::Parser parser(DECODED_EXTENSIONS | REJECTED_MATERIAL_EXTENSIONS);
	// External URIs are resolved through the dependency reader below, so the
	// parser is given no directory and loads no external files itself.
	auto asset = parser.loadGltf(data.get(), {}, fastgltf::Options::None);
	if (asset.error() != fastgltf::Error::None)
		fail(asset.error());

	auto document = std::make_shared<GltfDocument>();
	document->asset = std::move(asset.get());
	try
	{
		resolve_external_sources(*document, dependency_reader);
	}
	catch (const ResourceLoadError& error)
	{
		throw ResourceLoadError(fmt::format("ResourceLoader: failed to load '{}': {}", logical_name, error.what()));
	}
	decode_meshopt_views(*document);
	return { .gltf = std::move(document) };
}
}

std::vector<unsigned char> ResourceLoader::read_file(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file || file.tellg() < 0)
		throw ResourceLoadError("Cannot open asset: " + path.string());
	const auto size = static_cast<uint64_t>(file.tellg());
	if (size > std::numeric_limits<size_t>::max() || size > std::numeric_limits<std::streamsize>::max())
		throw ResourceLoadError("Asset exceeds addressable input size");
	std::vector<unsigned char> bytes(static_cast<size_t>(size));
	file.seekg(0);
	if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
		throw ResourceLoadError("Cannot read asset: " + path.string());
	return bytes;
}

ResourceDocument ResourceLoader::read_document(const std::filesystem::path& file_path)
{
	ResourceLoadObservation::Stage stage(ResourceLoadStage::Document);
	const auto directory = file_path.parent_path();
	return parse_document(read_file(file_path), file_path.string(), [&directory](const std::string_view uri)
	{
		ResourceLoadObservation::Stage dependency(ResourceLoadStage::DependencyRead);
		return read_file(directory / uri);
	});
}

ResourceDocument ResourceLoader::read_document(
	const std::span<const unsigned char> bytes,
	const std::string_view logical_name,
	DependencyReader dependency_reader)
{
	ResourceLoadObservation::Stage stage(ResourceLoadStage::Document);
	return parse_document(bytes, logical_name, dependency_reader);
}

namespace
{
Maths::Transform node_transform(const fastgltf::Node& node)
{
	Maths::Transform transform;
	std::visit(fastgltf::visitor{
		[&](const fastgltf::TRS& trs)
		{
			transform.set_pos({ trs.translation[0], trs.translation[1], trs.translation[2] });
			transform.set_orient({ trs.rotation[3], trs.rotation[0], trs.rotation[1], trs.rotation[2] });
			transform.set_scale({ trs.scale[0], trs.scale[1], trs.scale[2] });
		},
		[&](const fastgltf::math::nmat4x4& matrix)
		{
			transform.set_mat4(glm::make_mat4(matrix.data()));
		},
	}, node.transform);
	return Maths::Transform(GltfImport::to_krisp_basis(transform.get_mat4()));
}

struct NodeInstance
{
	size_t node_index;
	glm::mat4 world_transform;
};

std::vector<int> get_parent_nodes(const fastgltf::Asset& model)
{
	std::vector<int> parents(model.nodes.size(), -1);
	for (size_t parent = 0; parent < model.nodes.size(); ++parent)
		for (const size_t child : model.nodes[parent].children)
			parents.at(child) = static_cast<int>(parent);
	return parents;
}

std::unordered_map<std::string, size_t> require_named_target_bones(const std::vector<Bone>& bones)
{
	std::unordered_map<std::string, size_t> indices;
	for (size_t index = 0; index < bones.size(); ++index)
	{
		if (bones[index].name.empty())
			throw ResourceLoadError("ResourceLoader: target skeleton contains an unnamed bone");
		if (!indices.emplace(bones[index].name, index).second)
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: target skeleton contains duplicate bone name '{}'", bones[index].name));
		if (bones[index].parent_node != Bone::NO_PARENT && bones[index].parent_node >= bones.size())
			throw ResourceLoadError("ResourceLoader: target skeleton contains an invalid parent index");
	}
	return indices;
}

std::optional<std::vector<size_t>> exact_joint_mapping(
	const fastgltf::Asset& model,
	const fastgltf::Skin& skin,
	const std::vector<Bone>& target_bones,
	const std::unordered_map<std::string, size_t>& target_by_name,
	const std::vector<int>& node_parents)
{
	if (skin.joints.size() != target_bones.size())
		return std::nullopt;

	std::unordered_map<size_t, size_t> source_joint_indices;
	std::unordered_set<std::string> source_names;
	std::vector<size_t> mapping;
	mapping.reserve(skin.joints.size());
	for (size_t source_index = 0; source_index < skin.joints.size(); ++source_index)
	{
		const size_t node_index = skin.joints[source_index];
		if (node_index >= model.nodes.size())
			return std::nullopt;
		const auto& name = model.nodes[node_index].name;
		const auto target = target_by_name.find(name);
		if (name.empty() || target == target_by_name.end() || !source_names.insert(name).second)
			return std::nullopt;
		source_joint_indices.emplace(node_index, source_index);
		mapping.push_back(target->second);
	}

	for (size_t source_index = 0; source_index < skin.joints.size(); ++source_index)
	{
		int parent = node_parents.at(skin.joints[source_index]);
		while (parent >= 0 && !source_joint_indices.contains(static_cast<size_t>(parent)))
			parent = node_parents.at(parent);

		const auto target_index = mapping[source_index];
		const auto target_parent = target_bones[target_index].parent_node;
		const std::string source_parent_name = parent < 0 ? std::string{} : model.nodes[parent].name;
		const std::string target_parent_name = target_parent == Bone::NO_PARENT
			? std::string{} : target_bones[target_parent].name;
		if (source_parent_name != target_parent_name)
			return std::nullopt;
	}
	return mapping;
}

void validate_inverse_bind_poses(
	const std::vector<Bone>& source_bones,
	const std::vector<Bone>& target_bones,
	const std::vector<size_t>& source_to_target)
{
	constexpr float tolerance = 0.001f;
	for (size_t source_index = 0; source_index < source_bones.size(); ++source_index)
	{
		const auto& source = source_bones[source_index].inverse_bind_pose.get_mat4();
		const auto& target = target_bones[source_to_target[source_index]].inverse_bind_pose.get_mat4();
		float maximum_difference = 0.0f;
		for (size_t column = 0; column < 4; ++column)
			for (size_t row = 0; row < 4; ++row)
			{
				if (!std::isfinite(source[column][row]) || !std::isfinite(target[column][row]))
					throw ResourceLoadError(fmt::format(
						"ResourceLoader: inverse bind pose for joint '{}' contains a non-finite value",
						source_bones[source_index].name));
				maximum_difference = std::max(maximum_difference,
					std::abs(source[column][row] - target[column][row]));
			}
		if (maximum_difference > tolerance)
			throw ResourceLoadError(fmt::format(
				"ResourceLoader: inverse bind pose for joint '{}' is incompatible with the target skeleton (maximum element difference {})",
				source_bones[source_index].name, maximum_difference));
	}
}

void remap_joint_indices(
	std::vector<glm::vec4>& joints,
	const std::vector<size_t>& source_to_target)
{
	for (auto& vertex_joints : joints)
		for (size_t influence = 0; influence < 4; ++influence)
		{
			const float value = vertex_joints[influence];
			if (!std::isfinite(value) || value < 0.0f || std::floor(value) != value
				|| value >= static_cast<float>(source_to_target.size()))
				throw ResourceLoadError("ResourceLoader: JOINTS_0 contains an invalid skin joint index");
			vertex_joints[influence] = static_cast<float>(
				source_to_target[static_cast<size_t>(value)]);
		}
}

std::vector<NodeInstance> collect_mesh_nodes(const fastgltf::Asset& model, const fastgltf::Scene& scene)
{
	std::vector<NodeInstance> nodes;
	std::function<void(size_t, const glm::mat4&)> visit = [&](const size_t index, const glm::mat4& parent)
	{
		const auto& node = model.nodes.at(index);
		const glm::mat4 world = parent * node_transform(node).get_mat4();
		if (node.meshIndex)
			nodes.push_back({ index, world });
		for (const size_t child : node.children)
			visit(child, world);
	};
	for (const size_t root : scene.nodeIndices)
		visit(root, Maths::identity_mat);
	return nodes;
}

std::vector<Bone> load_bones(const GltfDocument& document, const size_t skin_index)
{
	const auto& model = document.asset;
	const auto& skin = model.skins.at(skin_index);
	if (skin.joints.empty())
		throw ResourceLoadError("ResourceLoader: skin has no joints");

	std::unordered_map<size_t, uint32_t> node_to_joint;
	for (uint32_t joint = 0; joint < skin.joints.size(); ++joint)
		node_to_joint.emplace(skin.joints[joint], joint);

	std::vector<Bone> bones(skin.joints.size());
	if (skin.inverseBindMatrices)
	{
		constexpr auto matrix_error = "ResourceLoader: inverse bind matrices must be float mat4 values matching joints";
		const auto& accessor = GltfImport::checked_accessor(
			document, *skin.inverseBindMatrices, fastgltf::AccessorType::Mat4, matrix_error);
		if (accessor.componentType != fastgltf::ComponentType::Float || accessor.count != skin.joints.size())
			throw ResourceLoadError(matrix_error);
		const auto matrices = GltfImport::read_accessor<glm::mat4>(document, accessor);
		for (size_t joint = 0; joint < bones.size(); ++joint)
			bones[joint].inverse_bind_pose.set_mat4(GltfImport::to_krisp_basis(matrices[joint]));
	}

	const auto parents = get_parent_nodes(model);
	for (uint32_t joint = 0; joint < skin.joints.size(); ++joint)
	{
		const size_t node_index = skin.joints[joint];
		auto& bone = bones[joint];
		bone.name = model.nodes.at(node_index).name;
		glm::mat4 local = node_transform(model.nodes.at(node_index)).get_mat4();
		int parent = parents.at(node_index);
		std::vector<int> intermediary_nodes;
		while (parent >= 0 && !node_to_joint.contains(static_cast<size_t>(parent)))
		{
			intermediary_nodes.push_back(parent);
			parent = parents.at(parent);
		}
		// A scene node above a skeleton places the whole model; it is represented by
		// Renderable::local_transform and must not become part of the root bone. Helper
		// nodes between two joints, however, are part of the skeleton hierarchy.
		if (parent >= 0)
		{
			for (const int intermediary : intermediary_nodes)
				local = node_transform(model.nodes.at(intermediary)).get_mat4() * local;
		}
		bone.relative_transform.set_mat4(local);
		bone.original_transform = bone.relative_transform;
		bone.parent_node = parent >= 0 ? node_to_joint.at(parent) : Bone::NO_PARENT;
	}
	return bones;
}

void add_warning(ResourceLoader::LoadedModel& result, const ResourceLoader::LoadOptions& options, std::string message)
{
	if (options.strict)
		throw ResourceLoadError(message);
	result.warnings.push_back({ std::move(message) });
}
}

ResourceLoader::DecodedModel ResourceLoader::decode_model(
	const ResourceDocument& document,
	const std::string_view provenance_source,
	const LoadOptions& options,
	MeshSystem& meshes,
	MaterialSystem& materials,
	const std::vector<Bone>* requested_target_bones,
	ResourceLoader* material_cache)
{
	try
	{
	if (!document.gltf)
		throw ResourceLoadError("ResourceLoader: document has no decoded model");
	const auto& gltf = *document.gltf;
	const auto& model = gltf.asset;
	if (model.scenes.empty())
		throw ResourceLoadError("ResourceLoader::load_model: model contains no scenes");

	const int scene_index = options.scene_index.value_or(static_cast<int>(model.defaultScene.value_or(0)));
	if (scene_index < 0 || scene_index >= static_cast<int>(model.scenes.size()))
		throw ResourceLoadError("ResourceLoader::load_model: requested scene is out of range");

	DecodedModel decoded;
	LoadedModel& result = decoded.model;
	const auto node_instances = collect_mesh_nodes(model, model.scenes[scene_index]);
	std::unordered_set<size_t> used_materials;
	for (const auto& instance : node_instances)
	{
		const auto& node = model.nodes.at(instance.node_index);
		if (*node.meshIndex >= model.meshes.size())
			throw ResourceLoadError("ResourceLoader::load_model: node references an invalid mesh");
		for (const auto& primitive : model.meshes[*node.meshIndex].primitives)
			if (primitive.materialIndex)
			{
				if (*primitive.materialIndex >= model.materials.size())
					throw ResourceLoadError(fmt::format(
						"ResourceLoader: primitive references invalid material {}", *primitive.materialIndex));
				used_materials.insert(*primitive.materialIndex);
			}
	}
	validate_gltf_materials(gltf, used_materials, result.warnings, options.strict);
	if (!model.animations.empty())
		add_warning(result, options,
			"ResourceLoader::load_model: animations were ignored; bind a registered animation asset to load them explicitly");
	ResourceLoader local_cache;
	auto& scratch = material_cache ? *material_cache : local_cache;

	const std::vector<Bone>* target_bones = nullptr;
	std::unordered_map<std::string, size_t> target_by_name;
	std::vector<int> node_parents;
	if (options.target_skeleton)
	{
		if (!requested_target_bones)
			throw ResourceLoadError("ResourceLoader: target skeleton bones are required for decoded remapping");
		target_bones = requested_target_bones;
		target_by_name = require_named_target_bones(*target_bones);
		node_parents = get_parent_nodes(model);
	}

	auto& skins = decoded.skins;
	std::unordered_map<int, std::vector<size_t>> target_mappings;
	for (const NodeInstance& instance : node_instances)
	{
		const auto& node = model.nodes.at(instance.node_index);
		const auto& gltf_mesh = model.meshes.at(*node.meshIndex);
		const int skin_index = GltfImport::index_or_none(node.skinIndex);

		LoadedMesh loaded_mesh;
		loaded_mesh.name = node.name.empty() ? gltf_mesh.name : node.name;
		loaded_mesh.source_node = static_cast<int>(instance.node_index);
		loaded_mesh.source_skin = skin_index;

		std::optional<SkeletonID> skeleton;
		if (node.skinIndex)
		{
			if (*node.skinIndex >= model.skins.size())
				throw ResourceLoadError("ResourceLoader::load_model: node references an invalid skin");
			auto it = skins.find(skin_index);
			if (it == skins.end())
				it = skins.emplace(skin_index, load_bones(gltf, *node.skinIndex)).first;
			if (options.target_skeleton)
			{
				auto mapping = target_mappings.find(skin_index);
				if (mapping == target_mappings.end())
				{
					auto compatible = exact_joint_mapping(
						model, model.skins[*node.skinIndex], *target_bones, target_by_name, node_parents);
					if (!compatible)
						throw ResourceLoadError(
							"ResourceLoader: model skin is incompatible with the target skeleton");
					validate_inverse_bind_poses(it->second, *target_bones, *compatible);
					mapping = target_mappings.emplace(skin_index, std::move(*compatible)).first;
				}
				skeleton = *options.target_skeleton;
			}
			else
			{
				skins.emplace(skin_index, it->second);
			}
			loaded_mesh.skeleton_id = skeleton;
		}

		for (size_t primitive_index = 0; primitive_index < gltf_mesh.primitives.size(); ++primitive_index)
		{
			const auto& primitive = gltf_mesh.primitives[primitive_index];
			// Geometry is read and its missing normals and tangents are generated in
			// glTF space, so they match tangents baked offline; it is converted to
			// Krisp's basis once complete.
			auto positions = GltfImport::read_vec3(gltf, GltfImport::attribute_accessor(primitive, "POSITION"));
			auto indices = GltfImport::read_indices(gltf, primitive, positions.size());
			if (primitive.type != fastgltf::PrimitiveType::Triangles)
				add_warning(result, options, "ResourceLoader: converted a non-triangle primitive to triangles");
			indices = GltfImport::triangles_from(primitive, std::move(indices), options.allow_non_triangle_primitives);

			std::vector<glm::vec3> normals;
			if (GltfImport::has_attribute(primitive, "NORMAL"))
				normals = GltfImport::read_vec3(gltf, GltfImport::attribute_accessor(primitive, "NORMAL"));
			else if (options.generate_missing_normals)
			{
				add_warning(result, options, "ResourceLoader: generated missing normals");
				normals = AssetProcessing::generate_normals(positions, indices);
			}
			else
				throw ResourceLoadError("ResourceLoader: primitive is missing NORMAL");
			if (positions.size() != normals.size())
				throw ResourceLoadError("ResourceLoader: POSITION and NORMAL counts differ");
			// Generated normals are normalised like authored ones, so a model whose
			// generated normals were baked offline loads identically.
			for (auto& normal : normals)
				normal = glm::normalize(normal);

			std::vector<MaterialHandle> material_owners;
			const auto loaded_material = scratch.load_material(
				materials, primitive.materialIndex, gltf, material_owners);
			const auto* pbr_material = dynamic_cast<const PbrMaterial*>(
				&material_owners.front()->get());
			if (!pbr_material)
				throw ResourceLoadError("ResourceLoader: glTF material is not PBR");
			const bool textured = pbr_material->has_textures();
			const bool normal_mapped = pbr_material->textures.normal.has_value();
			std::vector<glm::vec2> texcoords;
			std::vector<glm::vec4> tangents;
			std::optional<AssetProcessing::TangentRemap> generated_tangents;
			if (textured)
			{
				if (!GltfImport::has_attribute(primitive, "TEXCOORD_0"))
					throw ResourceLoadError(
						"ResourceLoader: textured primitive is missing TEXCOORD_0");
				texcoords = GltfImport::read_vec2(gltf, GltfImport::attribute_accessor(primitive, "TEXCOORD_0"));
				if (texcoords.size() != positions.size())
					throw ResourceLoadError(
						"ResourceLoader: POSITION and TEXCOORD_0 counts differ");
				if (GltfImport::has_attribute(primitive, "TANGENT"))
				{
					const size_t tangent_accessor = GltfImport::attribute_accessor(primitive, "TANGENT");
					if (model.accessors.at(tangent_accessor).componentType != fastgltf::ComponentType::Float)
						throw ResourceLoadError("ResourceLoader: TANGENT must use float components");
					tangents = GltfImport::read_vec4(gltf, tangent_accessor);
					if (tangents.size() != positions.size())
						throw ResourceLoadError("ResourceLoader: POSITION and TANGENT counts differ");
					for (size_t tangent_index = 0; tangent_index < tangents.size(); ++tangent_index)
					{
						auto& tangent = tangents[tangent_index];
						if (!AssetProcessing::is_valid_tangent(tangent, normals[tangent_index]))
							throw ResourceLoadError("ResourceLoader: TANGENT contains invalid values");
						tangent = GltfImport::tangent_to_krisp_basis(tangent);
					}
				}
				else if (normal_mapped)
				{
					if (!options.generate_missing_tangents)
						throw ResourceLoadError(
							"ResourceLoader: normal-mapped primitive is missing TANGENT");
					add_warning(result, options, "ResourceLoader: generated missing tangents");
					generated_tangents = AssetProcessing::generate_tangents(
						positions, normals, texcoords, indices);
					for (auto& tangent : generated_tangents->tangents)
						tangent = GltfImport::tangent_to_krisp_basis(tangent);
					GltfImport::reverse_triangle_winding(generated_tangents->indices);
				}
				else
				{
					tangents.assign(positions.size(), glm::vec4(0.0f));
				}
			}
			for (auto& position : positions)
				position = GltfImport::to_krisp_basis(position);
			for (auto& normal : normals)
				normal = GltfImport::to_krisp_basis(normal);
			GltfImport::reverse_triangle_winding(indices);
			Renderable renderable;
			renderable.name = loaded_mesh.name;
			MeshPtr mesh;
			if (node.skinIndex)
			{
				const bool has_additional_joint_set = std::any_of(
					primitive.attributes.begin(), primitive.attributes.end(), [](const auto& attribute)
				{
					const std::string_view semantic = attribute.name;
					return (semantic.starts_with("JOINTS_") && semantic != "JOINTS_0")
						|| (semantic.starts_with("WEIGHTS_") && semantic != "WEIGHTS_0");
				});
				if (has_additional_joint_set)
					throw ResourceLoadError(
						"ResourceLoader: skinned primitive exceeds the maximum of 4 bone influences per vertex");
				if (!GltfImport::has_attribute(primitive, "JOINTS_0") || !GltfImport::has_attribute(primitive, "WEIGHTS_0"))
					throw ResourceLoadError("ResourceLoader: skinned primitive is missing JOINTS_0 or WEIGHTS_0");
				auto joints = GltfImport::read_joints(gltf, GltfImport::attribute_accessor(primitive, "JOINTS_0"));
				auto weights = GltfImport::read_vec4(gltf, GltfImport::attribute_accessor(primitive, "WEIGHTS_0"));
				if (joints.size() != positions.size() || weights.size() != positions.size())
					throw ResourceLoadError("ResourceLoader: skinned vertex attribute counts differ");
				if (options.target_skeleton)
					remap_joint_indices(joints, target_mappings.at(skin_index));
				if (textured)
				{
					if (generated_tangents)
						mesh = std::make_unique<SkinnedMesh>(load_skinned_vertices(
							positions, normals, texcoords, *generated_tangents, joints, weights),
							std::move(generated_tangents->indices));
					else
						mesh = std::make_unique<SkinnedMesh>(load_skinned_vertices(
							positions, normals, texcoords, tangents, joints, weights),
							std::move(indices));
					renderable.pipeline_render_type = ERenderType::SKINNED;
				}
				else
				{
					const std::vector<glm::vec2> empty_texcoords(
						positions.size(), glm::vec2(0.0f));
					const std::vector<glm::vec4> empty_tangents(
						positions.size(), glm::vec4(0.0f));
					mesh = std::make_unique<SkinnedMesh>(load_skinned_vertices(
						positions, normals, empty_texcoords, empty_tangents, joints, weights),
						std::move(indices));
					renderable.pipeline_render_type = ERenderType::SKINNED_COLOR;
				}
			}
			else
			{
				if (textured)
				{
					if (generated_tangents)
						mesh = std::make_unique<TexMesh>(load_tex_vertices(
							positions, normals, texcoords, *generated_tangents),
							std::move(generated_tangents->indices));
					else
						mesh = std::make_unique<TexMesh>(load_tex_vertices(
							positions, normals, texcoords, tangents), std::move(indices));
					renderable.pipeline_render_type = ERenderType::STANDARD;
				}
				else
				{
					mesh = std::make_unique<ColorMesh>(
						load_color_vertices(positions, normals), std::move(indices));
					renderable.pipeline_render_type = ERenderType::COLOR;
				}
			}
			renderable.mesh_owner = meshes.add(std::move(mesh));
			const auto mesh_id = renderable.mesh_owner->get_id();
			decoded.mesh_provenance.emplace(mesh_id, ImportedResourceProvenance{
				.kind = EExternalResourceKind::Model,
				.source = std::string(provenance_source), .scene = scene_index, .node = loaded_mesh.source_node,
				.primitive = static_cast<int>(primitive_index),
				.material = GltfImport::index_or_none(primitive.materialIndex), .skin = skin_index });
			decoded.material_provenance.emplace(loaded_material.ids.front(), ImportedResourceProvenance{
				.kind = EExternalResourceKind::Model,
				.source = std::string(provenance_source), .scene = scene_index,
				.material = GltfImport::index_or_none(primitive.materialIndex) });
			for (const auto& [material_id, image_index] : loaded_material.image_sources)
			{
				const auto* texture = dynamic_cast<const TextureMaterial*>(
					&materials.get(material_id));
				if (!texture)
					throw ResourceLoadError("ResourceLoader: cached glTF texture has the wrong type");
				decoded.material_provenance.emplace(material_id, ImportedResourceProvenance{
					.kind = EExternalResourceKind::Texture,
					.source = std::string(provenance_source), .scene = scene_index,
					.image = image_index,
					.texture_semantic = static_cast<int>(texture->semantic) });
			}
			renderable.material_owners = std::move(material_owners);
			renderable.local_transform.set_mat4(instance.world_transform);
			loaded_mesh.renderables.push_back(std::move(renderable));
		}
		result.meshes.push_back(std::move(loaded_mesh));
	}
	if (result.meshes.empty())
		add_warning(result, options, "ResourceLoader: selected scene contains no mesh nodes");
	return decoded;
	}
	catch (const std::out_of_range& error)
	{
		throw ResourceLoadError(fmt::format(
			"ResourceLoader: resource contains an invalid index: {}", error.what()));
	}
	catch (const AssetProcessingError& error)
	{
		throw ResourceLoadError(fmt::format("ResourceLoader: {}", error.what()));
	}
}

ResourceLoader::LoadedModel ResourceLoader::load_model_document(
	ECS& ecs,
	const ResourceDocument& document,
	const std::string_view provenance_source,
	const LoadOptions& options)
{
	const std::vector<Bone>* target_bones = nullptr;
	if (options.target_skeleton)
		target_bones = &ecs.get_skeletal_component(*options.target_skeleton).get_bones();
	auto decoded = decode_model(
		document, provenance_source, options,
		ecs.get_mesh_system(), ecs.get_material_system(), target_bones);
	const int scene_index = options.scene_index.value_or(static_cast<int>(
		document.gltf ? document.gltf->asset.defaultScene.value_or(0) : 0));
	for (auto& mesh : decoded.model.meshes)
	{
		if (mesh.source_skin < 0)
			continue;
		if (options.target_skeleton)
			mesh.skeleton_id = *options.target_skeleton;
		else
		{
			mesh.skeleton_id = ecs.add_skeleton(decoded.skins.at(mesh.source_skin));
			ResourceProvenance::register_skeleton(*mesh.skeleton_id, {
				.kind = EExternalResourceKind::Model,
				.source = std::string(provenance_source), .scene = scene_index,
				.node = mesh.source_node, .skin = mesh.source_skin });
		}
	}
	for (auto& [id, provenance] : decoded.mesh_provenance)
		ResourceProvenance::register_mesh(id, std::move(provenance));
	for (auto& [id, provenance] : decoded.material_provenance)
		ResourceProvenance::register_material(id, std::move(provenance));
	return std::move(decoded.model);
}

ResourceLoader::LoadedAnimations ResourceLoader::load_animations_document(
	ECS& ecs,
	const ResourceDocument& document,
	const std::string_view provenance_source,
	const SkeletonID target_skeleton)
{
	try
	{
		if (!document.gltf)
			throw ResourceLoadError("ResourceLoader: document has no decoded model");
		const auto& model = document.gltf->asset;
		if (model.animations.empty())
			throw ResourceLoadError("ResourceLoader: animation file contains no animations");
		if (model.skins.empty())
			throw ResourceLoadError("ResourceLoader: animation file contains no skins");

		const auto& target_bones = ecs.get_skeletal_component(target_skeleton).get_bones();
		const auto target_by_name = require_named_target_bones(target_bones);
		const auto node_parents = get_parent_nodes(model);

		std::vector<std::pair<int, std::vector<size_t>>> compatible_skins;
		for (size_t skin_index = 0; skin_index < model.skins.size(); ++skin_index)
		{
			if (auto mapping = exact_joint_mapping(
				model, model.skins[skin_index], target_bones, target_by_name, node_parents))
			{
				compatible_skins.emplace_back(static_cast<int>(skin_index), std::move(*mapping));
			}
		}
		if (compatible_skins.empty())
			throw ResourceLoadError("ResourceLoader: animation file has no skin compatible with the target skeleton");
		if (compatible_skins.size() > 1)
			throw ResourceLoadError("ResourceLoader: animation file has multiple skins compatible with the target skeleton");

		auto imported = import_animations(
			*document.gltf, target_bones, compatible_skins.front().first, compatible_skins.front().second);
		if (imported.empty())
			throw ResourceLoadError("ResourceLoader: animation file contains no clips for the compatible skin");
		LoadedAnimations result;
		result.animations.reserve(imported.size());
		const auto signature = make_skeletal_rig_signature(target_bones);
		for (auto& animation : imported)
		{
			const auto animation_id = ecs.add_skeletal_animation(
				animation.name,
				std::move(animation.bone_animations),
				signature,
				std::string(provenance_source));
			ResourceProvenance::register_animation(animation_id, {
				.source = std::string(provenance_source), .skin = compatible_skins.front().first,
				.animation = animation.source_index });
			result.animations.push_back(animation_id);
		}
		return result;
	}
	catch (const std::out_of_range& error)
	{
		throw ResourceLoadError(fmt::format(
			"ResourceLoader: resource contains an invalid index: {}", error.what()));
	}
}

std::vector<Bone> ResourceLoader::decode_skeleton(const ResourceDocument& document, const int skin_index)
{
	if (!document.gltf)
		throw ResourceLoadError("ResourceLoader: document has no decoded model");
	try
	{
		return load_bones(*document.gltf, static_cast<size_t>(skin_index));
	}
	catch (const std::out_of_range& error)
	{
		throw ResourceLoadError(fmt::format("ResourceLoader: resource contains an invalid index: {}", error.what()));
	}
}

SkeletalAnimation ResourceLoader::decode_animation(
	const ResourceDocument& document,
	const int animation_index,
	const int skin_index)
{
	if (!document.gltf)
		throw ResourceLoadError("ResourceLoader: document has no decoded model");
	const auto& model = document.gltf->asset;
	if (animation_index < 0 || animation_index >= static_cast<int>(model.animations.size()))
		throw ResourceLoadError("ResourceLoader: animation index is out of range");
	auto bones = decode_skeleton(document, skin_index);
	if (skin_index < 0 || skin_index >= static_cast<int>(model.skins.size()))
		throw ResourceLoadError("ResourceLoader: skin index is out of range");
	std::vector<size_t> identity(model.skins[skin_index].joints.size());
	std::iota(identity.begin(), identity.end(), 0);
	auto imported = import_animations(*document.gltf, bones, skin_index, identity, animation_index);
	const auto animation = std::find_if(imported.begin(), imported.end(), [animation_index](const auto& candidate)
		{ return candidate.source_index == animation_index; });
	if (animation == imported.end())
		throw ResourceLoadError("ResourceLoader: animation has no clips for the selected skin");
	return {
		.bone_animations = animation->bone_animations,
		.name = animation->name,
		.rig_signature = make_skeletal_rig_signature(bones),
	};
}

std::vector<MaterialHandle> ResourceLoader::decode_material(
	const ResourceDocument& document,
	const int material_index,
	MaterialSystem& materials,
	ResourceLoader* material_cache)
{
	if (!document.gltf)
		throw ResourceLoadError("ResourceLoader: document has no decoded model");
	if (material_index < 0 || material_index >= static_cast<int>(document.gltf->asset.materials.size()))
		throw ResourceLoadError("ResourceLoader: material index is out of range");
	ResourceLoader local_cache;
	auto& scratch = material_cache ? *material_cache : local_cache;
	std::vector<MaterialHandle> owners;
	(void)scratch.load_material(materials, static_cast<size_t>(material_index), *document.gltf, owners);
	return owners;
}

MaterialHandle ResourceLoader::decode_image(
	const ResourceDocument& document,
	const int image_index,
	MaterialSystem& materials,
	const ETextureSemantic semantic,
	const std::string_view source,
	ResourceLoader* material_cache)
{
	if (!document.gltf)
		throw ResourceLoadError("ResourceLoader: document has no decoded model");
	if (image_index < 0 || image_index >= static_cast<int>(document.gltf->asset.images.size()))
		throw ResourceLoadError("ResourceLoader: image index is out of range");
	if (semantic == ETextureSemantic::COUNT)
		throw ResourceLoadError("ResourceLoader: invalid texture semantic");
	const uint64_t key = static_cast<uint64_t>(image_index) * static_cast<uint64_t>(ETextureSemantic::COUNT)
		+ static_cast<uint64_t>(semantic);
	if (material_cache && material_cache->gltf_image_to_material.contains(key))
		return materials.acquire(material_cache->gltf_image_to_material.at(key));
	auto texture = make_gltf_image_texture(*document.gltf, static_cast<size_t>(image_index), semantic, source);
	auto owner = materials.add(std::make_unique<TextureMaterial>(std::move(texture)));
	if (material_cache)
	{
		material_cache->gltf_image_to_material.emplace(key, owner->get_id());
		material_cache->cached_material_owners.push_back(owner);
	}
	return owner;
}
