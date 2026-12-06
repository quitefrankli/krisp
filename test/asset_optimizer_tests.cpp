#include "gltf_test_writer.hpp"

#include <gltf_asset.hpp>
#include <image_asset.hpp>
#include <optimizer_error.hpp>
#include <pipeline.hpp>

#include <asset_processing/block_compression.hpp>
#include <asset_processing/dds.hpp>
#include <asset_processing/tangents.hpp>
#include <entity_component_system/ecs.hpp>
#include <entity_component_system/material_system.hpp>
#include <entity_component_system/mesh_system.hpp>
#include <frame_capture_png.hpp>
#include <renderable/material.hpp>
#include <renderable/mesh.hpp>
#include <resource_loader/resource_loader.hpp>

#include <fmt/format.h>
#include <gtest/gtest.h>
#include <sys/wait.h>

// The engine only reads JPEGs, so the test links its own private JPEG writer.
#define STB_IMAGE_WRITE_STATIC
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include <stb_image_write.h>

#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>

using namespace AssetOptimizer;
using GltfTestWriter::GlbAsset;

namespace
{
constexpr int FLOAT = 5126;
constexpr int UNSIGNED_SHORT = 5123;
constexpr int UNSIGNED_INT = 5125;

std::vector<std::byte> read_bytes(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary);
	std::vector<char> bytes{ std::istreambuf_iterator<char>(file), {} };
	const auto* begin = reinterpret_cast<const std::byte*>(bytes.data());
	return { begin, begin + bytes.size() };
}

class AssetOptimizerTest : public testing::Test
{
protected:
	void SetUp() override
	{
		directory = std::filesystem::path(TEST_BUILD_DIR) / "test-data/asset_optimizer"
			/ testing::UnitTest::GetInstance()->current_test_info()->name();
		std::filesystem::remove_all(directory);
		std::filesystem::create_directories(directory);
	}

	void TearDown() override
	{
		std::filesystem::remove_all(directory);
	}

	std::filesystem::path path(const std::string_view name) const { return directory / name; }

	std::filesystem::path write(const std::string_view name, GlbAsset asset) const
	{
		GltfTestWriter::write_glb(path(name), std::move(asset));
		return path(name);
	}

	// A 12x8 PNG of varied, unit-length tangent-space normals.
	std::vector<unsigned char> normal_map_png() const
	{
		constexpr uint32_t WIDTH = 12;
		constexpr uint32_t HEIGHT = 8;
		std::vector<uint8_t> rgba;
		for (uint32_t y = 0; y < HEIGHT; ++y)
			for (uint32_t x = 0; x < WIDTH; ++x)
			{
				const float nx = 0.5f * std::sin(0.9f * static_cast<float>(x));
				const float ny = 0.4f * std::cos(1.3f * static_cast<float>(y));
				const glm::vec3 normal(nx, ny, std::sqrt(1.0f - nx * nx - ny * ny));
				for (const float component : { normal.x, normal.y, normal.z })
					rgba.push_back(static_cast<uint8_t>(std::lround((component * 0.5f + 0.5f) * 255.0f)));
				rgba.push_back(255);
			}
		const auto png = path("normal.png");
		EXPECT_TRUE(write_rgba_png(png, WIDTH, HEIGHT, rgba));
		const auto bytes = read_bytes(png);
		std::filesystem::remove(png);
		const auto* begin = reinterpret_cast<const unsigned char*>(bytes.data());
		return { begin, begin + bytes.size() };
	}

	// The mirrored grid with no tangents and a material whose base colour and
	// normal textures share one PNG image.
	GlbAsset textured_grid(const bool with_normals) const
	{
		const auto grid = GltfTestWriter::mirrored_grid();
		auto asset = GltfTestWriter::load_glb_template("normal_mapped_missing_tangents.gltf");
		asset.replace_accessor(0, grid.positions, FLOAT);
		asset.replace_accessor(2, grid.texcoords, FLOAT);
		asset.replace_accessor(3, grid.indices, UNSIGNED_INT);
		if (with_normals)
			asset.replace_accessor(1, AssetProcessing::generate_normals(grid.positions, grid.indices), FLOAT);
		else
			asset.document["meshes"][0]["primitives"][0]["attributes"].erase("NORMAL");
		const auto png = normal_map_png();
		asset.document["images"][0]["bufferView"] = asset.add_view(png.data(), png.size());
		return asset;
	}

