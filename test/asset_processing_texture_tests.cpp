#include "asset_processing/asset_processing_error.hpp"
#include "asset_processing/block_compression.hpp"
#include "asset_processing/dds.hpp"
#include "asset_processing/normal_maps.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <functional>
#include <string>

using namespace AssetProcessing;

namespace
{
using Texel = std::array<uint8_t, 4>;

std::vector<std::byte> make_rgba(
	const uint32_t width,
	const uint32_t height,
	const std::function<Texel(uint32_t, uint32_t)>& texel_at)
{
	std::vector<std::byte> rgba;
	rgba.reserve(static_cast<size_t>(width) * height * 4);
	for (uint32_t y = 0; y < height; ++y)
		for (uint32_t x = 0; x < width; ++x)
			for (const uint8_t channel : texel_at(x, y))
				rgba.push_back(static_cast<std::byte>(channel));
	return rgba;
}

Texel texel(const std::vector<std::byte>& rgba, const size_t index)
{
	Texel result;
	for (size_t channel = 0; channel < 4; ++channel)
		result[channel] = std::to_integer<uint8_t>(rgba[index * 4 + channel]);
	return result;
}

// Largest absolute difference over the first channel_count channels of each texel.
int max_channel_error(const std::vector<std::byte>& expected, const std::vector<std::byte>& actual, const size_t channel_count)
{
	EXPECT_EQ(expected.size(), actual.size());
	int error = 0;
	for (size_t index = 0; index < std::min(expected.size(), actual.size()); ++index)
		if (index % 4 < channel_count)
			error = std::max(error, std::abs(
				std::to_integer<int>(expected[index]) - std::to_integer<int>(actual[index])));
	return error;
}

// Colour ramp along one RGB line, so a block's colours fit BC1 endpoints, with
// alpha varying independently.
Texel gradient(const uint32_t x, const uint32_t y)
{
	const uint32_t ramp = x * 9 + y * 5;
	return { static_cast<uint8_t>(ramp), static_cast<uint8_t>(ramp / 2 + 40),
		static_cast<uint8_t>(200 - ramp / 2), static_cast<uint8_t>(255 - x * 5 - y * 9) };
}

uint32_t read_u32(const std::vector<std::byte>& bytes, const size_t offset)
{
	uint32_t value = 0;
	for (size_t byte = 0; byte < 4; ++byte)
		value |= std::to_integer<uint32_t>(bytes[offset + byte]) << (byte * 8);
	return value;
}

std::vector<std::byte> with_u32(std::vector<std::byte> bytes, const size_t offset, const uint32_t value)
{
	for (size_t byte = 0; byte < 4; ++byte)
		bytes[offset + byte] = static_cast<std::byte>(value >> (byte * 8));
	return bytes;
}

constexpr uint32_t four_cc(const char (&code)[5])
{
	return static_cast<uint32_t>(code[0]) | static_cast<uint32_t>(code[1]) << 8
		| static_cast<uint32_t>(code[2]) << 16 | static_cast<uint32_t>(code[3]) << 24;
}

// A full 8x4 mip chain of distinct block data.
std::vector<std::vector<std::byte>> mip_levels(const size_t block_bytes)
{
	std::vector<std::vector<std::byte>> levels;
	for (const auto [width, height] : { std::pair { 8u, 4u }, { 4u, 2u }, { 2u, 1u }, { 1u, 1u } })
	{
		std::vector<std::byte> level(block_compressed_size(width, height, block_bytes));
		for (size_t index = 0; index < level.size(); ++index)
			level[index] = static_cast<std::byte>(index * 7 + levels.size());
		levels.push_back(std::move(level));
	}
	return levels;
}

std::vector<std::byte> concatenate(const std::vector<std::vector<std::byte>>& levels)
{
	std::vector<std::byte> bytes;
	for (const auto& level : levels)
		bytes.insert(bytes.end(), level.begin(), level.end());
	return bytes;
}

std::string read_dds_error(const std::vector<std::byte>& bytes)
{
	try
	{
		read_dds(bytes);
	}
	catch (const AssetProcessingError& error)
	{
		return error.what();
	}
	ADD_FAILURE() << "read_dds accepted an unsupported file";
	return {};
}
}

