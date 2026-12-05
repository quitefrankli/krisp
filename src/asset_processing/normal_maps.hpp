#pragma once

// Tangent-space normal-map processing on RGBA8 images.

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace AssetProcessing
{
// Appends a complete mip chain to a tightly packed RGBA8 base level. Vectors are
// read as shading reads them (X and Y from R and G, Z reconstructed),
// area-filtered and renormalised (positive Z when they cancel); alpha is
// area-filtered. mip_sizes receives the byte size of every level, base first.
std::vector<std::byte> build_normal_mip_chain(
	uint32_t base_width,
	uint32_t base_height,
	std::vector<std::byte> base_rgba,
	std::vector<size_t>& mip_sizes);

struct AngularError
{
	double median_degrees = 0.0;
	double p95_degrees = 0.0;
};

// Angular error between two RGBA8 normal maps of the same size. Both are
// interpreted as shading does: X and Y from R and G, Z reconstructed.
AngularError angular_error(
	std::span<const std::byte> reference_rgba,
	std::span<const std::byte> candidate_rgba);
}