	std::filesystem::path directory;
};

ResourceLoader::LoadedModel import_model(ECS& ecs, const std::filesystem::path& path, const bool generate_missing_tangents)
{
	ResourceLoader::LoadOptions options;
	options.generate_missing_tangents = generate_missing_tangents;
	return ResourceLoader::load_model_document(
		ecs, ResourceLoader::read_document(path), path.filename().string(), options);
}

template <typename MeshType>
const MeshType& first_mesh(ECS& ecs, const ResourceLoader::LoadedModel& model)
{
	return dynamic_cast<const MeshType&>(
		ecs.get_mesh_system().get(model.meshes.at(0).renderables.at(0).mesh_owner->get_id()));
}

std::map<ETextureSemantic, const TextureMaterial*> textures(const ResourceLoader::LoadedModel& model)
{
	std::map<ETextureSemantic, const TextureMaterial*> result;
	for (const auto& owner : model.meshes.at(0).renderables.at(0).material_owners)
		if (const auto* texture = dynamic_cast<const TextureMaterial*>(&owner->get()))
			result[texture->semantic] = texture;
	return result;
}

bool generated_tangents(const ResourceLoader::LoadedModel& model)
{
	return std::ranges::any_of(model.warnings, [](const auto& warning)
		{ return warning.message.find("generated missing tangents") != std::string::npos; });
}

size_t full_mip_count(const uint32_t width, const uint32_t height)
{
	return static_cast<size_t>(std::floor(std::log2(std::max(width, height)))) + 1;
}

size_t attribute_accessor(const fastgltf::Primitive& primitive, const std::string_view name)
{
	const auto found = primitive.findAttribute(name);
	if (found == primitive.attributes.end())
		throw std::runtime_error(fmt::format("primitive has no {}", name));
	return found->accessorIndex;
}

// The raw attribute element of every triangle corner, in index order.
std::vector<std::byte> corner_values(const GltfAsset& gltf, const std::string_view name)
{
	const auto& primitive = gltf.asset().meshes.at(0).primitives.at(0);
	const auto accessor = attribute_accessor(primitive, name);
	const auto count = gltf.asset().accessors.at(accessor).count;
	const auto dense = gltf.dense_elements(accessor);
	const size_t element = dense.size() / count;
	std::vector<std::byte> corners;
	for (const auto index : gltf.read_indices(primitive, count))
		corners.insert(corners.end(), dense.begin() + index * element, dense.begin() + (index + 1) * element);
	return corners;
}
}

TEST_F(AssetOptimizerTest, round_trip_without_passes_preserves_mesh_and_is_deterministic)
{
	const auto source = ResourcePaths::get_model("normal_mapped_authored_tangents.gltf");
	GltfAsset::load(source).write(path("first.glb"));
	GltfAsset::load(source).write(path("split.gltf"));
	EXPECT_TRUE(std::filesystem::exists(path("split.bin")));
	EXPECT_TRUE(std::filesystem::exists(path("split_image0.png")));
	GltfAsset::load(path("split.gltf")).write(path("second.glb"));
	EXPECT_EQ(read_bytes(path("first.glb")), read_bytes(path("second.glb")));

	ECS ecs;
	const auto source_model = import_model(ecs, source, false);
	const auto& expected = first_mesh<TexMesh>(ecs, source_model);
	for (const auto* output : { "first.glb", "split.gltf" })
	{
		const auto model = import_model(ecs, path(output), false);
		const auto& mesh = first_mesh<TexMesh>(ecs, model);
		EXPECT_EQ(mesh.get_vertices(), expected.get_vertices()) << output;
		EXPECT_EQ(mesh.get_indices(), expected.get_indices()) << output;
	}
}

