#pragma once

// glTF import helpers shared by the resource loader's translation units.
#include "resource_loader.hpp"
#include "gltf_document.hpp"
#include "renderable/mesh.hpp"
#include "asset_processing/tangents.hpp"
#include "renderable/material.hpp"
#include "entity_component_system/skeletal.hpp"

#include <fmt/core.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace GltfImport
{
// glTF is right-handed with -X pointing right; Krisp is left-handed with +X
// pointing right. Reflect X once at the import boundary and keep engine data
// entirely in Krisp's basis thereafter.
inline glm::vec3 to_krisp_basis(glm::vec3 value)
{
	value.x = -value.x;
	return value;
}

inline glm::vec4 tangent_to_krisp_basis(glm::vec4 value)
{
	value.x = -value.x;
	value.w = -value.w;
	return value;
}

inline glm::vec4 quaternion_to_krisp_basis(glm::vec4 value)
{
	value.y = -value.y;
	value.z = -value.z;
	return value;
}

inline glm::mat4 to_krisp_basis(const glm::mat4& value)
{
	glm::mat4 basis(1.0f);
	basis[0][0] = -1.0f;
	return basis * value * basis;
}

inline void reverse_triangle_winding(std::vector<uint32_t>& indices)
{
	for (size_t triangle = 0; triangle + 2 < indices.size(); triangle += 3)
		std::swap(indices[triangle + 1], indices[triangle + 2]);
}

// Validates an accessor's element type and byte range before it is read.
inline const fastgltf::Accessor& checked_accessor(
	const GltfDocument& document,
	const size_t index,
	const fastgltf::AccessorType type,
	const char* type_error)
{
	const auto& accessor = document.asset.accessors.at(index);
	if (accessor.type != type)
		throw ResourceLoadError(type_error);
	if (!accessor.bufferViewIndex && !accessor.sparse)
		throw ResourceLoadError("ResourceLoader: accessor has neither a buffer view nor sparse data");
	if (accessor.bufferViewIndex)
	{
		const auto& stride = document.asset.bufferViews.at(*accessor.bufferViewIndex).byteStride;
		if (stride && (*stride < fastgltf::getElementByteSize(accessor.type, accessor.componentType)
			|| *stride % fastgltf::getComponentByteSize(accessor.componentType) != 0))
			throw ResourceLoadError("ResourceLoader: accessor has an invalid byte stride");
	}
	if (const auto error = fastgltf::validateAccessorBounds(document.asset, accessor); error != fastgltf::Error::None)
		throw ResourceLoadError(fmt::format(
			"ResourceLoader: accessor data is outside its buffer view: {}", error_message(error)));
	return accessor;
}

// Reads every element, converting components (honouring accessor.normalized) to T.
template <typename T>
std::vector<T> read_accessor(const GltfDocument& document, const fastgltf::Accessor& accessor)
{
	std::vector<T> values(accessor.count);
	fastgltf::copyFromAccessor<T>(document.asset, accessor, values.data(), BufferDataAdapter{ document });
	return values;
}

inline bool has_attribute(const fastgltf::Primitive& primitive, const std::string_view semantic)
{
	return primitive.findAttribute(semantic) != primitive.attributes.end();
}

// Accessor index of a required primitive attribute.
inline size_t attribute_accessor(const fastgltf::Primitive& primitive, const std::string_view semantic)
{
	const auto it = primitive.findAttribute(semantic);
	if (it == primitive.attributes.end())
		throw ResourceLoadError(fmt::format("ResourceLoader: primitive is missing {}", semantic));
	return it->accessorIndex;
}

inline std::vector<glm::vec2> read_vec2(const GltfDocument& document, const size_t index)
{
	return read_accessor<glm::vec2>(document, checked_accessor(
		document, index, fastgltf::AccessorType::Vec2, "ResourceLoader: expected a vec2 accessor"));
}

inline std::vector<glm::vec3> read_vec3(const GltfDocument& document, const size_t index)
{
	return read_accessor<glm::vec3>(document, checked_accessor(
		document, index, fastgltf::AccessorType::Vec3, "ResourceLoader: expected a vec3 accessor"));
}

inline std::vector<glm::vec4> read_vec4(const GltfDocument& document, const size_t index)
{
	return read_accessor<glm::vec4>(document, checked_accessor(
		document, index, fastgltf::AccessorType::Vec4, "ResourceLoader: expected a vec4 accessor"));
}

// JOINTS_0 holds integer joint indices; they are stored as floats in the vertex format.
inline std::vector<glm::vec4> read_joints(const GltfDocument& document, const size_t index)
{
	const auto& accessor = checked_accessor(
		document, index, fastgltf::AccessorType::Vec4, "ResourceLoader: expected a vec4 accessor");
	if (accessor.normalized)
		throw ResourceLoadError("ResourceLoader: JOINTS_0 must not be normalized");
	const auto joints = read_accessor<glm::u32vec4>(document, accessor);
	return { joints.begin(), joints.end() };
}

inline std::vector<uint32_t> read_indices(
	const GltfDocument& document,
	const fastgltf::Primitive& primitive,
	const size_t vertex_count)
{
	if (!primitive.indicesAccessor)
	{
		std::vector<uint32_t> indices(vertex_count);
		std::iota(indices.begin(), indices.end(), 0u);
		return indices;
	}
	return read_accessor<uint32_t>(document, checked_accessor(
		document, *primitive.indicesAccessor, fastgltf::AccessorType::Scalar,
		"ResourceLoader: index accessor must be scalar"));
}

inline std::vector<uint32_t> triangles_from(
	const fastgltf::Primitive& primitive,
	std::vector<uint32_t> indices,
	const bool allow_non_triangles)
{
	if (primitive.type == fastgltf::PrimitiveType::Triangles)
		return indices;
	if (!allow_non_triangles)
		throw ResourceLoadError("ResourceLoader: only triangle primitives are enabled");

	std::vector<uint32_t> triangles;
	if (primitive.type == fastgltf::PrimitiveType::TriangleStrip)
	{
		for (size_t i = 2; i < indices.size(); ++i)
		{
			if (i % 2 == 0) triangles.insert(triangles.end(), { indices[i - 2], indices[i - 1], indices[i] });
			else triangles.insert(triangles.end(), { indices[i - 1], indices[i - 2], indices[i] });
		}
		return triangles;
	}
	if (primitive.type == fastgltf::PrimitiveType::TriangleFan)
	{
		for (size_t i = 2; i < indices.size(); ++i)
			triangles.insert(triangles.end(), { indices[0], indices[i - 1], indices[i] });
		return triangles;
	}
	throw ResourceLoadError("ResourceLoader: primitive mode is not supported");
}
}