TEST(AssetProcessingNormalMaps, mip_chain_renormalises_and_falls_back_to_positive_z)
{
	// +X and +Y average to a short vector that is renormalised; stored Z is
	// ignored, as in shading.
	std::vector<size_t> mip_sizes;
	const auto diagonal = build_normal_mip_chain(2, 1,
		make_rgba(2, 1, [](uint32_t x, uint32_t) { return x == 0 ? Texel { 255, 128, 0, 10 } : Texel { 128, 255, 0, 30 }; }),
		mip_sizes);
	EXPECT_EQ(mip_sizes, (std::vector<size_t> { 8, 4 }));
	EXPECT_EQ(texel(diagonal, 2), (Texel { 218, 218, 128, 20 }));

	// Opposite vectors cancel and become +Z.
	const auto cancelled = build_normal_mip_chain(2, 2,
		make_rgba(2, 2, [](uint32_t x, uint32_t y) { return x == y ? Texel { 255, 255, 255, 255 } : Texel { 0, 0, 0, 0 }; }),
		mip_sizes);
	EXPECT_EQ(mip_sizes, (std::vector<size_t> { 16, 4 }));
	EXPECT_EQ(texel(cancelled, 4), (Texel { 128, 128, 255, 128 }));
}

TEST(AssetProcessingNormalMaps, angular_error_compares_reconstructed_normals)
{
	const auto reference = make_rgba(20, 1, [](uint32_t, uint32_t) { return Texel { 255, 0, 0, 0 }; });
	// Stored Z and alpha are ignored.
	const auto same_xy = make_rgba(20, 1, [](uint32_t x, uint32_t) { return Texel { 255, 0, uint8_t(x), 255 }; });
	const auto identical = angular_error(reference, same_xy);
	EXPECT_EQ(identical.median_degrees, 0.0);
	EXPECT_EQ(identical.p95_degrees, 0.0);

	// Nine texels unchanged, nine rotated 90 degrees about Z and two flipped.
	const auto rotated = make_rgba(20, 1, [](uint32_t x, uint32_t)
	{
		return x < 9 ? Texel { 255, 0, 0, 0 } : x < 18 ? Texel { 255, 255, 0, 0 } : Texel { 0, 255, 0, 0 };
	});
	const auto error = angular_error(reference, rotated);
	EXPECT_NEAR(error.median_degrees, 90.0, 1e-9);
	EXPECT_NEAR(error.p95_degrees, 180.0, 1e-9);

	EXPECT_THROW(angular_error(reference, make_rgba(19, 1, gradient)), AssetProcessingError);
}

TEST(AssetProcessingBlockCompression, bc3_bc4_and_bc5_round_trip_within_error_bounds)
{
	for (const auto [width, height] : { std::pair { 16u, 16u }, { 1u, 1u }, { 5u, 3u } })
	{
		SCOPED_TRACE(testing::Message() << width << "x" << height);
		const auto source = make_rgba(width, height, gradient);

		const auto bc3 = encode_bc3(width, height, source);
		ASSERT_EQ(bc3.size(), block_compressed_size(width, height, BC3_BLOCK_BYTES));
		EXPECT_LE(max_channel_error(source, decode_bc3(width, height, bc3), 4), 8);

		const auto bc4 = encode_bc4(width, height, source);
		ASSERT_EQ(bc4.size(), block_compressed_size(width, height, BC4_BLOCK_BYTES));
		const auto decoded_bc4 = decode_bc4(width, height, bc4);
		EXPECT_LE(max_channel_error(source, decoded_bc4, 1), 4);
		EXPECT_EQ(texel(decoded_bc4, 0)[1], 0);
		EXPECT_EQ(texel(decoded_bc4, 0)[2], 0);
		EXPECT_EQ(texel(decoded_bc4, 0)[3], 255);

		const auto bc5 = encode_bc5(width, height, source);
		ASSERT_EQ(bc5.size(), block_compressed_size(width, height, BC5_BLOCK_BYTES));
		const auto decoded_bc5 = decode_bc5(width, height, bc5);
		EXPECT_LE(max_channel_error(source, decoded_bc5, 2), 4);
		EXPECT_EQ(texel(decoded_bc5, 0)[2], 0);
		EXPECT_EQ(texel(decoded_bc5, 0)[3], 255);
	}
	EXPECT_EQ(block_compressed_size(5, 3, BC3_BLOCK_BYTES), 32u);
	EXPECT_EQ(block_compressed_size(5, 3, BC4_BLOCK_BYTES), 16u);
	EXPECT_THROW(encode_bc3(4, 4, make_rgba(4, 3, gradient)), AssetProcessingError);
	EXPECT_THROW(decode_bc4(4, 4, std::vector<std::byte>(16)), AssetProcessingError);
	EXPECT_THROW(decode_bc5(4, 4, std::vector<std::byte>(15)), AssetProcessingError);
}