TEST_F(AssetOptimizerTest, converts_standalone_png_to_bc3_dds_texture_beside_input_by_default)
{
	const auto png = normal_map_png();
	std::ofstream(path("image.png"), std::ios::binary)
		.write(reinterpret_cast<const char*>(png.data()), static_cast<std::streamsize>(png.size()));
	const auto report = optimize({ .input = path("image.png") });
	EXPECT_EQ(report.output, path("image.optimized.dds").string());
	ASSERT_EQ(report.images.size(), 1);
	EXPECT_EQ(report.images[0].format, "bc3");

	const auto bytes = read_bytes(path("image.optimized.dds"));
	ECS ecs;
	auto& materials = ecs.get_material_system();
	const auto handle = ResourceLoader::load_texture_bytes(materials,
		{ reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size() }, "image.dds", ETextureSemantic::COLOR);
	const auto& texture = static_cast<const TextureMaterial&>(materials.get(handle->get_id()));
	EXPECT_EQ(texture.format, ETextureFormat::BC3);
	EXPECT_EQ(texture.width, 12);
	EXPECT_EQ(texture.height, 8);
	EXPECT_EQ(texture.mip_sizes.size(), full_mip_count(12, 8));
}

// Baked tangents must equal the tangents the engine generates at load time for
// the same source, with authored or generated normals.
TEST_F(AssetOptimizerTest, baked_tangents_match_runtime_generation)
{
	for (const bool with_normals : { true, false })
	{
		SCOPED_TRACE(with_normals ? "authored normals" : "generated normals");
		const auto source = write("source.glb", textured_grid(with_normals));
		const auto report = optimize({ .input = source, .output = path("baked.glb"), .only = { "tangents" } });
		ASSERT_EQ(report.primitives.size(), 1);
		EXPECT_EQ(report.primitives[0].tangents, "generated");
		EXPECT_EQ(report.primitives[0].generated_normals, !with_normals);
		EXPECT_GT(report.primitives[0].vertices_after, report.primitives[0].vertices_before);

		ECS ecs;
		const auto runtime_model = import_model(ecs, source, true);
		const auto baked_model = import_model(ecs, path("baked.glb"), false);
		EXPECT_FALSE(generated_tangents(baked_model));
		const auto& runtime = first_mesh<TexMesh>(ecs, runtime_model);
		const auto& baked = first_mesh<TexMesh>(ecs, baked_model);
		EXPECT_EQ(baked.get_vertices(), runtime.get_vertices());
		EXPECT_EQ(baked.get_indices(), runtime.get_indices());
	}
}

TEST_F(AssetOptimizerTest, tangent_generation_keeps_skinned_triangle_attributes)
{
	const auto grid = GltfTestWriter::mirrored_grid();
	auto asset = GltfTestWriter::load_glb_template("skinned_normal_mapped_missing_tangents.gltf");
	auto& document = asset.document;
	std::vector<glm::u16vec4> joints;
	std::vector<glm::vec4> weights;
	std::vector<glm::vec4> colors;
	for (size_t vertex = 0; vertex < grid.positions.size(); ++vertex)
	{
		const auto joint = static_cast<uint16_t>(vertex % 3);
		joints.emplace_back(joint, (joint + 1) % 3, 0, 0);
		const float weight = 0.5f + 0.05f * static_cast<float>(vertex);
		weights.emplace_back(weight, 1.0f - weight, 0.0f, 0.0f);
		colors.emplace_back(0.1f * static_cast<float>(vertex), 0.5f, 1.0f - 0.1f * static_cast<float>(vertex), 1.0f);
	}
	asset.replace_accessor(0, grid.positions, FLOAT);
	asset.replace_accessor(1, AssetProcessing::generate_normals(grid.positions, grid.indices), FLOAT);
	asset.replace_accessor(2, grid.texcoords, FLOAT);
	asset.replace_accessor(3, colors, FLOAT);
	asset.replace_accessor(4, joints, UNSIGNED_SHORT);
	asset.replace_accessor(5, weights, FLOAT);
	asset.replace_accessor(6, grid.indices, UNSIGNED_INT);
	asset.replace_accessor(7, std::vector<glm::mat4>(3, glm::mat4(1.0f)), FLOAT);
	document["meshes"][0]["primitives"][0]["attributes"]["COLOR_0"] = 3;
	document["nodes"].push_back({ { "name", "Joint 1" } });
	document["nodes"].push_back({ { "name", "Joint 2" } });
	document["nodes"][1]["children"] = { 2, 3 };
	document["skins"][0]["joints"] = { 1, 2, 3 };
	const auto source = write("skinned.glb", std::move(asset));

	const auto report = optimize({ .input = source, .output = path("baked.glb"), .only = { "tangents" } });
	ASSERT_EQ(report.primitives.size(), 1);
	EXPECT_GT(report.primitives[0].vertices_after, report.primitives[0].vertices_before);

	const auto before = GltfAsset::load(source);
	const auto after = GltfAsset::load(path("baked.glb"));
	for (const auto* attribute : { "POSITION", "NORMAL", "TEXCOORD_0", "COLOR_0", "JOINTS_0", "WEIGHTS_0" })
		EXPECT_EQ(corner_values(after, attribute), corner_values(before, attribute)) << attribute;

	ECS ecs;
	const auto model = import_model(ecs, path("baked.glb"), false);
	EXPECT_EQ(first_mesh<SkinnedMesh>(ecs, model).get_vertices().size(), report.primitives[0].vertices_after);
}