inline ColorVertices load_color_vertices(
	const std::vector<glm::vec3>& positions,
	const std::vector<glm::vec3>& normals)
{
	ColorVertices vertices(positions.size());
	for (size_t i = 0; i < vertices.size(); ++i)
	{
		vertices[i].pos = positions[i];
		vertices[i].normal = normals[i];
	}
	return vertices;
}

inline TexVertices load_tex_vertices(
	const std::vector<glm::vec3>& positions,
	const std::vector<glm::vec3>& normals,
	const std::vector<glm::vec2>& texcoords,
	const std::vector<glm::vec4>& tangents)
{
	TexVertices vertices(positions.size());
	for (size_t i = 0; i < vertices.size(); ++i)
	{
		vertices[i].pos = positions[i];
		vertices[i].normal = normals[i];
		vertices[i].texCoord = texcoords[i];
		vertices[i].tangent = tangents[i];
	}
	return vertices;
}

inline SkinnedVertices load_skinned_vertices(
	const std::vector<glm::vec3>& positions,
	const std::vector<glm::vec3>& normals,
	const std::vector<glm::vec2>& texcoords,
	const std::vector<glm::vec4>& tangents,
	const std::vector<glm::vec4>& joints,
	const std::vector<glm::vec4>& weights)
{
	SkinnedVertices vertices(positions.size());
	for (size_t i = 0; i < vertices.size(); ++i)
	{
		vertices[i].pos = positions[i];
		vertices[i].normal = normals[i];
		vertices[i].texCoord = texcoords[i];
		vertices[i].tangent = tangents[i];
		vertices[i].bone_ids = joints[i];
		vertices[i].bone_weights = weights[i];
	}
	return vertices;
}

inline TexVertices load_tex_vertices(
	const std::vector<glm::vec3>& positions,
	const std::vector<glm::vec3>& normals,
	const std::vector<glm::vec2>& texcoords,
	const AssetProcessing::TangentRemap& remap)
{
	TexVertices vertices(remap.source_vertices.size());
	for (size_t i = 0; i < vertices.size(); ++i)
	{
		const auto source = remap.source_vertices[i];
		vertices[i].pos = positions[source];
		vertices[i].normal = normals[source];
		vertices[i].texCoord = texcoords[source];
		vertices[i].tangent = remap.tangents[i];
	}
	return vertices;
}

inline SkinnedVertices load_skinned_vertices(
	const std::vector<glm::vec3>& positions,
	const std::vector<glm::vec3>& normals,
	const std::vector<glm::vec2>& texcoords,
	const AssetProcessing::TangentRemap& remap,
	const std::vector<glm::vec4>& joints,
	const std::vector<glm::vec4>& weights)
{
	SkinnedVertices vertices(remap.source_vertices.size());
	for (size_t i = 0; i < vertices.size(); ++i)
	{
		const auto source = remap.source_vertices[i];
		vertices[i].pos = positions[source];
		vertices[i].normal = normals[source];
		vertices[i].texCoord = texcoords[source];
		vertices[i].tangent = remap.tangents[i];
		vertices[i].bone_ids = joints[source];
		vertices[i].bone_weights = weights[source];
	}
	return vertices;
}

struct ImportedAnimation
{
	std::string name;
	std::vector<BoneAnimation> bone_animations;
	int source_index = -1;
};

std::vector<ImportedAnimation> import_animations(
	const GltfDocument& document,
	const std::vector<Bone>& initial_bones,
	int skin_index,
	const std::vector<size_t>& source_joint_to_target,
	int selected_animation = -1);

void validate_gltf_materials(
	const GltfDocument& document,
	const std::unordered_set<size_t>& used_materials,
	std::vector<ResourceLoader::ImportWarning>& warnings,
	bool strict);

TextureMaterial make_gltf_image_texture(
	const GltfDocument& document,
	size_t image_index,
	ETextureSemantic semantic,
	std::string_view source);