TEST(AssetProcessingDds, write_read_round_trip_preserves_format_and_mips)
{
	struct Case
	{
		DdsFormat format;
		size_t block_bytes;
		uint32_t dxgi_format; // 0 for a legacy DXT5 header.
	};
	for (const auto [format, block_bytes, dxgi_format] : {
			 Case { DdsFormat::BC3, BC3_BLOCK_BYTES, 0 },
			 Case { DdsFormat::BC4, BC4_BLOCK_BYTES, 80 },
			 Case { DdsFormat::BC5, BC5_BLOCK_BYTES, 83 } })
	{
		const auto levels = mip_levels(block_bytes);
		const auto bytes = write_dds(format, 8, 4, levels);
		EXPECT_EQ(read_u32(bytes, 0), four_cc("DDS "));
		EXPECT_EQ(read_u32(bytes, 28), 4u);
		if (dxgi_format == 0)
			EXPECT_EQ(read_u32(bytes, 84), four_cc("DXT5"));
		else
		{
			EXPECT_EQ(read_u32(bytes, 84), four_cc("DX10"));
			EXPECT_EQ(read_u32(bytes, 128), dxgi_format);
		}

		const auto image = read_dds(bytes);
		EXPECT_EQ(image.format, format);
		EXPECT_EQ(image.width, 8u);
		EXPECT_EQ(image.height, 4u);
		EXPECT_EQ(image.mip_sizes, (std::vector<size_t> { 2 * block_bytes, block_bytes, block_bytes, block_bytes }));
		EXPECT_TRUE(std::ranges::equal(image.payload, concatenate(levels)));
	}
	EXPECT_THROW(write_dds(DdsFormat::BC3, 8, 8, mip_levels(BC3_BLOCK_BYTES)), AssetProcessingError);
	EXPECT_THROW(write_dds(DdsFormat::BC4, 8, 4, mip_levels(BC5_BLOCK_BYTES)), AssetProcessingError);
}

TEST(AssetProcessingDds, reads_legacy_bc5_and_dx10_srgb_bc3_headers)
{
	const auto levels = mip_levels(BC3_BLOCK_BYTES);
	const auto legacy = write_dds(DdsFormat::BC3, 8, 4, levels);
	for (const auto code : { four_cc("ATI2"), four_cc("BC5U") })
		EXPECT_EQ(read_dds(with_u32(legacy, 84, code)).format, DdsFormat::BC5);

	constexpr uint32_t DXGI_FORMAT_BC3_UNORM_SRGB = 78;
	const auto dx10 = write_dds(DdsFormat::BC5, 8, 4, levels);
	// The image's payload views these bytes, so they must outlive it.
	const auto srgb_bytes = with_u32(dx10, 128, DXGI_FORMAT_BC3_UNORM_SRGB);
	const auto srgb = read_dds(srgb_bytes);
	EXPECT_EQ(srgb.format, DdsFormat::BC3);
	EXPECT_TRUE(std::ranges::equal(srgb.payload, concatenate(levels)));
}

TEST(AssetProcessingDds, reads_legacy_bc4_headers)
{
	const auto levels = mip_levels(BC4_BLOCK_BYTES);
	auto legacy = write_dds(DdsFormat::BC4, 8, 4, levels);
	legacy.erase(legacy.begin() + 128, legacy.begin() + 148); // Drop the DX10 header.
	for (const auto code : { four_cc("ATI1"), four_cc("BC4U") })
	{
		const auto bytes = with_u32(legacy, 84, code);
		const auto image = read_dds(bytes);
		EXPECT_EQ(image.format, DdsFormat::BC4);
		EXPECT_EQ(image.mip_sizes, (std::vector<size_t> { 16, 8, 8, 8 }));
		EXPECT_TRUE(std::ranges::equal(image.payload, concatenate(levels)));
	}
}

TEST(AssetProcessingDds, rejects_unsupported_formats_and_cubemaps)
{
	const auto levels = mip_levels(BC3_BLOCK_BYTES);
	const auto legacy = write_dds(DdsFormat::BC3, 8, 4, levels);
	const auto dx10 = write_dds(DdsFormat::BC5, 8, 4, levels);
	constexpr uint32_t DXGI_FORMAT_BC7_UNORM = 98;
	constexpr uint32_t DDSCAPS2_CUBEMAP_ALL_FACES = 0xFE00;
	constexpr uint32_t D3D10_RESOURCE_MISC_TEXTURECUBE = 0x4;

	EXPECT_NE(read_dds_error(with_u32(dx10, 128, DXGI_FORMAT_BC7_UNORM)).find("98"), std::string::npos);
	EXPECT_NE(read_dds_error(with_u32(legacy, 84, four_cc("DXT1"))).find("'DXT1'"), std::string::npos);
	EXPECT_NE(read_dds_error(with_u32(legacy, 112, DDSCAPS2_CUBEMAP_ALL_FACES)).find("cubemap"), std::string::npos);
	EXPECT_NE(read_dds_error(with_u32(dx10, 136, D3D10_RESOURCE_MISC_TEXTURECUBE)).find("cubemap"), std::string::npos);
}