TEST_F(AssetOptimizerTest, rejects_tangent_generation_with_morph_targets_without_touching_output)
{
	auto asset = textured_grid(true);
	asset.document["meshes"][0]["primitives"][0]["targets"] = { { { "POSITION", 0 } } };
	const auto source = write("morph.glb", std::move(asset));
	const std::vector<std::byte> previous{ std::byte{ 42 } };
	std::ofstream(path("out.glb"), std::ios::binary).put(42);

	try
	{
		optimize({ .input = source, .output = path("out.glb") });
		FAIL() << "expected an OptimizerError";
	}
	catch (const OptimizerError& error)
	{
		const std::string message = error.what();
		EXPECT_NE(message.find("mesh 0 ('NormalMappedMesh') primitive 0"), std::string::npos) << message;
		EXPECT_NE(message.find("morph targets"), std::string::npos) << message;
	}
	EXPECT_EQ(read_bytes(path("out.glb")), previous);
}

TEST_F(AssetOptimizerTest, repairs_tangents_parallel_to_normals)
{
	auto asset = GltfTestWriter::load_glb_template("normal_mapped_authored_tangents.gltf");
	const glm::vec3 normal(0.0f, 0.0f, 1.0f);
	asset.replace_accessor(1, std::vector<glm::vec3>(3, normal), FLOAT);
	asset.replace_accessor(4, std::vector<glm::vec4>(3, glm::vec4(normal, -1.0f)), FLOAT);
	const auto source = write("parallel.glb", std::move(asset));
	ECS ecs;
	EXPECT_THROW(import_model(ecs, source, false), ResourceLoadError);

	const auto report = optimize({ .input = source, .output = path("repaired.glb"), .only = { "tangents" } });
	ASSERT_EQ(report.primitives.size(), 1);
	EXPECT_EQ(report.primitives[0].tangents, "repaired");
	EXPECT_EQ(report.primitives[0].repaired_tangents, 3);

	const auto repaired = GltfAsset::load(path("repaired.glb"));
	const auto& primitive = repaired.asset().meshes[0].primitives[0];
	for (const auto& tangent : repaired.read_accessor<glm::vec4>(attribute_accessor(primitive, "TANGENT")))
	{
		EXPECT_NEAR(glm::length(glm::vec3(tangent)), 1.0f, 1e-6f);
		EXPECT_NEAR(glm::dot(glm::vec3(tangent), normal), 0.0f, 1e-6f);
		EXPECT_EQ(tangent.w, -1.0f);
	}
	EXPECT_NO_THROW(import_model(ecs, path("repaired.glb"), false));
}

TEST_F(AssetOptimizerTest, repairs_zero_normals_on_back_to_back_triangles_with_a_warning)
{
	// The same triangle twice with opposite winding: its face normals cancel.
	auto asset = GltfTestWriter::load_glb_template("normal_mapped_authored_tangents.gltf");
	const glm::vec3 up(0.0f, 0.0f, 1.0f);
	asset.replace_accessor(1, std::vector<glm::vec3>{ glm::vec3(0.0f), up, up }, FLOAT);
	asset.replace_accessor(3, std::vector<uint16_t>{ 0, 1, 2, 1, 0, 2 }, UNSIGNED_SHORT);
	const auto source = write("back_to_back.glb", std::move(asset));
	ECS ecs;
	EXPECT_THROW(import_model(ecs, source, false), ResourceLoadError);

	const auto report = optimize({ .input = source, .output = path("repaired.glb"), .only = { "tangents" } });
	ASSERT_EQ(report.primitives.size(), 1);
	EXPECT_EQ(report.primitives[0].repaired_normals, 1);
	EXPECT_EQ(report.primitives[0].tangents, "kept");
	ASSERT_EQ(report.warnings.size(), 1);

	const auto repaired = GltfAsset::load(path("repaired.glb"));
	const auto normals = repaired.read_accessor<glm::vec3>(
		attribute_accessor(repaired.asset().meshes[0].primitives[0], "NORMAL"));
	EXPECT_EQ(normals[0], up);
	EXPECT_NO_THROW(import_model(ecs, path("repaired.glb"), false));
}

