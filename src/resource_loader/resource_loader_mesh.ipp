#include "resource_loader.hpp"
#include "gltf_document.hpp"
#include "renderable/mesh.hpp"

#include <fmt/core.h>
#include <MikkTSpace/mikktspace.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <string_view>
#include <unordered_map>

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

inline std::vector<glm::vec3> generate_normals(
	const std::vector<glm::vec3>& positions,
	const std::vector<uint32_t>& indices)
{
	std::vector<glm::vec3> normals(positions.size(), glm::vec3(0.0f));
	for (size_t i = 0; i + 2 < indices.size(); i += 3)
	{
		const glm::vec3 cross = glm::cross(
			positions.at(indices[i + 1]) - positions.at(indices[i]),
			positions.at(indices[i + 2]) - positions.at(indices[i]));
		normals.at(indices[i]) += cross;
		normals.at(indices[i + 1]) += cross;
		normals.at(indices[i + 2]) += cross;
	}
	for (auto& normal : normals)
		normal = glm::length(normal) > 0.0f ? glm::normalize(normal) : Maths::up_vec;
	return normals;
}

struct TangentGenerationInput
{
	const std::vector<glm::vec3>& positions;
	const std::vector<glm::vec3>& normals;
	const std::vector<glm::vec2>& texcoords;
	const std::vector<uint32_t>& indices;
	std::vector<glm::vec4> corner_tangents;
};

inline uint32_t tangent_source_index(const TangentGenerationInput& input, const int face, const int vertex)
{
	return input.indices.at(static_cast<size_t>(face) * 3 + vertex);
}

inline TangentGenerationInput& tangent_input(const SMikkTSpaceContext* context)
{
	return *static_cast<TangentGenerationInput*>(context->m_pUserData);
}

inline int tangent_face_count(const SMikkTSpaceContext* context)
{
	return static_cast<int>(tangent_input(context).indices.size() / 3);
}

inline int tangent_vertices_per_face(const SMikkTSpaceContext*, const int)
{
	return 3;
}

inline void tangent_position(const SMikkTSpaceContext* context, float out[], const int face, const int vertex)
{
	const auto& input = tangent_input(context);
	const auto& value = input.positions.at(tangent_source_index(input, face, vertex));
	out[0] = value.x;
	out[1] = value.y;
	out[2] = value.z;
}

inline void tangent_normal(const SMikkTSpaceContext* context, float out[], const int face, const int vertex)
{
	const auto& input = tangent_input(context);
	const auto& value = input.normals.at(tangent_source_index(input, face, vertex));
	out[0] = value.x;
	out[1] = value.y;
	out[2] = value.z;
}

inline void tangent_texcoord(const SMikkTSpaceContext* context, float out[], const int face, const int vertex)
{
	const auto& input = tangent_input(context);
	const auto& value = input.texcoords.at(tangent_source_index(input, face, vertex));
	out[0] = value.x;
	out[1] = value.y;
}

inline void set_tangent(
	const SMikkTSpaceContext* context,
	const float tangent[],
	const float sign,
	const int face,
	const int vertex)
{
	auto& input = tangent_input(context);
	input.corner_tangents.at(static_cast<size_t>(face) * 3 + vertex) =
		glm::vec4(tangent[0], tangent[1], tangent[2], sign);
}

struct TangentRemap
{
	std::vector<uint32_t> source_vertices;
	std::vector<glm::vec4> tangents;
	std::vector<uint32_t> indices;
};

struct TangentVertexKey
{
	uint32_t source_vertex;
	glm::vec4 tangent;
	bool operator==(const TangentVertexKey&) const = default;
};

struct TangentVertexKeyHash
{
	size_t operator()(const TangentVertexKey& key) const
	{
		return std::hash<uint32_t>()(key.source_vertex) ^ std::hash<glm::vec4>()(key.tangent);
	}
};

inline TangentRemap generate_tangents(
	const std::vector<glm::vec3>& positions,
	const std::vector<glm::vec3>& normals,
	const std::vector<glm::vec2>& texcoords,
	const std::vector<uint32_t>& indices)
{
	if (indices.empty() || indices.size() % 3 != 0)
		throw ResourceLoadError("ResourceLoader: tangent generation requires triangle indices");
	if (positions.size() != normals.size() || positions.size() != texcoords.size())
		throw ResourceLoadError("ResourceLoader: tangent-generation attribute counts differ");

	TangentGenerationInput input{ positions, normals, texcoords, indices,
		std::vector<glm::vec4>(indices.size(), glm::vec4(0.0f)) };
	SMikkTSpaceInterface interface{};
	interface.m_getNumFaces = tangent_face_count;
	interface.m_getNumVerticesOfFace = tangent_vertices_per_face;
	interface.m_getPosition = tangent_position;
	interface.m_getNormal = tangent_normal;
	interface.m_getTexCoord = tangent_texcoord;
	interface.m_setTSpaceBasic = set_tangent;
	SMikkTSpaceContext context{ &interface, &input };
	if (!genTangSpaceDefault(&context))
		throw ResourceLoadError("ResourceLoader: MikkTSpace tangent generation failed");

	TangentRemap result;
	result.indices.reserve(indices.size());
	std::unordered_map<TangentVertexKey, uint32_t, TangentVertexKeyHash> remap;
	for (size_t corner = 0; corner < indices.size(); ++corner)
	{
		auto tangent = input.corner_tangents[corner];
		const auto normal = normals.at(indices[corner]);
		if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z) ||
			glm::length(normal) < 0.00001f)
			throw ResourceLoadError("ResourceLoader: cannot generate a tangent from an invalid normal");
		const auto normalized_normal = glm::normalize(normal);
		// MikkTSpace can return a tangent (nearly) parallel to the vertex normal,
		// e.g. for quantized normals; keep only the component orthogonal to it.
		auto tangent_xyz = glm::vec3(tangent);
		tangent_xyz -= normalized_normal * glm::dot(normalized_normal, tangent_xyz);
		if (!std::isfinite(tangent_xyz.x) || !std::isfinite(tangent_xyz.y) || !std::isfinite(tangent_xyz.z) ||
			glm::length(tangent_xyz) < 0.0001f)
		{
			const auto fallback_axis = std::abs(normalized_normal.x) < 0.9f
				? glm::vec3(1.0f, 0.0f, 0.0f)
				: glm::vec3(0.0f, 1.0f, 0.0f);
			tangent_xyz = glm::cross(fallback_axis, normalized_normal);
		}
		tangent = glm::vec4(glm::normalize(tangent_xyz), tangent.w < 0.0f ? -1.0f : 1.0f);
		const TangentVertexKey key{ indices[corner], tangent };
		auto [it, inserted] = remap.emplace(key, static_cast<uint32_t>(result.source_vertices.size()));
		if (inserted)
		{
			result.source_vertices.push_back(key.source_vertex);
			result.tangents.push_back(key.tangent);
		}
		result.indices.push_back(it->second);
	}
	return result;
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
	const GltfImport::TangentRemap& remap)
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
	const GltfImport::TangentRemap& remap,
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
