// Bakes valid tangents into normal-mapped primitives: repairs invalid authored
// normals, keeps valid authored tangents, repairs invalid ones in place, and
// generates missing ones with the engine's MikkTSpace path (splitting vertices
// and remapping every attribute).

#include "../optimizer_error.hpp"
#include "../pipeline.hpp"

#include "asset_processing/asset_processing_error.hpp"
#include "asset_processing/tangents.hpp"

#include <fmt/core.h>

#include <algorithm>

namespace AssetOptimizer
{
namespace
{
std::optional<size_t> attribute(const fastgltf::Primitive& primitive, const std::string_view name)
{
	const auto found = primitive.findAttribute(name);
	if (found == primitive.attributes.end())
		return std::nullopt;
	return found->accessorIndex;
}

void set_attribute(fastgltf::Primitive& primitive, const std::string_view name, const size_t accessor)
{
	const auto found = primitive.findAttribute(name);
	if (found != primitive.attributes.end())
		found->accessorIndex = accessor;
	else
		primitive.attributes.push_back({ std::string(name), accessor });
}

bool normal_mapped(const fastgltf::Asset& asset, const fastgltf::Primitive& primitive)
{
	return primitive.materialIndex && asset.materials.at(*primitive.materialIndex).normalTexture.has_value();
}

class TangentPass final : public Pass
{
public:
	std::string_view name() const override { return "tangents"; }

	bool applies_to(const AssetKind kind) const override { return kind == AssetKind::Gltf; }

	void run(Asset& asset, Report& report) const override
	{
		auto& gltf = std::get<GltfAsset>(asset);
		auto& meshes = gltf.asset().meshes;
		for (size_t mesh = 0; mesh < meshes.size(); ++mesh)
			for (size_t primitive = 0; primitive < meshes[mesh].primitives.size(); ++primitive)
			{
				const auto label = fmt::format("mesh {} ('{}') primitive {}", mesh, meshes[mesh].name, primitive);
				try
				{
					process(gltf, mesh, primitive, label, report);
				}
				catch (const AssetProcessingError& error)
				{
					throw OptimizerError(fmt::format("{}: {}", label, error.what()));
				}
				catch (const OptimizerError& error)
				{
					throw OptimizerError(fmt::format("{}: {}", label, error.what()));
				}
			}
	}

private:
	static void process(GltfAsset& gltf, const size_t mesh, const size_t primitive_index,
		const std::string_view label, Report& report)
	{
		auto& primitive = gltf.asset().meshes[mesh].primitives[primitive_index];
		const auto tangent_accessor = attribute(primitive, "TANGENT");
		const bool needs_generation = !tangent_accessor && normal_mapped(gltf.asset(), primitive);
		if (!tangent_accessor && !needs_generation)
			return;

		const auto position_accessor = attribute(primitive, "POSITION");
		if (!position_accessor)
			throw OptimizerError("primitive is missing POSITION");
		const auto positions = gltf.read_accessor<glm::vec3>(*position_accessor);
		PrimitiveReport entry{
			.mesh = mesh,
			.primitive = primitive_index,
			.mesh_name = std::string(gltf.asset().meshes[mesh].name),
			.vertices_before = positions.size(),
			.vertices_after = positions.size(),
		};

		if (primitive.type != fastgltf::PrimitiveType::Triangles)
			throw OptimizerError("tangent processing requires a triangle-list primitive");
		const auto indices = gltf.read_indices(primitive, positions.size());

		std::vector<glm::vec3> normals;
		if (const auto normal_accessor = attribute(primitive, "NORMAL"))
			normals = gltf.read_accessor<glm::vec3>(*normal_accessor);
		else
		{
			normals = AssetProcessing::generate_normals(positions, indices);
			set_attribute(primitive, "NORMAL", gltf.add_accessor(std::span<const glm::vec3>(normals), fastgltf::BufferTarget::ArrayBuffer));
			entry.generated_normals = true;
		}
		if (normals.size() != positions.size())
			throw OptimizerError("POSITION and NORMAL counts differ");
		entry.repaired_normals = AssetProcessing::repair_normals(positions, indices, normals);
		if (entry.repaired_normals > 0)
		{
			set_attribute(primitive, "NORMAL", gltf.add_accessor(std::span<const glm::vec3>(normals), fastgltf::BufferTarget::ArrayBuffer));
			report.warnings.push_back(fmt::format("{}: replaced {} zero-length or non-finite normals", label, entry.repaired_normals));
		}
		// The engine normalises normals before using them; match it exactly.
		for (auto& normal : normals)
			normal = glm::normalize(normal);

		if (tangent_accessor)
		{
			if (gltf.asset().accessors.at(*tangent_accessor).componentType != fastgltf::ComponentType::Float)
				throw OptimizerError("TANGENT must use float components");
			auto tangents = gltf.read_accessor<glm::vec4>(*tangent_accessor);
			if (tangents.size() != positions.size())
				throw OptimizerError("POSITION and TANGENT counts differ");
			for (size_t vertex = 0; vertex < tangents.size(); ++vertex)
				if (!AssetProcessing::is_valid_tangent(tangents[vertex], normals[vertex]))
				{
					tangents[vertex] = AssetProcessing::repair_tangent(tangents[vertex], normals[vertex]);
					++entry.repaired_tangents;
				}
			entry.tangents = entry.repaired_tangents > 0 ? "repaired" : "kept";
			if (entry.repaired_tangents > 0)
				set_attribute(primitive, "TANGENT",
					gltf.add_accessor(std::span<const glm::vec4>(tangents), fastgltf::BufferTarget::ArrayBuffer));
			report.primitives.push_back(std::move(entry));
			return;
		}

		if (!primitive.targets.empty())
			throw OptimizerError("cannot generate tangents for a primitive with morph targets");
		const auto texcoord_accessor = attribute(primitive, "TEXCOORD_0");
		if (!texcoord_accessor)
			throw OptimizerError("normal-mapped primitive is missing TEXCOORD_0");
		const auto texcoords = gltf.read_accessor<glm::vec2>(*texcoord_accessor);
		if (texcoords.size() != positions.size())
			throw OptimizerError("POSITION and TEXCOORD_0 counts differ");

		const auto remap = AssetProcessing::generate_tangents(positions, normals, texcoords, indices);
		for (auto& vertex_attribute : primitive.attributes)
			vertex_attribute.accessorIndex = gltf.add_gathered_accessor(vertex_attribute.accessorIndex, remap.source_vertices);
		set_attribute(primitive, "TANGENT",
			gltf.add_accessor(std::span<const glm::vec4>(remap.tangents), fastgltf::BufferTarget::ArrayBuffer));
		primitive.indicesAccessor = gltf.add_index_accessor(remap.indices);
		entry.tangents = "generated";
		entry.vertices_after = remap.source_vertices.size();
		report.primitives.push_back(std::move(entry));
	}
};
}

const Pass& tangent_pass()
{
	static const TangentPass pass;
	return pass;
}
}