TEST_F(AssetOptimizerTest, converts_shared_image_to_bc3_and_bc5_variants)
{
	const auto source = write("source.glb", textured_grid(true));
	const auto report = optimize({ .input = source, .output = path("textured.glb"), .only = { "textures" } });

	const auto normal_report = std::ranges::find(report.images, std::string("bc5"), &ImageReport::format);
	ASSERT_NE(normal_report, report.images.end());
	ASSERT_TRUE(normal_report->angular_error.has_value());
	EXPECT_LE(normal_report->angular_error->median_degrees, normal_report->angular_error->p95_degrees);
	EXPECT_LT(normal_report->angular_error->p95_degrees, 10.0);

	const auto output = GltfAsset::load(path("textured.glb"));
	const auto& document = output.asset();
	EXPECT_NE(std::ranges::find(document.extensionsRequired, "MSFT_texture_dds"), document.extensionsRequired.end());
	ASSERT_EQ(output.images().size(), 2);
	std::map<AssetProcessing::DdsFormat, size_t> formats;
	for (const auto& texture : document.textures)
	{
		EXPECT_FALSE(texture.imageIndex.has_value());
		ASSERT_TRUE(texture.ddsImageIndex.has_value());
		const auto& image = output.images().at(*texture.ddsImageIndex);
		ASSERT_EQ(image.mime_type, fastgltf::MimeType::DDS);
		const auto dds = AssetProcessing::read_dds(image.bytes);
		++formats[dds.format];
		EXPECT_EQ(dds.mip_sizes.size(), full_mip_count(dds.width, dds.height));
		if (dds.format != AssetProcessing::DdsFormat::BC5)
			continue;
		uint32_t width = dds.width;
		uint32_t height = dds.height;
		size_t offset = 0;
		for (const size_t size : dds.mip_sizes)
		{
			const auto texels = AssetProcessing::decode_bc5(width, height, dds.payload.subspan(offset, size));
			for (size_t texel = 0; texel < texels.size(); texel += 4)
			{
				const float x = std::to_integer<int>(texels[texel]) / 127.5f - 1.0f;
				const float y = std::to_integer<int>(texels[texel + 1]) / 127.5f - 1.0f;
				// Z is reconstructed from X and Y, so the normal is unit-length when X and Y fit in the unit disc.
				EXPECT_LE(x * x + y * y, 1.02f) << "mip " << width << "x" << height;
			}
			offset += size;
			width = std::max(1u, width / 2);
			height = std::max(1u, height / 2);
		}
	}
	EXPECT_EQ(formats[AssetProcessing::DdsFormat::BC3], 1);
	EXPECT_EQ(formats[AssetProcessing::DdsFormat::BC5], 1);
}

const PbrMaterial& first_pbr(const ResourceLoader::LoadedModel& model)
{
	return dynamic_cast<const PbrMaterial&>(
		model.meshes.at(0).renderables.at(0).material_owners.front()->get());
}

AssetProcessing::DdsImage texture_dds(const GltfAsset& output, const size_t texture)
{
	const auto& image = output.images().at(*output.asset().textures.at(texture).ddsImageIndex);
	return AssetProcessing::read_dds(image.bytes);
}

