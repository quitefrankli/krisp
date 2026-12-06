#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace AssetOptimizer
{
struct PrimitiveReport
{
	size_t mesh = 0;
	size_t primitive = 0;
	std::string mesh_name;
	size_t vertices_before = 0;
	size_t vertices_after = 0;
	// "kept", "repaired" or "generated".
	std::string tangents;
	size_t repaired_tangents = 0;
	bool generated_normals = false;
	size_t repaired_normals = 0;
};

struct NormalMapError
{
	double median_degrees = 0.0;
	double p95_degrees = 0.0;
};

struct ImageReport
{
	std::string name;
	// "bc3", "bc4", "bc5" or "passthrough".
	std::string format;
	uint32_t width = 0;
	uint32_t height = 0;
	size_t mip_levels = 0;
	std::optional<NormalMapError> angular_error;
};

struct Report
{
	static constexpr int SCHEMA_VERSION = 1;

	std::string input;
	std::string output;
	std::vector<std::string> passes;
	std::vector<PrimitiveReport> primitives;
	std::vector<ImageReport> images;
	// Input defects the optimizer worked around; printed to stderr.
	std::vector<std::string> warnings;
	size_t output_bytes = 0;

	std::string to_text() const;
	std::string to_json() const;
};
}
