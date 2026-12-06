#include "report.hpp"

#include <fmt/core.h>
#include <fmt/format.h>
#include <fmt/ranges.h>
#include <nlohmann/json.hpp>

namespace AssetOptimizer
{
std::string Report::to_text() const
{
	std::string text = fmt::format("{} -> {}\npasses: {}\n", input, output, fmt::join(passes, ", "));
	for (const auto& primitive : primitives)
	{
		text += fmt::format("  mesh {} ('{}') primitive {}: tangents {}", primitive.mesh,
			primitive.mesh_name, primitive.primitive, primitive.tangents);
		if (primitive.repaired_tangents > 0)
			text += fmt::format(" ({} repaired)", primitive.repaired_tangents);
		if (primitive.generated_normals)
			text += ", normals generated";
		if (primitive.repaired_normals > 0)
			text += fmt::format(", {} normals repaired", primitive.repaired_normals);
		text += fmt::format(", vertices {} -> {}\n", primitive.vertices_before, primitive.vertices_after);
	}
	for (const auto& image : images)
	{
		text += fmt::format("  image '{}': {} {}x{}, {} mip levels", image.name,
			image.format, image.width, image.height, image.mip_levels);
		if (image.angular_error)
			text += fmt::format(", normal error median {:.2f} deg, p95 {:.2f} deg",
				image.angular_error->median_degrees, image.angular_error->p95_degrees);
		text += '\n';
	}
	text += fmt::format("output: {} bytes\n", output_bytes);
	return text;
}

std::string Report::to_json() const
{
	nlohmann::ordered_json json;
	json["schema_version"] = SCHEMA_VERSION;
	json["input"] = input;
	json["output"] = output;
	json["passes"] = passes;
	json["primitives"] = nlohmann::ordered_json::array();
	for (const auto& primitive : primitives)
		json["primitives"].push_back({
			{ "mesh", primitive.mesh },
			{ "primitive", primitive.primitive },
			{ "mesh_name", primitive.mesh_name },
			{ "vertices_before", primitive.vertices_before },
			{ "vertices_after", primitive.vertices_after },
			{ "tangents", primitive.tangents },
			{ "repaired_tangents", primitive.repaired_tangents },
			{ "generated_normals", primitive.generated_normals },
			{ "repaired_normals", primitive.repaired_normals },
		});
	json["images"] = nlohmann::ordered_json::array();
	for (const auto& image : images)
	{
		nlohmann::ordered_json entry{
			{ "name", image.name },
			{ "format", image.format },
			{ "width", image.width },
			{ "height", image.height },
			{ "mip_levels", image.mip_levels },
		};
		if (image.angular_error)
			entry["angular_error"] = {
				{ "median_degrees", image.angular_error->median_degrees },
				{ "p95_degrees", image.angular_error->p95_degrees },
			};
		json["images"].push_back(std::move(entry));
	}
	json["warnings"] = warnings;
	json["output_bytes"] = output_bytes;
	return json.dump(1, '\t') + "\n";
}
}