TEST_F(AssetOptimizerTest, packed_occlusion_shares_the_linear_bc3_image)
{
	auto asset = textured_grid(true);
	auto& material = asset.document["materials"][0];
	material["pbrMetallicRoughness"]["metallicRoughnessTexture"] = { { "index", 0 } };
	material["occlusionTexture"] = { { "index", 0 }, { "strength", 0.5 } };
	const auto source = write("source.glb", std::move(asset));
	(void)optimize({ .input = source, .output = path("packed.glb"), .only = { "textures" } });

	const auto output = GltfAsset::load(path("packed.glb"));
	const auto& optimized = output.asset().materials.at(0);
	ASSERT_TRUE(optimized.occlusionTexture.has_value());
	ASSERT_TRUE(optimized.pbrData.metallicRoughnessTexture.has_value());
	EXPECT_EQ(optimized.occlusionTexture->textureIndex, optimized.pbrData.metallicRoughnessTexture->textureIndex);
	const auto dds = texture_dds(output, optimized.occlusionTexture->textureIndex);
	EXPECT_EQ(dds.format, AssetProcessing::DdsFormat::BC3);
	EXPECT_EQ(dds.mip_sizes.size(), full_mip_count(dds.width, dds.height));
	// Colour (BC3), normal (BC5) and the shared linear ORM image (BC3).
	EXPECT_EQ(output.images().size(), 3);

	ECS ecs;
	const auto model = import_model(ecs, path("packed.glb"), true);
	const auto& pbr = first_pbr(model);
	ASSERT_TRUE(pbr.textures.occlusion.has_value());
	EXPECT_EQ(pbr.textures.occlusion->texture, pbr.textures.metallic_roughness->texture);
	EXPECT_FLOAT_EQ(pbr.properties.occlusion_strength, 0.5f);
}

TEST_F(AssetOptimizerTest, standalone_occlusion_becomes_bc4_idempotently)
{
	auto asset = textured_grid(true);
	asset.document["materials"][0]["occlusionTexture"] = { { "index", 0 } };
	const auto source = write("source.glb", std::move(asset));
	(void)optimize({ .input = source, .output = path("first.glb"), .only = { "textures" } });

	const auto output = GltfAsset::load(path("first.glb"));
	const auto occlusion_texture = output.asset().materials.at(0).occlusionTexture->textureIndex;
	const auto dds = texture_dds(output, occlusion_texture);
	ASSERT_EQ(dds.format, AssetProcessing::DdsFormat::BC4);
	EXPECT_EQ(dds.mip_sizes.size(), full_mip_count(dds.width, dds.height));
	// The base level holds the source red channel.
	const auto png = normal_map_png();
	const auto source_image = decode_image(std::as_bytes(std::span(png)), "source");
	const auto base = AssetProcessing::decode_bc4(
		dds.width, dds.height, dds.payload.first(dds.mip_sizes.front()));
	ASSERT_EQ(base.size(), source_image.rgba.size());
	for (size_t texel = 0; texel < base.size(); texel += 4)
		EXPECT_LE(std::abs(std::to_integer<int>(base[texel]) - std::to_integer<int>(source_image.rgba[texel])), 8);

	ECS ecs;
	const auto model = import_model(ecs, path("first.glb"), true);
	const auto& pbr = first_pbr(model);
	ASSERT_TRUE(pbr.textures.occlusion.has_value());
	const auto& texture = dynamic_cast<const TextureMaterial&>(
		ecs.get_material_system().get(pbr.textures.occlusion->texture));
	EXPECT_EQ(texture.format, ETextureFormat::BC4);

	(void)optimize({ .input = path("first.glb"), .output = path("second.glb"), .only = { "textures" } });
	EXPECT_EQ(read_bytes(path("second.glb")), read_bytes(path("first.glb")));
}

TEST_F(AssetOptimizerTest, converts_jpeg_base_color_to_bc3)
{
	// A smooth 16x16 gradient, which JPEG and BC3 both reproduce closely.
	constexpr int SIZE = 16;
	std::vector<uint8_t> rgba;
	for (int y = 0; y < SIZE; ++y)
		for (int x = 0; x < SIZE; ++x)
			rgba.insert(rgba.end(), { static_cast<uint8_t>(64 + 4 * x), static_cast<uint8_t>(96 + 3 * y), 160, 255 });
	std::vector<unsigned char> jpeg;
	ASSERT_TRUE(stbi_write_jpg_to_func([](void* context, void* data, const int size)
		{
			auto& output = *static_cast<std::vector<unsigned char>*>(context);
			const auto* bytes = static_cast<const unsigned char*>(data);
			output.insert(output.end(), bytes, bytes + size);
		}, &jpeg, SIZE, SIZE, 4, rgba.data(), 95));

	auto asset = textured_grid(true);
	asset.document["materials"][0].erase("normalTexture");
	asset.document["textures"].erase(1);
	asset.document["images"][0] = { { "bufferView", asset.add_view(jpeg.data(), jpeg.size()) }, { "mimeType", "image/jpeg" } };
	const auto source = write("source.glb", std::move(asset));
	const auto report = optimize({ .input = source, .output = path("textured.glb"), .only = { "textures" } });
	ASSERT_EQ(report.images.size(), 1);
	EXPECT_EQ(report.images[0].format, "bc3");
	EXPECT_EQ(report.images[0].mip_levels, full_mip_count(SIZE, SIZE));

	// The JPEG is replaced by a single DDS image.
	const auto output = GltfAsset::load(path("textured.glb"));
	ASSERT_EQ(output.images().size(), 1);
	EXPECT_EQ(output.images()[0].mime_type, fastgltf::MimeType::DDS);
	const auto dds = texture_dds(output, 0);
	const auto base = AssetProcessing::decode_bc3(dds.width, dds.height, dds.payload.first(dds.mip_sizes.front()));
	ASSERT_EQ(base.size(), rgba.size());
	for (size_t channel = 0; channel < base.size(); ++channel)
		EXPECT_LE(std::abs(std::to_integer<int>(base[channel]) - rgba[channel]), 16) << "channel " << channel;

	ECS ecs;
	const auto model = import_model(ecs, path("textured.glb"), true);
	EXPECT_EQ(textures(model).at(ETextureSemantic::COLOR)->format, ETextureFormat::BC3);
}

