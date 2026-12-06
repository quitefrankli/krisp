#pragma once

// Normal and tangent generation shared by the runtime loader and the offline
// asset optimizer. All functions are basis-agnostic: callers pass glTF-space
// data so offline and runtime results are identical.

#include <glm/glm.hpp>

#include <cstdint>
#include <span>
#include <vector>

namespace AssetProcessing
{
// Area-weighted smooth normals; vertices with no area get +Y.
std::vector<glm::vec3> generate_normals(
	std::span<const glm::vec3> positions,
	std::span<const uint32_t> indices);

// Replaces each non-finite or zero-length normal with the area-weighted normal
// of its triangles. Where those cancel out (e.g. back-to-back duplicates), it
// uses its first triangle with area, and +Y when it has none. Returns how many
// normals were replaced.
size_t repair_normals(
	std::span<const glm::vec3> positions,
	std::span<const uint32_t> indices,
	std::span<glm::vec3> normals);

// True when xyz is finite, unit length, not parallel to the normal, and w is +-1.
bool is_valid_tangent(const glm::vec4& tangent, const glm::vec3& normal);

// Orthogonalises a tangent against its normal, falling back to a perpendicular
// axis when it is degenerate, and snaps w to +-1 (keeping its sign). Throws
// AssetProcessingError when the normal is not finite or has no length.
glm::vec4 repair_tangent(const glm::vec4& tangent, const glm::vec3& normal);

// Result of MikkTSpace generation: each output vertex copies the attributes of
// source_vertices[i] and uses tangents[i]; indices address the output vertices.
// Every tangent is passed through repair_tangent.
struct TangentRemap
{
	std::vector<uint32_t> source_vertices;
	std::vector<glm::vec4> tangents;
	std::vector<uint32_t> indices;
};

TangentRemap generate_tangents(
	std::span<const glm::vec3> positions,
	std::span<const glm::vec3> normals,
	std::span<const glm::vec2> texcoords,
	std::span<const uint32_t> indices);
}
