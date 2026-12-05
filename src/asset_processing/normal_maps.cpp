#include "normal_maps.hpp"

#include "asset_processing_error.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace AssetProcessing
{
namespace
{
double decode_normal_component(const std::byte value)
{
	return std::to_integer<unsigned char>(value) / 127.5 - 1.0;
}

std::byte encode_normal_component(const double component)
{
	return static_cast<std::byte>(std::clamp(std::lround((component + 1.0) * 127.5), 0l, 255l));
}

struct Normal
{
	double x;
	double y;
	double z;
};

// The unit normal shading derives from a texel: X and Y as stored, Z rebuilt.
Normal shaded_normal(const std::byte* texel)
{
	const double x = decode_normal_component(texel[0]);
	const double y = decode_normal_component(texel[1]);
	const double z = std::sqrt(std::max(0.0, 1.0 - x * x - y * y));
	const double inverse_length = 1.0 / std::sqrt(x * x + y * y + z * z);
	return { x * inverse_length, y * inverse_length, z * inverse_length };
}

double angle_degrees(const Normal& a, const Normal& b)
{
	const double cross_x = a.y * b.z - a.z * b.y;
	const double cross_y = a.z * b.x - a.x * b.z;
	const double cross_z = a.x * b.y - a.y * b.x;
	const double sine = std::sqrt(cross_x * cross_x + cross_y * cross_y + cross_z * cross_z);
	const double cosine = a.x * b.x + a.y * b.y + a.z * b.z;
	return std::atan2(sine, cosine) * (180.0 / 3.14159265358979323846);
}

// Nearest-rank percentile of sorted values.
double percentile(const std::vector<double>& sorted, const double fraction)
{
	const auto rank = static_cast<size_t>(std::ceil(fraction * static_cast<double>(sorted.size())));
	return sorted[std::max<size_t>(rank, 1) - 1];
}
}

std::vector<std::byte> build_normal_mip_chain(
	const uint32_t base_width,
	const uint32_t base_height,
	std::vector<std::byte> base_rgba,
	std::vector<size_t>& mip_sizes)
{
	if (base_width == 0 || base_height == 0 || base_rgba.size() % 4 != 0
		|| base_rgba.size() / 4 != static_cast<size_t>(base_width) * base_height)
		throw AssetProcessingError("normal map base level size does not match its dimensions");
	std::vector<std::byte> data = std::move(base_rgba);
	mip_sizes = { data.size() };
	uint32_t source_width = base_width;
	uint32_t source_height = base_height;
	size_t source_offset = 0;
	while (source_width > 1 || source_height > 1)
	{
		const uint32_t destination_width = std::max(1u, source_width / 2);
		const uint32_t destination_height = std::max(1u, source_height / 2);
		const size_t destination_pixels = static_cast<size_t>(destination_width)
			* static_cast<size_t>(destination_height);
		if (destination_pixels > std::numeric_limits<size_t>::max() / 4
			|| data.size() > std::numeric_limits<size_t>::max() - destination_pixels * 4)
			throw AssetProcessingError("normal map mip data overflows address space");
		const size_t destination_offset = data.size();
		const size_t destination_size = destination_pixels * 4;
		data.resize(destination_offset + destination_size);
		mip_sizes.push_back(destination_size);

		const double scale_x = static_cast<double>(source_width) / destination_width;
		const double scale_y = static_cast<double>(source_height) / destination_height;
		const auto* source = data.data() + source_offset;
		auto* destination = data.data() + destination_offset;
		for (uint32_t y = 0; y < destination_height; ++y)
		{
			const double top = static_cast<double>(y) * scale_y;
			const double bottom = static_cast<double>(y + 1) * scale_y;
			const uint32_t first_source_y = static_cast<uint32_t>(std::floor(top));
			const uint32_t last_source_y = std::min(source_height,
				static_cast<uint32_t>(std::ceil(bottom)));
			for (uint32_t x = 0; x < destination_width; ++x)
			{
				const double left = static_cast<double>(x) * scale_x;
				const double right = static_cast<double>(x + 1) * scale_x;
				const uint32_t first_source_x = static_cast<uint32_t>(std::floor(left));
				const uint32_t last_source_x = std::min(source_width,
					static_cast<uint32_t>(std::ceil(right)));
				double normal_x = 0.0;
				double normal_y = 0.0;
				double normal_z = 0.0;
				double alpha = 0.0;
				double total_weight = 0.0;
				for (uint32_t source_y = first_source_y; source_y < last_source_y; ++source_y)
				{
					const double weight_y = std::max(0.0,
						std::min(bottom, static_cast<double>(source_y + 1))
						- std::max(top, static_cast<double>(source_y)));
					for (uint32_t source_x = first_source_x; source_x < last_source_x; ++source_x)
					{
						const double weight_x = std::max(0.0,
							std::min(right, static_cast<double>(source_x + 1))
							- std::max(left, static_cast<double>(source_x)));
						const double weight = weight_x * weight_y;
						const auto* pixel = source
							+ (static_cast<size_t>(source_y) * source_width + source_x) * 4;
						const Normal normal = shaded_normal(pixel);
						normal_x += normal.x * weight;
						normal_y += normal.y * weight;
						normal_z += normal.z * weight;
						alpha += std::to_integer<unsigned char>(pixel[3]) * weight;
						total_weight += weight;
					}
				}

				const double length_squared = normal_x * normal_x
					+ normal_y * normal_y + normal_z * normal_z;
				if (length_squared <= 1e-12)
				{
					normal_x = 0.0;
					normal_y = 0.0;
					normal_z = 1.0;
				}
				else
				{
					const double inverse_length = 1.0 / std::sqrt(length_squared);
					normal_x *= inverse_length;
					normal_y *= inverse_length;
					normal_z *= inverse_length;
				}
				auto* pixel = destination + (static_cast<size_t>(y) * destination_width + x) * 4;
				pixel[0] = encode_normal_component(normal_x);
				pixel[1] = encode_normal_component(normal_y);
				pixel[2] = encode_normal_component(normal_z);
				pixel[3] = static_cast<std::byte>(std::clamp(
					std::lround(alpha / total_weight), 0l, 255l));
			}
		}
		source_width = destination_width;
		source_height = destination_height;
		source_offset = destination_offset;
	}
	return data;
}

AngularError angular_error(
	const std::span<const std::byte> reference_rgba,
	const std::span<const std::byte> candidate_rgba)
{
	if (reference_rgba.size() != candidate_rgba.size())
		throw AssetProcessingError("angular error requires images of the same size");
	if (reference_rgba.empty() || reference_rgba.size() % 4 != 0)
		throw AssetProcessingError("angular error requires non-empty RGBA8 images");

	std::vector<double> angles(reference_rgba.size() / 4);
	for (size_t texel = 0; texel < angles.size(); ++texel)
		angles[texel] = angle_degrees(
			shaded_normal(reference_rgba.data() + texel * 4),
			shaded_normal(candidate_rgba.data() + texel * 4));
	std::sort(angles.begin(), angles.end());
	return { percentile(angles, 0.5), percentile(angles, 0.95) };
}
}