// The Meson end-to-end check: every pass, engine import, then idempotence.
TEST_F(AssetOptimizerTest, optimizes_with_every_pass_idempotently)
{
	const auto source = write("source.glb", textured_grid(true));
	const auto first = optimize({ .input = source, .output = path("first.glb") });
	EXPECT_EQ(first.passes, (std::vector<std::string>{ "tangents", "textures" }));

	ECS ecs;
	const auto runtime_model = import_model(ecs, source, true);
	const auto model = import_model(ecs, path("first.glb"), false);
	EXPECT_FALSE(generated_tangents(model));
	EXPECT_EQ(first_mesh<TexMesh>(ecs, model).get_vertices(), first_mesh<TexMesh>(ecs, runtime_model).get_vertices());
	EXPECT_EQ(first_mesh<TexMesh>(ecs, model).get_indices(), first_mesh<TexMesh>(ecs, runtime_model).get_indices());
	const auto loaded_textures = textures(model);
	ASSERT_TRUE(loaded_textures.contains(ETextureSemantic::COLOR));
	ASSERT_TRUE(loaded_textures.contains(ETextureSemantic::NORMAL));
	for (const auto& [semantic, texture] : loaded_textures)
		EXPECT_EQ(texture->mip_sizes.size(), full_mip_count(texture->width, texture->height));
	EXPECT_EQ(loaded_textures.at(ETextureSemantic::COLOR)->format, ETextureFormat::BC3);
	EXPECT_EQ(loaded_textures.at(ETextureSemantic::NORMAL)->format, ETextureFormat::BC5);

	const auto second = optimize({ .input = path("first.glb"), .output = path("second.glb") });
	ASSERT_EQ(second.primitives.size(), 1);
	EXPECT_EQ(second.primitives[0].tangents, "kept");
	for (const auto& image : second.images)
		EXPECT_EQ(image.format, "passthrough");
	EXPECT_EQ(read_bytes(path("second.glb")), read_bytes(path("first.glb")));
}

TEST_F(AssetOptimizerTest, command_line_reports_usage_and_processing_errors)
{
	const auto run = [this](const std::string& arguments)
	{
		const auto command = fmt::format("'{}/tools/asset_optimizer' {} >'{}' 2>&1",
			TEST_BUILD_DIR, arguments, path("output.txt").string());
		const int status = std::system(command.c_str());
		return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	};
	const auto source = ResourcePaths::get_model("normal_mapped_authored_tangents.gltf").string();

	EXPECT_EQ(run(fmt::format("'{}' '{}' --only bogus", source, path("out.glb").string())), 2);
	const auto usage = read_bytes(path("output.txt"));
	const std::string text(reinterpret_cast<const char*>(usage.data()), usage.size());
	EXPECT_NE(text.find("tangents, textures"), std::string::npos) << text;

	std::ofstream(path("input.txt")) << "not an asset";
	EXPECT_EQ(run(fmt::format("'{}' '{}'", path("input.txt").string(), path("out.glb").string())), 1);
	EXPECT_FALSE(std::filesystem::exists(path("out.glb")));
}
