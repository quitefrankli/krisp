#include "tangents.hpp"
#include "asset_processing_error.hpp"

#include <MikkTSpace/mikktspace.h>
#include <glm/gtx/hash.hpp>

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace AssetProcessing
{
namespace
{
bool is_finite(const glm::vec3& value)
{
	return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
}

bool is_valid_normal(const glm::vec3& normal)
{
	return is_finite(normal) && glm::length(normal) >= 0.00001f;
}

void require_indices_in_range(const std::span<const uint32_t> indices, const size_t vertex_count)
{
	if (std::any_of(indices.begin(), indices.end(), [vertex_count](const uint32_t index)
		{ return index >= vertex_count; }))
		throw AssetProcessingError("vertex index is out of range");
}

struct TangentGenerationInput
{
	std::span<const glm::vec3> positions;
	std::span<const glm::vec3> normals;
	std::span<const glm::vec2> texcoords;
	std::span<const uint32_t> indices;
	std::vector<glm::vec4> corner_tangents;
};

TangentGenerationInput& tangent_input(const SMikkTSpaceContext* context)
{
	return *static_cast<TangentGenerationInput*>(context->m_pUserData);
}

uint32_t tangent_source_index(const TangentGenerationInput& input, const int face, const int vertex)
{
	return input.indices[static_cast<size_t>(face) * 3 + vertex];
}

int tangent_face_count(const SMikkTSpaceContext* context)
{
	return static_cast<int>(tangent_input(context).indices.size() / 3);
}

int tangent_vertices_per_face(const SMikkTSpaceContext*, const int)
{
	return 3;
}

void tangent_position(const SMikkTSpaceContext* context, float out[], const int face, const int vertex)
{
	const auto& input = tangent_input(context);
	const auto& value = input.positions[tangent_source_index(input, face, vertex)];
	out[0] = value.x;
	out[1] = value.y;
	out[2] = value.z;
}

void tangent_normal(const SMikkTSpaceContext* context, float out[], const int face, const int vertex)
{
	const auto& input = tangent_input(context);
	const auto& value = input.normals[tangent_source_index(input, face, vertex)];
	out[0] = value.x;
	out[1] = value.y;
	out[2] = value.z;
}

void tangent_texcoord(const SMikkTSpaceContext* context, float out[], const int face, const int vertex)
{
	const auto& input = tangent_input(context);
	const auto& value = input.texcoords[tangent_source_index(input, face, vertex)];
	out[0] = value.x;
	out[1] = value.y;
}

void set_tangent(
	const SMikkTSpaceContext* context,
	const float tangent[],
	const float sign,
	const int face,
	const int vertex)
{
	tangent_input(context).corner_tangents[static_cast<size_t>(face) * 3 + vertex] =
		glm::vec4(tangent[0], tangent[1], tangent[2], sign);
}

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
}

std::vector<glm::vec3> generate_normals(
	const std::span<const glm::vec3> positions,
	const std::span<const uint32_t> indices)
{
	require_indices_in_range(indices, positions.size());
	std::vector<glm::vec3> normals(positions.size(), glm::vec3(0.0f));
	for (size_t i = 0; i + 2 < indices.size(); i += 3)
	{
		const glm::vec3 cross = glm::cross(
			positions[indices[i + 1]] - positions[indices[i]],
			positions[indices[i + 2]] - positions[indices[i]]);
		normals[indices[i]] += cross;
		normals[indices[i + 1]] += cross;
		normals[indices[i + 2]] += cross;
	}
	for (auto& normal : normals)
		normal = glm::length(normal) > 0.0f ? glm::normalize(normal) : glm::vec3(0.0f, 1.0f, 0.0f);
	return normals;
}

size_t repair_normals(
	const std::span<const glm::vec3> positions,
	const std::span<const uint32_t> indices,
	const std::span<glm::vec3> normals)
{
	if (positions.size() != normals.size())
		throw AssetProcessingError("POSITION and NORMAL counts differ");
	require_indices_in_range(indices, positions.size());
	if (std::all_of(normals.begin(), normals.end(), is_valid_normal))
		return 0;

	struct Incident
	{
		glm::vec3 weighted_sum{ 0.0f };
		float total_area = 0.0f;
		glm::vec3 first_face{ 0.0f };
	};
	std::vector<Incident> incident(normals.size());
	for (size_t i = 0; i + 2 < indices.size(); i += 3)
	{
		const glm::vec3 cross = glm::cross(
			positions[indices[i + 1]] - positions[indices[i]],
			positions[indices[i + 2]] - positions[indices[i]]);
		const float area = glm::length(cross);
		if (!(area > 0.0f))
			continue;
		for (size_t corner = 0; corner < 3; ++corner)
		{
			auto& vertex = incident[indices[i + corner]];
			if (vertex.total_area == 0.0f)
				vertex.first_face = cross;
			vertex.weighted_sum += cross;
			vertex.total_area += area;
		}
	}

	size_t repaired = 0;
	for (size_t vertex = 0; vertex < normals.size(); ++vertex)
	{
		if (is_valid_normal(normals[vertex]))
			continue;
		const auto& faces = incident[vertex];
		// Opposite faces leave only rounding noise; treat a sum that small as cancelled.
		if (glm::length(faces.weighted_sum) > 0.001f * faces.total_area)
			normals[vertex] = glm::normalize(faces.weighted_sum);
		else if (faces.total_area > 0.0f)
			normals[vertex] = glm::normalize(faces.first_face);
		else
			normals[vertex] = glm::vec3(0.0f, 1.0f, 0.0f);
		++repaired;
	}
	return repaired;
}

bool is_valid_tangent(const glm::vec4& tangent, const glm::vec3& normal)
{
	const auto xyz = glm::vec3(tangent);
	return is_finite(xyz) && std::isfinite(tangent.w)
		&& std::abs(glm::length(xyz) - 1.0f) <= 0.001f
		&& glm::length(glm::cross(xyz, normal)) >= 0.00001f
		&& std::abs(std::abs(tangent.w) - 1.0f) <= 0.001f;
}

glm::vec4 repair_tangent(const glm::vec4& tangent, const glm::vec3& normal)
{
	if (!is_valid_normal(normal))
		throw AssetProcessingError("cannot orient a tangent against an invalid normal");
	const auto unit_normal = glm::normalize(normal);
	// A tangent can be (nearly) parallel to its normal, e.g. MikkTSpace output
	// for quantized normals; keep only the component orthogonal to it.
	auto xyz = glm::vec3(tangent);
	xyz -= unit_normal * glm::dot(unit_normal, xyz);
	if (!is_finite(xyz) || glm::length(xyz) < 0.0001f)
	{
		const auto fallback_axis = std::abs(unit_normal.x) < 0.9f
			? glm::vec3(1.0f, 0.0f, 0.0f)
			: glm::vec3(0.0f, 1.0f, 0.0f);
		xyz = glm::cross(fallback_axis, unit_normal);
	}
	return glm::vec4(glm::normalize(xyz), tangent.w < 0.0f ? -1.0f : 1.0f);
}

TangentRemap generate_tangents(
	const std::span<const glm::vec3> positions,
	const std::span<const glm::vec3> normals,
	const std::span<const glm::vec2> texcoords,
	const std::span<const uint32_t> indices)
{
	if (indices.empty() || indices.size() % 3 != 0)
		throw AssetProcessingError("tangent generation requires triangle indices");
	if (positions.size() != normals.size() || positions.size() != texcoords.size())
		throw AssetProcessingError("tangent-generation attribute counts differ");
	require_indices_in_range(indices, positions.size());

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
		throw AssetProcessingError("MikkTSpace tangent generation failed");

	TangentRemap result;
	result.indices.reserve(indices.size());
	std::unordered_map<TangentVertexKey, uint32_t, TangentVertexKeyHash> remap;
	for (size_t corner = 0; corner < indices.size(); ++corner)
	{
		const TangentVertexKey key{ indices[corner],
			repair_tangent(input.corner_tangents[corner], normals[indices[corner]]) };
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
