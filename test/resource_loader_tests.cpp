#include "test_helper.hpp"
#include "asset_test_helper.hpp"
#include "gltf_test_writer.hpp"

#include <asset_processing/dds.hpp>
#include <asset_processing/tangents.hpp>
#include <resource_loader/resource_loader.hpp>
#include <resource_paths.hpp>
#include <utility.hpp>
#include <entity_component_system/ecs.hpp>
#include <entity_component_system/material_system.hpp>
#include <entity_component_system/mesh_system.hpp>
#include <renderable/material_factory.hpp>
#include <serialization/resource_provenance.hpp>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <meshoptimizer.h>

#include <array>
#include <cmath>
#include <cstring>
#include <fstream>
#include <numeric>

namespace
{
ECS general_loader_ecs;
}

class ResourceLoaderECS : public testing::Test
{
public:
	ResourceLoaderECS()
	{
		model = TestAssets::load_model(ecs, model_path);
	}

	glm::vec3 apply_transform(const glm::mat4& transform, const glm::vec3& v)
	{
		return glm::vec3(transform * glm::vec4(v, 1.0f));
	}

	const std::vector<Bone>& get_bones()
	{
		const auto skeleton_id = model.meshes[0].skeleton_id.value();
		const auto& skeleton = ecs.skeletons().get_skeletal_component(skeleton_id);
		return skeleton.get_bones();
	}

	// extremely simple skinned model, contains a 2x2x4 (width,depth,height) cube mesh with 5 bones
	// the bones look a bit like this, they are perfectly axis aligned
	/*
		 |
		_|_
		 |
	*/
	const std::string model_path = "simple_test_model.gltf";
	ECS ecs;
	ResourceLoader::LoadedModel model;
	glm::vec3 v1 = {0.0f, 0.0f, 0.0f};
	glm::vec3 v2 = {1.0f, 1.0f, 0.0f};
};

TEST(ResourceLoaderOwnership, skeletal_state_is_registered_in_the_supplied_ecs)
{
	ECS target;
	ECS unrelated;
	const auto model = TestAssets::load_model(
		target, "simple_test_model.gltf");
	const SkeletonID skeleton = model.meshes.front().skeleton_id.value();

	EXPECT_NO_THROW(target.skeletons().get_skeletal_component(skeleton));
	EXPECT_THROW(unrelated.skeletons().get_skeletal_component(skeleton), std::out_of_range);
}

TEST(ResourceLoaderOwnership, texture_loading_registers_with_the_supplied_material_store)
{
	ECS first;
	ECS second;
	const auto first_owner = TestAssets::fetch_texture(
		first, "texture.jpg");
	const auto second_owner = TestAssets::fetch_texture(
		second, "texture.jpg");

	EXPECT_NE(first_owner, second_owner);
	EXPECT_TRUE(first.materials().owns(first_owner));
	EXPECT_TRUE(second.materials().owns(second_owner));
	EXPECT_FALSE(first.materials().owns(second_owner));
}

namespace
{
using GltfTestWriter::GlbAsset;
using GltfTestWriter::load_glb_template;

std::string encode_base64(const std::vector<unsigned char>& bytes)
{
	constexpr std::string_view ALPHABET =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::string encoded;
	encoded.reserve((bytes.size() + 2) / 3 * 4);
	for (size_t offset = 0; offset < bytes.size(); offset += 3)
	{
		const uint32_t value = static_cast<uint32_t>(bytes[offset]) << 16
			| (offset + 1 < bytes.size() ? static_cast<uint32_t>(bytes[offset + 1]) << 8 : 0)
			| (offset + 2 < bytes.size() ? static_cast<uint32_t>(bytes[offset + 2]) : 0);
		encoded.push_back(ALPHABET[(value >> 18) & 0x3f]);
		encoded.push_back(ALPHABET[(value >> 12) & 0x3f]);
		encoded.push_back(offset + 1 < bytes.size() ? ALPHABET[(value >> 6) & 0x3f] : '=');
		encoded.push_back(offset + 2 < bytes.size() ? ALPHABET[value & 0x3f] : '=');
	}
	return encoded;
}

class GeneratedDDS
{
public:
	GeneratedDDS(
		const uint32_t width,
		const uint32_t height,
		const uint32_t mip_levels,
		const uint32_t four_cc,
		const std::optional<size_t> payload_size = std::nullopt)
	{
		static uint32_t sequence = 0;
		path = ResourcePaths::get_test_data_path()
			/ fmt::format("krisp_test_{}.dds", sequence++);
		contents.resize(128, 0);
		const auto write_u32 = [this](const size_t offset, const uint32_t value)
		{
			for (size_t byte = 0; byte < 4; ++byte)
				contents[offset + byte] = static_cast<unsigned char>(value >> (byte * 8));
		};
		write_u32(0, 0x20534444); // "DDS "
		write_u32(4, 124);
		write_u32(8, 0x000A1007);
		write_u32(12, height);
		write_u32(16, width);
		write_u32(28, mip_levels);
		write_u32(76, 32);
		write_u32(80, 0x4); // DDPF_FOURCC
		write_u32(84, four_cc);
		write_u32(108, 0x00401008);

		size_t expected_payload = 0;
		uint32_t mip_width = width;
		uint32_t mip_height = height;
		for (uint32_t mip = 0; mip < mip_levels; ++mip)
		{
			expected_payload += static_cast<size_t>((mip_width + 3) / 4)
				* static_cast<size_t>((mip_height + 3) / 4) * 16;
			mip_width = std::max(1u, mip_width / 2);
			mip_height = std::max(1u, mip_height / 2);
		}
		contents.resize(128 + payload_size.value_or(expected_payload), 0x7f);
		std::ofstream output(path, std::ios::binary);
		output.write(reinterpret_cast<const char*>(contents.data()), contents.size());
	}

	~GeneratedDDS()
	{
		std::error_code error;
		std::filesystem::remove(path, error);
	}

	std::filesystem::path path;
	std::vector<unsigned char> contents;
	std::string filename() const { return path.filename().string(); }
};

class GeneratedPng
{
public:
	explicit GeneratedPng(std::vector<unsigned char> contents) : contents(std::move(contents))
	{
		static uint32_t sequence = 0;
		path = ResourcePaths::get_test_data_path()
			/ fmt::format("krisp_test_normal_{}.png", sequence++);
		std::ofstream output(path, std::ios::binary);
		output.write(reinterpret_cast<const char*>(this->contents.data()),
			static_cast<std::streamsize>(this->contents.size()));
	}

	~GeneratedPng()
	{
		std::error_code error;
		std::filesystem::remove(path, error);
	}

	std::filesystem::path path;
	std::vector<unsigned char> contents;
	std::string filename() const { return path.filename().string(); }
};

std::vector<unsigned char> npot_normal_png()
{
	// A 5x3 image with +Z in the first fourteen texels and +X in the final corner.
	return {
		0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
		0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
		0x00, 0x00, 0x00, 0x05, 0x00, 0x00, 0x00, 0x03,
		0x08, 0x06, 0x00, 0x00, 0x00, 0x5b, 0x36, 0xc5,
		0xf8, 0x00, 0x00, 0x00, 0x13, 0x49, 0x44, 0x41,
		0x54, 0x78, 0x9c, 0x63, 0x68, 0x68, 0xf8, 0xff,
		0x1f, 0x1d, 0x33, 0x10, 0x25, 0x08, 0x22, 0x00,
		0x78, 0x75, 0x2c, 0xe3, 0xe7, 0xbc, 0xd0, 0xb2,
		0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44,
		0xae, 0x42, 0x60, 0x82,
	};
}

std::vector<unsigned char> cancelling_normal_png()
{
	// The 2x2 image alternates exactly opposite encoded vectors.
	return {
		0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a,
		0x00, 0x00, 0x00, 0x0d, 0x49, 0x48, 0x44, 0x52,
		0x00, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x02,
		0x08, 0x06, 0x00, 0x00, 0x00, 0x72, 0xb6, 0x0d,
		0x24, 0x00, 0x00, 0x00, 0x14, 0x49, 0x44, 0x41,
		0x54, 0x78, 0x9c, 0x63, 0xf8, 0xdf, 0xc0, 0xf0,
		0x9f, 0xa1, 0xfe, 0xff, 0x7f, 0x06, 0x18, 0x03,
		0x00, 0x56, 0xbf, 0x09, 0xf7, 0x59, 0xe2, 0xdc,
		0x95, 0x00, 0x00, 0x00, 0x00, 0x49, 0x45, 0x4e, 0x44,
		0xae, 0x42, 0x60, 0x82,
	};
}

void add_msft_texture_dds(
	nlohmann::json& document,
	const nlohmann::json& image,
	const bool retain_fallback = true)
{
	document["extensionsUsed"] = nlohmann::json::array({ "MSFT_texture_dds" });
	document["images"].push_back(image);
	const auto image_index = document["images"].size() - 1;
	document["textures"][0]["extensions"]["MSFT_texture_dds"] = {
		{ "source", image_index },
	};
	if (!retain_fallback)
	{
		document["textures"][0].erase("source");
		document["extensionsRequired"] = nlohmann::json::array({ "MSFT_texture_dds" });
	}
}

class GeneratedGlb
{
public:
	GeneratedGlb(const std::string_view prefix, GlbAsset asset)
	{
		static uint32_t sequence = 0;
		path = ResourcePaths::get_test_data_path()
			/ fmt::format("krisp_test_{}_{}.glb", prefix, sequence++);
		GltfTestWriter::write_glb(path, std::move(asset));
	}

	GeneratedGlb(const GeneratedGlb&) = delete;
	GeneratedGlb& operator=(const GeneratedGlb&) = delete;

	~GeneratedGlb()
	{
		std::error_code error;
		std::filesystem::remove(path, error);
	}

	std::filesystem::path path;
	std::string filename() const { return path.filename().string(); }
};

// The DDS image is the base colour texture, or the normal map when normal_map is set.
// The material slot the generated DDS texture is bound to.
enum class DdsSlot { BaseColor, Normal, Occlusion };

GeneratedGlb generate_glb_dds(const std::span<const std::byte> dds, const DdsSlot slot = DdsSlot::BaseColor)
{
	auto asset = load_glb_template("static_mesh_textured.gltf");
	auto& document = asset.document;
	document["bufferViews"].push_back({
		{ "buffer", 0 },
		{ "byteOffset", asset.append(dds.data(), dds.size()) },
		{ "byteLength", dds.size() },
	});
	add_msft_texture_dds(document, {
		{ "bufferView", document["bufferViews"].size() - 1 },
		{ "mimeType", "image/vnd-ms.dds" },
	});
	if (slot != DdsSlot::BaseColor)
	{
		auto& material = document["materials"][0];
		material[slot == DdsSlot::Normal ? "normalTexture" : "occlusionTexture"] =
			material["pbrMetallicRoughness"]["baseColorTexture"];
		material["pbrMetallicRoughness"].erase("baseColorTexture");
	}
	return GeneratedGlb("dds", std::move(asset));
}

class MutatedGltf
{
public:
	explicit MutatedGltf(
		const std::function<void(nlohmann::json&)>& mutate,
		std::string_view template_filename = "static_mesh_textured.gltf",
		const bool strip_textures = true)
	{
		static uint32_t sequence = 0;
		path = ResourcePaths::get_test_data_path()
			/ fmt::format("krisp_test_accessor_{}.gltf", sequence++);
		std::ifstream input(ResourcePaths::get_model(template_filename));
		nlohmann::json document;
		input >> document;
		if (strip_textures && template_filename == "static_mesh_textured.gltf")
			document["materials"][0]["pbrMetallicRoughness"].erase("baseColorTexture");
		mutate(document);
		std::ofstream output(path);
		output << document;
	}

	~MutatedGltf()
	{
		std::error_code error;
		std::filesystem::remove(path, error);
	}

	std::filesystem::path path;
	std::string filename() const { return path.filename().string(); }
};

GeneratedGlb generate_tangent_frame(const glm::vec3& normal, const glm::vec3& tangent)
{
	auto asset = load_glb_template("normal_mapped_authored_tangents.gltf");
	const auto write_accessor = [&asset](const size_t accessor_index, const float* values,
		const size_t component_count)
	{
		const size_t element_size = component_count * sizeof(float);
		auto* data = asset.accessor_data(accessor_index);
		const auto count = asset.document["accessors"][accessor_index]["count"].get<size_t>();
		for (size_t vertex = 0; vertex < count; ++vertex)
			std::memcpy(data + vertex * element_size, values, element_size);
	};

	const float normal_values[] = { normal.x, normal.y, normal.z };
	const float tangent_values[] = { tangent.x, tangent.y, tangent.z, 1.0f };
	write_accessor(1, normal_values, 3);
	write_accessor(4, tangent_values, 4);
	return GeneratedGlb("tangent_frame", std::move(asset));
}

class TemporaryExternalJpeg
{
public:
	TemporaryExternalJpeg()
	{
		static uint32_t sequence = 0;
		path = ResourcePaths::get_test_data_path()
			/ fmt::format("krisp_test_external_{}.jpg", sequence++);
		std::filesystem::copy_file(
			std::filesystem::path(TEST_SOURCE_DIR)/"resources/default/textures/texture.jpg",
			path,
			std::filesystem::copy_options::overwrite_existing);
	}

	~TemporaryExternalJpeg()
	{
		std::error_code error;
		std::filesystem::remove(path, error);
	}

	std::filesystem::path path;
	std::string filename() const { return path.filename().string(); }
};
}

TEST(ResourceLoaderErrors, public_load_apis_report_typed_errors)
{
	const auto missing_model = "does_not_exist.glb";
	const auto missing_texture = "does_not_exist.png";

	EXPECT_THROW(TestAssets::load_model(general_loader_ecs, missing_model), ResourceLoadError);
	EXPECT_THROW(TestAssets::fetch_texture(general_loader_ecs, missing_texture), ResourceLoadError);
	EXPECT_THROW(TestAssets::load_model(general_loader_ecs, "/tmp/model.glb"), ResourceLoadError);
	EXPECT_THROW(TestAssets::fetch_texture(general_loader_ecs, "../texture.png"), ResourceLoadError);
}

TEST(ResourceLoaderErrors, rejects_accessor_data_outside_its_buffer_view)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document["bufferViews"][0]["byteLength"] = 4;
	});
	EXPECT_THROW(TestAssets::load_model(general_loader_ecs, resource.filename()), ResourceLoadError);
}

TEST(ResourceLoaderErrors, rejects_accessor_stride_smaller_than_its_element)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document["bufferViews"][0]["byteStride"] = 4;
	});
	EXPECT_THROW(TestAssets::load_model(general_loader_ecs, resource.filename()), ResourceLoadError);
}

TEST(ResourceLoaderCoordinates, converts_static_mesh_basis)
{
	ECS ecs;
	MutatedGltf resource([](nlohmann::json&) {});
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& mesh = dynamic_cast<const ColorMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));

	ASSERT_EQ(mesh.get_vertices().size(), 3);
	EXPECT_TRUE(glm_equal(mesh.get_vertices()[0].pos, glm::vec3(0.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(mesh.get_vertices()[1].pos, glm::vec3(-1.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(mesh.get_vertices()[2].pos, glm::vec3(-0.5f, 1.0f, 0.0f)));
	EXPECT_EQ(mesh.get_indices(), (std::vector<uint32_t>{ 0, 2, 1 }));
}

TEST(ResourceLoaderCoordinates, converts_static_node_translation_and_rotation)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document["nodes"][0]["translation"] = { 2.0, 0.0, 0.0 };
		document["nodes"][0]["rotation"] = {
			0.0, 0.0, std::sin(Maths::PI / 4.0f), std::cos(Maths::PI / 4.0f) };
	});
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& transform = model.meshes[0].renderables[0].local_transform;

	EXPECT_TRUE(glm_equal(transform.get_pos(), glm::vec3(-2.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(
		transform.get_orient(), glm::angleAxis(-Maths::PI / 2.0f, Maths::forward_vec)));
}

TEST(ResourceLoaderCoordinates, converts_and_composes_nested_matrix_nodes)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document["scenes"][0]["nodes"] = { 0 };
		document["nodes"] = {
			{
				{ "children", { 1 } },
				{ "matrix", {
					0.0, 1.0, 0.0, 0.0,
					-1.0, 0.0, 0.0, 0.0,
					0.0, 0.0, 1.0, 0.0,
					2.0, 0.0, 0.0, 1.0 } }
			},
			{
				{ "mesh", 0 },
				{ "translation", { 1.0, 0.0, 0.0 } }
			}
		};
	});
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& transform = model.meshes[0].renderables[0].local_transform;

	EXPECT_TRUE(glm_equal(transform.get_pos(), glm::vec3(-2.0f, 1.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(
		transform.get_orient(), glm::angleAxis(-Maths::PI / 2.0f, Maths::forward_vec)));
}

TEST(ResourceLoaderCoordinates, converts_skinned_mesh_and_bind_pose_basis)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "gltf_basis_skinned.gltf");
	const auto& loaded_mesh = model.meshes[0];
	const auto& renderable = loaded_mesh.renderables[0];
	const auto& mesh = dynamic_cast<const SkinnedMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	const auto& bone = ecs.skeletons().get_skeletal_component(*loaded_mesh.skeleton_id).get_bones()[0];

	EXPECT_EQ(mesh.get_indices(), (std::vector<uint32_t>{ 0, 2, 1 }));
	EXPECT_TRUE(glm_equal(mesh.get_vertices()[1].pos, glm::vec3(-1.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(mesh.get_vertices()[0].normal, glm::vec3(-1.0f, 0.0f, 0.0f)));
	EXPECT_EQ(mesh.get_vertices()[0].bone_ids, glm::vec4(0.0f));
	EXPECT_EQ(mesh.get_vertices()[0].bone_weights, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
	EXPECT_TRUE(glm_equal(bone.relative_transform.get_pos(), glm::vec3(-2.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(bone.inverse_bind_pose.get_pos(), glm::vec3(-2.0f, 0.0f, 0.0f)));
}

TEST(ResourceLoaderCoordinates, converts_cubic_animation_values_and_tangents)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "gltf_basis_skinned.gltf");
	const auto loaded = TestAssets::load_animations(
		ecs, "gltf_basis_cubic_animation.gltf", *model.meshes[0].skeleton_id);
	ASSERT_EQ(loaded.animations.size(), 1);
	const auto& animation = ecs.animations().get_skeletal_animations().at(loaded.animations[0]).bone_animations[0];

	ASSERT_EQ(animation.translation_track.interpolation, BoneAnimation::Interpolation::CUBIC_SPLINE);
	ASSERT_EQ(animation.translation_track.keys.size(), 2);
	EXPECT_TRUE(glm_equal(animation.translation_track.keys[0].in_tangent, glm::vec3(-1.0f, 2.0f, 3.0f)));
	EXPECT_TRUE(glm_equal(animation.translation_track.keys[0].value, glm::vec3(-2.0f, 3.0f, 4.0f)));
	EXPECT_TRUE(glm_equal(animation.translation_track.keys[0].out_tangent, glm::vec3(-5.0f, 6.0f, 7.0f)));

	ASSERT_EQ(animation.rotation_track.interpolation, BoneAnimation::Interpolation::CUBIC_SPLINE);
	ASSERT_EQ(animation.rotation_track.keys.size(), 2);
	EXPECT_TRUE(glm_equal(animation.rotation_track.keys[0].in_tangent, glm::vec4(0.1f, -0.2f, -0.3f, 0.4f)));
	EXPECT_TRUE(glm_equal(animation.rotation_track.keys[0].out_tangent, glm::vec4(0.5f, -0.6f, -0.7f, 0.8f)));
	EXPECT_TRUE(glm_equal(
		animation.rotation_track.keys[1].value,
		glm::vec4(0.0f, 0.0f, -std::sqrt(0.5f), std::sqrt(0.5f))));
}

TEST(ResourceLoaderMaterials, imports_exact_pbr_factors)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		auto& material = document["materials"][0];
		material["name"] = "Exact factors";
		material["pbrMetallicRoughness"]["baseColorFactor"] = { 0.125, 0.25, 0.5, 0.75 };
		material["pbrMetallicRoughness"]["metallicFactor"] = 0.375;
		material["pbrMetallicRoughness"]["roughnessFactor"] = 0.625;
	}, "skinned_color.gltf");
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& owner = renderable.material_owners[0];
	const auto& material = dynamic_cast<const PbrMaterial&>(
		ecs.materials().get(owner->get_id()));
	EXPECT_TRUE(glm_equal(material.data.base_color_factor, glm::vec4(0.125f, 0.25f, 0.5f, 0.75f)));
	EXPECT_FLOAT_EQ(material.data.metallic_factor, 0.375f);
	EXPECT_FLOAT_EQ(material.data.roughness_factor, 0.625f);
	EXPECT_FLOAT_EQ(renderable.opacity, 1.0f);
}

TEST(ResourceLoaderMaterials, imports_core_alpha_sidedness_and_emissive_properties)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		auto& material = document["materials"][0];
		material["alphaMode"] = "MASK";
		material["alphaCutoff"] = 1.25;
		material["doubleSided"] = true;
		material["emissiveFactor"] = { 0.125, 0.25, 0.5 };
		material["emissiveTexture"] = { { "index", 0 } };
	}, "static_mesh_textured.gltf", false);
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& material = dynamic_cast<const PbrMaterial&>(
		renderable.material_owners.front()->get());
	EXPECT_EQ(material.properties.alpha_mode, EAlphaMode::MASK);
	EXPECT_FLOAT_EQ(material.properties.alpha_cutoff, 1.25f);
	EXPECT_TRUE(material.properties.double_sided);
	EXPECT_EQ(material.properties.emissive_factor, glm::vec3(0.125f, 0.25f, 0.5f));
	EXPECT_EQ(material.data.emissive_factor, material.properties.emissive_factor);
	ASSERT_TRUE(material.textures.emissive.has_value());
	const TextureMaterial* emissive = nullptr;
	for (const auto& owner : renderable.material_owners)
		if (owner->get_id() == material.textures.emissive->texture)
			emissive = dynamic_cast<const TextureMaterial*>(&owner->get());
	ASSERT_NE(emissive, nullptr);
	EXPECT_EQ(emissive->semantic, ETextureSemantic::COLOR);
	// Base colour and emissive read the same image as sRGB colour, so they share one texture.
	ASSERT_TRUE(material.textures.base_color.has_value());
	EXPECT_EQ(material.textures.base_color->texture, material.textures.emissive->texture);
	EXPECT_TRUE(material.has_textures());
}

TEST(ResourceLoaderMaterials, imports_blend_alpha_mode)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document["materials"][0]["alphaMode"] = "BLEND";
	});
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& material = dynamic_cast<const PbrMaterial&>(
		model.meshes[0].renderables[0].material_owners.front()->get());
	EXPECT_EQ(material.properties.alpha_mode, EAlphaMode::BLEND);
}

TEST(ResourceLoaderMaterials, primitives_without_material_use_gltf_pbr_defaults)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document.erase("materials");
		document["meshes"][0]["primitives"][0].erase("material");
	});
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& owner = model.meshes[0].renderables[0].material_owners[0];
	const auto& material = dynamic_cast<const PbrMaterial&>(
		ecs.materials().get(owner->get_id()));
	EXPECT_TRUE(glm_equal(material.data.base_color_factor, glm::vec4(1.0f)));
	EXPECT_FLOAT_EQ(material.data.metallic_factor, 1.0f);
	EXPECT_FLOAT_EQ(material.data.roughness_factor, 1.0f);
	EXPECT_EQ(material.properties.alpha_mode, EAlphaMode::OPAQUE);
	EXPECT_FLOAT_EQ(material.properties.alpha_cutoff, 0.5f);
	EXPECT_FALSE(material.properties.double_sided);
	EXPECT_EQ(material.properties.emissive_factor, glm::vec3(0.0f));
	EXPECT_FALSE(material.textures.emissive.has_value());
}

TEST(ResourceLoaderMaterials, imports_packed_occlusion_sharing_the_metallic_roughness_texture)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		auto& material = document["materials"][0];
		material["pbrMetallicRoughness"]["metallicRoughnessTexture"] = { { "index", 0 } };
		material["occlusionTexture"] = { { "index", 0 }, { "strength", 0.25 } };
	}, "static_mesh_textured.gltf", false);
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& material = dynamic_cast<const PbrMaterial&>(
		renderable.material_owners.front()->get());
	ASSERT_TRUE(material.textures.metallic_roughness.has_value());
	ASSERT_TRUE(material.textures.occlusion.has_value());
	EXPECT_EQ(material.textures.occlusion->texture, material.textures.metallic_roughness->texture);
	EXPECT_FLOAT_EQ(material.properties.occlusion_strength, 0.25f);
	EXPECT_FLOAT_EQ(material.data.occlusion_strength, 0.25f);
	EXPECT_NE(material.data.texture_flags & SDS::PBR_OCCLUSION_TEXTURE, 0u);
	// Base colour (sRGB) and the shared ORM texture (linear): two textures, each retained once.
	EXPECT_EQ(renderable.material_owners.size(), 3u);
}

TEST(ResourceLoaderMaterials, rejects_unsupported_reachable_material_features_with_material_context)
{
	using Mutation = std::function<void(nlohmann::json&)>;
	const std::vector<std::pair<std::string, Mutation>> cases{
		{ "occlusionTexture.strength", [](auto& material) {
			material["occlusionTexture"] = { { "index", 0 }, { "strength", 1.5 } }; } },
		{ "emissiveFactor", [](auto& material) { material["emissiveFactor"] = { 0.0, 1.1, 0.0 }; } },
		{ "alphaCutoff", [](auto& material) { material["alphaCutoff"] = -0.1; } },
		{ "KHR_materials_specular", [](auto& material) {
			material["extensions"]["KHR_materials_specular"] = { { "specularFactor", 0.5 } }; } },
		{ "metallicFactor outside", [](auto& material) {
			material["pbrMetallicRoughness"]["metallicFactor"] = 1.1; } },
	};

	for (const auto& [feature, mutate] : cases)
	{
		SCOPED_TRACE(feature);
		MutatedGltf resource([&](nlohmann::json& document)
		{
			auto& material = document["materials"][0];
			material["name"] = "Unsupported material";
			mutate(material);
			const auto extensions = material.value("extensions", nlohmann::json::object());
			for (const auto& [extension, value] : extensions.items())
				document["extensionsUsed"].push_back(extension);
		});
		try
		{
			ECS ecs;
			(void)TestAssets::load_model(ecs, resource.filename());
			FAIL() << "Expected ResourceLoadError";
		}
		catch (const ResourceLoadError& error)
		{
			const std::string message(error.what());
			EXPECT_NE(message.find("Unsupported material"), std::string::npos);
			EXPECT_NE(message.find(feature), std::string::npos);
		}
	}
}

TEST(ResourceLoaderMaterials, warns_for_unsupported_unused_material_declarations)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		document["materials"].push_back({
			{ "name", "Unused extension material" },
			{ "extensions", { { "KHR_materials_specular", { { "specularFactor", 0.5 } } } } },
		});
		document["extensionsUsed"].push_back("KHR_materials_specular");
	});
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	ASSERT_EQ(model.warnings.size(), 1);
	EXPECT_NE(model.warnings.front().message.find("Unused extension material"), std::string::npos);
	EXPECT_NE(model.warnings.front().message.find("KHR_materials_specular"), std::string::npos);

	ResourceLoader::LoadOptions strict;
	strict.strict = true;
	EXPECT_THROW(TestAssets::load_model_document(ecs, resource.filename(), strict), ResourceLoadError);
}

// test loading .gltf file with bones into std::vector<Bone>
TEST_F(ResourceLoaderECS, load_bones)
{
	ASSERT_EQ(model.meshes.size(), 1);
	ASSERT_EQ(model.meshes[0].renderables.size(), 1);
	const auto& renderable = model.meshes[0].renderables[0];
	ASSERT_EQ(renderable.pipeline_render_type, ERenderType::SKINNED_COLOR);
	const auto skeleton_id = model.meshes[0].skeleton_id.value();
	const auto& skeleton = ecs.skeletons().get_skeletal_component(skeleton_id);
	ASSERT_EQ(skeleton.get_bones().size(), 5);
}

TEST_F(ResourceLoaderECS, model_import_reuses_compatible_target_skeleton)
{
	const SkeletonID target = model.meshes.front().skeleton_id.value();
	const auto skeleton_count = ecs.skeletons().get_skeleton_ids().size();
	ResourceLoader::LoadOptions options;
	options.target_skeleton = target;
	const auto accessory = TestAssets::load_model(ecs, model_path, options);

	ASSERT_FALSE(accessory.meshes.empty());
	EXPECT_EQ(ecs.skeletons().get_skeleton_ids().size(), skeleton_count);
	for (const auto& mesh : accessory.meshes)
		EXPECT_EQ(mesh.skeleton_id, target);
}

TEST_F(ResourceLoaderECS, model_import_rejects_incompatible_target_skeleton)
{
	auto incompatible_bones = get_bones();
	incompatible_bones.front().name = "incompatible";
	const SkeletonID target = ecs.skeletons().add_skeleton(incompatible_bones);
	ResourceLoader::LoadOptions options;
	options.target_skeleton = target;

	EXPECT_THROW(TestAssets::load_model(ecs, model_path, options), ResourceLoadError);
}

TEST_F(ResourceLoaderECS, model_import_rejects_target_with_different_inverse_bind_pose)
{
	auto incompatible_bones = get_bones();
	incompatible_bones.front().inverse_bind_pose.set_pos({ 1.0f, 0.0f, 0.0f });
	const SkeletonID target = ecs.skeletons().add_skeleton(incompatible_bones);
	ResourceLoader::LoadOptions options;
	options.target_skeleton = target;

	EXPECT_THROW(TestAssets::load_model(ecs, model_path, options), ResourceLoadError);
}

TEST_F(ResourceLoaderECS, model_import_remaps_joint_indices_to_target_order)
{
	const auto& source_bones = get_bones();
	const std::vector<size_t> new_to_old{ 2, 1, 0, 3, 4 };
	std::vector<size_t> old_to_new(source_bones.size());
	std::vector<Bone> reordered_bones;
	reordered_bones.reserve(source_bones.size());
	for (size_t new_index = 0; new_index < new_to_old.size(); ++new_index)
	{
		old_to_new[new_to_old[new_index]] = new_index;
		reordered_bones.push_back(source_bones[new_to_old[new_index]]);
	}
	for (auto& bone : reordered_bones)
		if (bone.parent_node != Bone::NO_PARENT)
			bone.parent_node = old_to_new[bone.parent_node];
	const SkeletonID target = ecs.skeletons().add_skeleton(reordered_bones);

	ResourceLoader::LoadOptions options;
	options.target_skeleton = target;
	const auto accessory = TestAssets::load_model(ecs, model_path, options);
	const auto& source_mesh = dynamic_cast<const SkinnedMesh&>(
		ecs.meshes().get(model.meshes.front().renderables.front().get_mesh_id()));
	const auto& remapped_mesh = dynamic_cast<const SkinnedMesh&>(
		ecs.meshes().get(accessory.meshes.front().renderables.front().get_mesh_id()));

	ASSERT_EQ(remapped_mesh.get_vertices().size(), source_mesh.get_vertices().size());
	for (size_t vertex = 0; vertex < source_mesh.get_vertices().size(); ++vertex)
		for (size_t influence = 0; influence < 4; ++influence)
		{
			const auto old_index = static_cast<size_t>(
				source_mesh.get_vertices()[vertex].bone_ids[influence]);
			EXPECT_EQ(remapped_mesh.get_vertices()[vertex].bone_ids[influence], old_to_new[old_index]);
		}
}

TEST_F(ResourceLoaderECS, bone_relative_transforms)
{
	// root bone
	ASSERT_TRUE(glm_equal(get_bones()[0].relative_transform.get_mat4(), Maths::identity_mat));

	// mid bone
	ASSERT_TRUE(glm_equal(
		get_bones()[1].relative_transform.get_mat4(),
		glm::translate(Maths::identity_mat, Maths::up_vec)));

	// tip bone
	ASSERT_TRUE(glm_equal(
		get_bones()[2].relative_transform.get_mat4(),
		glm::translate(Maths::identity_mat, Maths::up_vec)));

	// right bone
	ASSERT_TRUE(glm_equal(get_bones()[3].relative_transform.get_pos(), Maths::up_vec));
	ASSERT_TRUE(glm_equal(get_bones()[3].relative_transform.get_scale(), Maths::identity_vec));
	ASSERT_TRUE(glm_equal(
		get_bones()[3].relative_transform.get_orient(),
		glm::angleAxis(-Maths::PI / 2.0f, Maths::forward_vec)));

	// left bone
	ASSERT_TRUE(glm_equal(get_bones()[4].relative_transform.get_pos(), Maths::up_vec));
	ASSERT_TRUE(glm_equal(get_bones()[4].relative_transform.get_scale(), Maths::identity_vec));
	ASSERT_TRUE(glm_equal(
		get_bones()[4].relative_transform.get_orient(),
		Maths::zRot90));
}

TEST_F(ResourceLoaderECS, model_load_ignores_animations)
{
	EXPECT_TRUE(ecs.animations().get_skeletal_animations().empty());
	EXPECT_TRUE(std::ranges::any_of(model.warnings, [](const auto& warning)
	{
		return warning.message.find("animations were ignored") != std::string::npos;
	}));

	ResourceLoader::LoadOptions strict_options;
	strict_options.strict = true;
	ECS strict_ecs;
	EXPECT_THROW(TestAssets::load_model_document(strict_ecs, model_path, strict_options), ResourceLoadError);
}

TEST_F(ResourceLoaderECS, explicitly_loaded_animations_preserve_tracks)
{
	const auto loaded = TestAssets::load_animations(ecs, model_path, model.meshes[0].skeleton_id.value());
	ASSERT_EQ(loaded.animations.size(), 1);
	std::vector<BoneAnimation> bone_animations =
		ecs.animations().get_skeletal_animations().at(loaded.animations[0]).bone_animations;
	ASSERT_EQ(bone_animations.size(), 5);
	ASSERT_EQ(
		bone_animations[0].translation_track.interpolation,
		BoneAnimation::Interpolation::STEP);
	// check animation scale is never modified
	for (const auto& bone_animation : bone_animations)
	{
		ASSERT_TRUE(glm_equal(bone_animation.base_transform.get_scale(), Maths::identity_vec));
		for (const auto& key : bone_animation.scale_track.keys)
			ASSERT_TRUE(glm_equal(key.value, Maths::identity_vec));
	}

	// check positions preserve the base pose and per-channel values
	const auto pos_checker = [](const BoneAnimation& animation, const glm::vec3& expected_pos)
	{
		if (!glm_equal(animation.base_transform.get_pos(), expected_pos))
			return false;
		for (const auto& key : animation.translation_track.keys)
			if (!glm_equal(key.value, expected_pos))
				return false;
		return true;
	};

	const auto key_quat = [](const BoneAnimation::TrackKey<glm::vec4>& key)
	{
		return glm::quat(key.value.w, key.value.x, key.value.y, key.value.z);
	};

	// check rotations preserve the base pose and per-channel values
	const auto quat_checker = [](const BoneAnimation& animation, const glm::quat& expected_quat)
	{
		if (!glm_equal(animation.base_transform.get_orient(), expected_quat))
			return false;
		for (const auto& key : animation.rotation_track.keys)
			if (!glm_equal(glm::quat(key.value.w, key.value.x, key.value.y, key.value.z), expected_quat))
				return false;
		return true;
	};

	// root bone
	ASSERT_TRUE(pos_checker(bone_animations[0], Maths::zero_vec));
	ASSERT_TRUE(quat_checker(bone_animations[0], Maths::identity_quat));

	// mid bone
	ASSERT_TRUE(pos_checker(bone_animations[1], Maths::up_vec));
	ASSERT_EQ(bone_animations[1].rotation_track.keys.size(), 4);
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[1].rotation_track.keys[0]), Maths::identity_quat));
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[1].rotation_track.keys[1]),
		glm::angleAxis(-Maths::PI/4.0f, Maths::forward_vec)));
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[1].rotation_track.keys[2]),
		glm::angleAxis(Maths::PI/4.0f, Maths::forward_vec)));
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[1].rotation_track.keys[3]), Maths::identity_quat));

	// tip bone
	ASSERT_TRUE(pos_checker(bone_animations[2], Maths::up_vec));
	ASSERT_EQ(bone_animations[2].rotation_track.keys.size(), 4);
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[2].rotation_track.keys[0]), Maths::identity_quat));
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[2].rotation_track.keys[1]),
		glm::angleAxis(-Maths::PI/8.0f, Maths::forward_vec)));
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[2].rotation_track.keys[2]),
		glm::angleAxis(Maths::PI/8.0f, Maths::forward_vec)));
	ASSERT_TRUE(glm_equal(key_quat(bone_animations[2].rotation_track.keys[3]), Maths::identity_quat));

	// right bone
	ASSERT_TRUE(pos_checker(bone_animations[3], Maths::up_vec));
	ASSERT_TRUE(quat_checker(
		bone_animations[3], glm::angleAxis(-Maths::PI / 2.0f, Maths::forward_vec)));

	// left bone
	ASSERT_TRUE(pos_checker(bone_animations[4], Maths::up_vec));
	ASSERT_TRUE(quat_checker(bone_animations[4], Maths::zRot90));
}

TEST_F(ResourceLoaderECS, standalone_animation_file_remaps_reordered_joints_by_name)
{
	const auto skeleton_id = model.meshes[0].skeleton_id.value();
	const auto path = "standalone_animation.gltf";
	const size_t animations_before = ecs.animations().get_skeletal_animations().size();
	const auto loaded = TestAssets::load_animations(ecs, path, skeleton_id);
	ASSERT_EQ(loaded.animations.size(), 2);
	EXPECT_EQ(ecs.animations().get_skeletal_animations().size(), animations_before + 2);

	const AnimationID root_move = loaded.animations[0];
	const AnimationID mid_turn = loaded.animations[1];
	for (const auto id : loaded.animations)
	{
		const auto& animation = ecs.animations().get_skeletal_animations().at(id);
		EXPECT_EQ(animation.source, "standalone_animation.gltf");
		EXPECT_TRUE(ecs.animations().is_animation_compatible(skeleton_id, id));
	}

	const auto& root_animation = ecs.animations().get_skeletal_animations().at(root_move);
	ASSERT_EQ(root_animation.bone_animations[0].translation_track.keys.size(), 2);
	EXPECT_TRUE(glm_equal(
		root_animation.bone_animations[0].translation_track.keys.back().value,
		glm::vec3(-2.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(root_animation.bone_animations[1].translation_track.keys.empty());

	const auto& mid_animation = ecs.animations().get_skeletal_animations().at(mid_turn);
	EXPECT_EQ(
		mid_animation.bone_animations[1].rotation_track.interpolation,
		BoneAnimation::Interpolation::STEP);
	EXPECT_TRUE(mid_animation.bone_animations[0].rotation_track.keys.empty());
	ASSERT_EQ(mid_animation.bone_animations[1].rotation_track.keys.size(), 2);
	const auto& rotation = mid_animation.bone_animations[1].rotation_track.keys.back().value;
	EXPECT_TRUE(glm_equal(
		glm::quat(rotation.w, rotation.x, rotation.y, rotation.z),
		glm::angleAxis(-Maths::PI / 2.0f, Maths::forward_vec)));

	const auto reloaded = TestAssets::load_animations(ecs, path, skeleton_id);
	ASSERT_EQ(reloaded.animations.size(), 2);
	EXPECT_EQ(reloaded.animations[0], loaded.animations[0]);
	EXPECT_EQ(ecs.animations().get_skeletal_animations().size(), animations_before + 2);
}

TEST_F(ResourceLoaderECS, standalone_animation_rejects_incompatible_or_incomplete_rigs_atomically)
{
	const auto valid_skeleton = model.meshes[0].skeleton_id.value();
	const auto animation_path = "standalone_animation.gltf";
	const size_t animations_before = ecs.animations().get_skeletal_animations().size();

	auto incompatible_bones = get_bones();
	incompatible_bones[1].parent_node = Bone::NO_PARENT;
	const auto incompatible_skeleton = ecs.skeletons().add_skeleton(incompatible_bones);
	EXPECT_THROW(TestAssets::load_animations(ecs, animation_path, incompatible_skeleton), ResourceLoadError);

	auto duplicate_bones = get_bones();
	duplicate_bones[1].name = duplicate_bones[0].name;
	const auto duplicate_skeleton = ecs.skeletons().add_skeleton(duplicate_bones);
	EXPECT_THROW(TestAssets::load_animations(ecs, animation_path, duplicate_skeleton), ResourceLoadError);

	EXPECT_THROW(TestAssets::load_animations(ecs,
		"standalone_animation_no_skin.gltf", valid_skeleton), ResourceLoadError);
	EXPECT_THROW(TestAssets::load_animations(ecs,
		"standalone_animation_no_clips.gltf", valid_skeleton), ResourceLoadError);
	EXPECT_EQ(ecs.animations().get_skeletal_animations().size(), animations_before);
}

TEST_F(ResourceLoaderECS, animation_playback_validates_rigs_and_replaces_active_clip)
{
	const auto skeleton_id = model.meshes[0].skeleton_id.value();
	const auto loaded = TestAssets::load_animations(ecs,
		"standalone_animation.gltf", skeleton_id);
	ASSERT_EQ(loaded.animations.size(), 2);
	const AnimationID root_move = loaded.animations[0];
	const AnimationID mid_turn = loaded.animations[1];

	ecs.animations().play_animation(skeleton_id, root_move, true);
	ASSERT_TRUE(ecs.animations().get_animation_playback(skeleton_id));
	EXPECT_EQ(ecs.animations().get_animation_playback(skeleton_id)->animation_id, root_move);
	EXPECT_TRUE(ecs.animations().get_animation_playback(skeleton_id)->looping);
	ecs.process(0.5f);
	EXPECT_FLOAT_EQ(ecs.animations().get_animation_playback(skeleton_id)->elapsed_secs, 0.5f);
	EXPECT_FLOAT_EQ(ecs.animations().get_animation_playback(skeleton_id)->duration_secs, 1.0f);
	EXPECT_TRUE(glm_equal(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos(),
		glm::vec3(-1.0f, 0.0f, 0.0f)));

	ecs.animations().set_animation_paused(skeleton_id, true);
	EXPECT_TRUE(ecs.animations().get_animation_playback(skeleton_id)->paused);
	ecs.animations().seek_animation(skeleton_id, 0.25f);
	EXPECT_FLOAT_EQ(ecs.animations().get_animation_playback(skeleton_id)->elapsed_secs, 0.25f);
	EXPECT_NEAR(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos().x,
		-0.5f, 0.0001f);
	ecs.animations().seek_animation(skeleton_id, -1.0f);
	EXPECT_FLOAT_EQ(ecs.animations().get_animation_playback(skeleton_id)->elapsed_secs, 0.0f);
	ecs.animations().seek_animation(skeleton_id, 2.0f);
	EXPECT_FLOAT_EQ(ecs.animations().get_animation_playback(skeleton_id)->elapsed_secs, 1.0f);
	ecs.animations().seek_animation(skeleton_id, 0.5f);
	ecs.process(0.25f);
	EXPECT_TRUE(glm_equal(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos(),
		glm::vec3(-1.0f, 0.0f, 0.0f)));
	ecs.animations().step_animation(skeleton_id, 1.0f / 30.0f);
	const float stepped_forward =
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos().x;
	EXPECT_LT(stepped_forward, -1.0f);
	ecs.animations().step_animation(skeleton_id, -1.0f / 30.0f);
	EXPECT_NEAR(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos().x,
		-1.0f, 0.0001f);

	ecs.animations().set_animation_looping(skeleton_id, false);
	ecs.animations().set_animation_paused(skeleton_id, false);
	ecs.process(1.0f);
	EXPECT_TRUE(glm_equal(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos(),
		Maths::zero_vec));

	ecs.animations().play_animation(skeleton_id, root_move);
	ecs.process(0.5f);
	ecs.animations().stop_animation(skeleton_id);
	EXPECT_FALSE(ecs.animations().get_animation_playback(skeleton_id));
	EXPECT_TRUE(glm_equal(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos(),
		Maths::zero_vec));
	ecs.process(0.5f);
	EXPECT_TRUE(glm_equal(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos(),
		Maths::zero_vec));

	ecs.animations().play_animation(skeleton_id, mid_turn);
	EXPECT_TRUE(glm_equal(
		ecs.skeletons().get_skeletal_component(skeleton_id).get_bones()[0].relative_transform.get_pos(),
		Maths::zero_vec));

	auto incompatible_bones = get_bones();
	incompatible_bones[0].name = "different-root";
	const auto incompatible_skeleton = ecs.skeletons().add_skeleton(incompatible_bones);
	EXPECT_FALSE(ecs.animations().play_animation(incompatible_skeleton, root_move));
	ecs.process(2.0f);
}

TEST(BoneAnimationInterpolation, step_holds_and_cubic_spline_uses_tangents)
{
	BoneAnimation animation;
	animation.animation_start_secs = 0.0f;
	animation.animation_end_secs = 1.0f;
	animation.base_transform.set_scale(glm::vec3(1.0f));
	animation.translation_track.interpolation = BoneAnimation::Interpolation::CUBIC_SPLINE;
	animation.translation_track.keys = {
		{ 0.0f, glm::vec3(0.0f), glm::vec3(0.0f), glm::vec3(2.0f, 0.0f, 0.0f) },
		{ 1.0f, glm::vec3(2.0f, 0.0f, 0.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
	};
	animation.scale_track.interpolation = BoneAnimation::Interpolation::STEP;
	animation.scale_track.keys = {
		{ 0.0f, glm::vec3(1.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
		{ 1.0f, glm::vec3(3.0f), glm::vec3(0.0f), glm::vec3(0.0f) },
	};

	Maths::Transform result;
	ASSERT_TRUE(animation.get_transform(0.5f, result));
	EXPECT_TRUE(glm_equal(result.get_pos(), glm::vec3(1.25f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(result.get_scale(), glm::vec3(1.0f)));

	ASSERT_TRUE(animation.get_transform(1.0f, result));
	EXPECT_TRUE(glm_equal(result.get_pos(), glm::vec3(2.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(result.get_scale(), glm::vec3(3.0f)));
}

TEST(ResourceLoaderTextures, fetch_same_texture_path_twice_registers_independent_materials)
{
	const std::string texture_path = "texture.jpg";

	const auto first = TestAssets::fetch_texture(general_loader_ecs, texture_path);
	const auto second = TestAssets::fetch_texture(general_loader_ecs, texture_path);

	ASSERT_NE(first, second);
	EXPECT_EQ(first.use_count(), 1);
	EXPECT_EQ(second.use_count(), 1);
	EXPECT_EQ(dynamic_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(first->get_id())).source, texture_path);
	EXPECT_EQ(dynamic_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(second->get_id())).source, texture_path);
}

TEST(ResourceLoaderTextures, loads_texture_variants_by_semantic)
{
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS dds(4, 4, 1, DXT5);
	const auto texture_path = dds.filename();
	auto base_color = TestAssets::fetch_texture(general_loader_ecs,
		texture_path, ETextureSemantic::COLOR);
	const auto normal = TestAssets::fetch_texture(general_loader_ecs,
		texture_path, ETextureSemantic::NORMAL);
	EXPECT_NE(base_color->get_id(), normal->get_id());
	EXPECT_EQ(dynamic_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(base_color->get_id())).semantic,
		ETextureSemantic::COLOR);
	EXPECT_EQ(dynamic_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(normal->get_id())).semantic,
		ETextureSemantic::NORMAL);

	const MaterialID released = base_color->get_id();
	base_color.reset();
	EXPECT_FALSE(general_loader_ecs.materials().contains(released));
	const auto reloaded = TestAssets::fetch_texture(general_loader_ecs,
		texture_path, ETextureSemantic::COLOR);
	EXPECT_NE(reloaded->get_id(), released);
	EXPECT_EQ(reloaded.use_count(), 1);
}

TEST(ResourceLoaderTextures, generates_normal_mips_for_standalone_images)
{
	GeneratedPng image(npot_normal_png());
	const auto material = TestAssets::fetch_texture(
		general_loader_ecs, image.filename(), ETextureSemantic::NORMAL);
	const auto& loaded = static_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(material->get_id()));

	EXPECT_EQ(loaded.width, 5);
	EXPECT_EQ(loaded.height, 3);
	ASSERT_EQ(loaded.mip_sizes, (std::vector<size_t>{ 60, 8, 4 }));
	EXPECT_EQ(loaded.data_len,
		std::accumulate(loaded.mip_sizes.begin(), loaded.mip_sizes.end(), size_t{ 0 }));
	ASSERT_NE(loaded.data, nullptr);
	const size_t final_mip_offset = loaded.data_len - loaded.mip_sizes.back();
	const auto* final_pixel = reinterpret_cast<const unsigned char*>(loaded.data->get() + final_mip_offset);
	EXPECT_GE(final_pixel[0], 131);
	EXPECT_EQ(final_pixel[2], 255);
}

TEST(ResourceLoaderTextures, uses_positive_z_for_cancelling_normal_mips)
{
	GeneratedPng image(cancelling_normal_png());
	const auto material = TestAssets::fetch_texture(
		general_loader_ecs, image.filename(), ETextureSemantic::NORMAL);
	const auto& loaded = static_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(material->get_id()));
	ASSERT_EQ(loaded.mip_sizes, (std::vector<size_t>{ 16, 4 }));
	ASSERT_NE(loaded.data, nullptr);
	const auto* final_pixel = reinterpret_cast<const unsigned char*>(
		loaded.data->get() + loaded.data_len - loaded.mip_sizes.back());
	EXPECT_GE(final_pixel[0], 127);
	EXPECT_LE(final_pixel[0], 128);
	EXPECT_GE(final_pixel[1], 127);
	EXPECT_LE(final_pixel[1], 128);
	EXPECT_EQ(final_pixel[2], 255);
}

TEST(ResourceLoaderTextures, loads_generated_bc3_dds_with_complete_mip_chain)
{
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS dds(8, 8, 4, DXT5);
	const auto material = TestAssets::fetch_texture(general_loader_ecs, dds.filename());
	const auto& loaded = static_cast<const TextureMaterial&>(
		general_loader_ecs.materials().get(material->get_id()));

	EXPECT_EQ(loaded.width, 8);
	EXPECT_EQ(loaded.height, 8);
	EXPECT_EQ(loaded.channels, 4);
	EXPECT_EQ(loaded.format, ETextureFormat::BC3);
	EXPECT_EQ(loaded.data_len, 112);
	EXPECT_EQ(loaded.mip_sizes, (std::vector<size_t>{ 64, 16, 16, 16 }));
	ASSERT_NE(loaded.data, nullptr);
	EXPECT_EQ(std::to_integer<unsigned char>(*loaded.data->get()), 0x7f);
}

TEST(ResourceLoaderTextures, rejects_unsupported_or_truncated_dds_files)
{
	constexpr uint32_t DXT1 = 0x31545844;
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS unsupported(4, 4, 1, DXT1);
	GeneratedDDS truncated(8, 8, 4, DXT5, 111);

	EXPECT_THROW(TestAssets::fetch_texture(general_loader_ecs, unsupported.filename()), ResourceLoadError);
	EXPECT_THROW(TestAssets::fetch_texture(general_loader_ecs, truncated.filename()), ResourceLoadError);
}

namespace
{
const PbrMaterial* find_pbr_material(const Renderable& renderable)
{
	for (const auto& owner : renderable.material_owners)
		if (const auto* material = dynamic_cast<const PbrMaterial*>(&owner->get()))
			return material;
	return nullptr;
}

const TextureMaterial* find_texture_material(
	const Renderable& renderable,
	const ETextureSemantic semantic)
{
	for (const auto& owner : renderable.material_owners)
		if (const auto* material = dynamic_cast<const TextureMaterial*>(&owner->get());
			material && material->semantic == semantic)
			return material;
	return nullptr;
}
}

TEST(ResourceLoaderTexturedPbr, imports_external_msft_texture_dds_with_authored_mips)
{
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS dds(8, 8, 4, DXT5);
	MutatedGltf resource([&](nlohmann::json& document)
	{
		add_msft_texture_dds(document, { { "uri", dds.filename() } });
		document["samplers"] = nlohmann::json::array({ {
			{ "magFilter", 9729 }, { "minFilter", 9985 },
			{ "wrapS", 10497 }, { "wrapT", 10497 },
		} });
		document["textures"][0]["sampler"] = 0;
	}, "static_mesh_textured.gltf", false);

	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto* texture = find_texture_material(renderable, ETextureSemantic::COLOR);
	const auto* pbr = find_pbr_material(renderable);
	ASSERT_NE(texture, nullptr);
	ASSERT_NE(pbr, nullptr);
	ASSERT_TRUE(pbr->textures.base_color.has_value());
	EXPECT_EQ(texture->format, ETextureFormat::BC3);
	EXPECT_EQ(texture->source, dds.filename());
	EXPECT_EQ(texture->mip_sizes, (std::vector<size_t>{ 64, 16, 16, 16 }));
	EXPECT_EQ(pbr->textures.base_color->sampler, PbrMaterial::TextureSampler::repeat(
		PbrMaterial::TextureSampler::MipmapMode::NEAREST));
}

TEST(ResourceLoaderTexturedPbr, imports_required_data_uri_msft_texture_dds_without_fallback)
{
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS dds(4, 4, 3, DXT5);
	const auto uri = "data:application/octet-stream;base64," + encode_base64(dds.contents);
	MutatedGltf resource([&](nlohmann::json& document)
	{
		add_msft_texture_dds(document, { { "uri", uri } }, false);
		document["samplers"] = nlohmann::json::array({ {
			{ "magFilter", 9729 }, { "minFilter", 9987 },
			{ "wrapS", 33071 }, { "wrapT", 33071 },
		} });
		document["textures"][0]["sampler"] = 0;
	}, "static_mesh_textured.gltf", false);

	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto* texture = find_texture_material(renderable, ETextureSemantic::COLOR);
	const auto* pbr = find_pbr_material(renderable);
	ASSERT_NE(texture, nullptr);
	ASSERT_NE(pbr, nullptr);
	ASSERT_TRUE(pbr->textures.base_color.has_value());
	EXPECT_EQ(texture->format, ETextureFormat::BC3);
	EXPECT_EQ(texture->mip_sizes, (std::vector<size_t>{ 16, 16, 16 }));
	EXPECT_EQ(pbr->textures.base_color->sampler,
		PbrMaterial::TextureSampler::clamp_to_edge());
}

TEST(ResourceLoaderTexturedPbr, imports_glb_buffer_view_msft_texture_dds)
{
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS dds(4, 4, 3, DXT5);
	const auto resource = generate_glb_dds(std::as_bytes(std::span(dds.contents)));

	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto* texture = find_texture_material(
		model.meshes[0].renderables[0], ETextureSemantic::COLOR);
	ASSERT_NE(texture, nullptr);
	EXPECT_EQ(texture->format, ETextureFormat::BC3);
	EXPECT_EQ(texture->mip_sizes, (std::vector<size_t>{ 16, 16, 16 }));
}

TEST(ResourceLoaderTexturedPbr, imports_dx10_and_ati2_bc5_normal_maps)
{
	const std::vector<std::vector<std::byte>> levels(3, std::vector<std::byte>(16));
	const auto dx10 = AssetProcessing::write_dds(AssetProcessing::DdsFormat::BC5, 4, 4, levels);
	const GeneratedDDS ati2(4, 4, 3, 0x32495441); // "ATI2"
	for (const auto dds : { std::span<const std::byte>(dx10), std::as_bytes(std::span(ati2.contents)) })
	{
		const auto resource = generate_glb_dds(dds, DdsSlot::Normal);
		ECS ecs;
		const auto model = TestAssets::load_model(ecs, resource.filename());
		const auto* texture = find_texture_material(
			model.meshes[0].renderables[0], ETextureSemantic::NORMAL);
		ASSERT_NE(texture, nullptr);
		EXPECT_EQ(texture->format, ETextureFormat::BC5);
		EXPECT_EQ(texture->mip_sizes, (std::vector<size_t>{ 16, 16, 16 }));
	}
}

TEST(ResourceLoaderTexturedPbr, rejects_bc5_base_color_naming_material_and_slot)
{
	const GeneratedDDS ati2(4, 4, 1, 0x32495441); // "ATI2"
	const auto resource = generate_glb_dds(std::as_bytes(std::span(ati2.contents)));
	try
	{
		ECS ecs;
		(void)TestAssets::load_model(ecs, resource.filename());
		FAIL() << "Expected ResourceLoadError";
	}
	catch (const ResourceLoadError& error)
	{
		const std::string message(error.what());
		EXPECT_NE(message.find("BC5"), std::string::npos) << message;
		EXPECT_NE(message.find("material 0"), std::string::npos) << message;
		EXPECT_NE(message.find("baseColorTexture"), std::string::npos) << message;
	}
}

TEST(ResourceLoaderTexturedPbr, imports_bc4_occlusion_maps_with_mips)
{
	const std::vector<std::vector<std::byte>> levels(3, std::vector<std::byte>(8));
	const auto dx10 = AssetProcessing::write_dds(AssetProcessing::DdsFormat::BC4, 4, 4, levels);
	const auto resource = generate_glb_dds(dx10, DdsSlot::Occlusion);
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto* texture = find_texture_material(model.meshes[0].renderables[0], ETextureSemantic::LINEAR);
	const auto* pbr = find_pbr_material(model.meshes[0].renderables[0]);
	ASSERT_NE(texture, nullptr);
	ASSERT_NE(pbr, nullptr);
	ASSERT_TRUE(pbr->textures.occlusion.has_value());
	EXPECT_EQ(pbr->textures.occlusion->texture, texture->get_id());
	EXPECT_EQ(texture->format, ETextureFormat::BC4);
	EXPECT_EQ(texture->mip_sizes, (std::vector<size_t>{ 8, 8, 8 }));
}

TEST(ResourceLoaderTexturedPbr, rejects_bc4_base_color_naming_material_and_slot)
{
	const std::vector<std::vector<std::byte>> levels(1, std::vector<std::byte>(8));
	const auto resource = generate_glb_dds(
		AssetProcessing::write_dds(AssetProcessing::DdsFormat::BC4, 4, 4, levels));
	try
	{
		ECS ecs;
		(void)TestAssets::load_model(ecs, resource.filename());
		FAIL() << "Expected ResourceLoadError";
	}
	catch (const ResourceLoadError& error)
	{
		const std::string message(error.what());
		EXPECT_NE(message.find("BC4"), std::string::npos) << message;
		EXPECT_NE(message.find("material 0"), std::string::npos) << message;
		EXPECT_NE(message.find("baseColorTexture"), std::string::npos) << message;
	}
}

TEST(ResourceLoaderGeometry, imports_meshopt_compressed_and_quantized_geometry)
{
	auto asset = load_glb_template("static_mesh_textured.gltf");
	auto& document = asset.document;
	const auto floats = [&asset](const size_t accessor, const size_t components)
	{
		const auto* data = reinterpret_cast<const float*>(asset.accessor_data(accessor));
		return std::vector<float>(
			data, data + components * asset.document["accessors"][accessor]["count"].get<size_t>());
	};
	const auto positions = floats(0, 3);
	const auto normals = floats(1, 3);
	const auto uvs = floats(2, 2);
	const size_t vertex_count = positions.size() / 3;
	const auto* source_indices = reinterpret_cast<const uint16_t*>(asset.accessor_data(3));
	const std::vector<unsigned int> indices(
		source_indices, source_indices + document["accessors"][3]["count"].get<size_t>());

	// Compressed views decode into a data-less fallback buffer, per EXT_meshopt_compression.
	document["buffers"].push_back({
		{ "byteLength", 0 },
		{ "extensions", { { "EXT_meshopt_compression", { { "fallback", true } } } } },
	});
	const auto add_compressed_view = [&](const std::vector<unsigned char>& encoded, const size_t stride,
		const size_t count, const std::string& mode, const std::string& filter = "NONE")
	{
		auto& fallback_length = document["buffers"][1]["byteLength"];
		nlohmann::json view = {
			{ "buffer", 1 },
			{ "byteOffset", fallback_length.get<size_t>() },
			{ "byteLength", stride * count },
			{ "extensions", { { "EXT_meshopt_compression", {
				{ "buffer", 0 },
				{ "byteOffset", asset.append(encoded.data(), encoded.size()) },
				{ "byteLength", encoded.size() },
				{ "byteStride", stride },
				{ "count", count },
				{ "mode", mode },
				{ "filter", filter },
			} } } },
		};
		if (mode == "ATTRIBUTES")
			view["byteStride"] = stride;
		fallback_length = (fallback_length.get<size_t>() + stride * count + 3) & ~size_t(3);
		document["bufferViews"].push_back(std::move(view));
		return document["bufferViews"].size() - 1;
	};
	const auto encode_vertices = [vertex_count](const void* data, const size_t stride)
	{
		std::vector<unsigned char> encoded(meshopt_encodeVertexBufferBound(vertex_count, stride));
		encoded.resize(meshopt_encodeVertexBuffer(encoded.data(), encoded.size(), data, vertex_count, stride));
		return encoded;
	};

	std::vector<unsigned char> encoded_indices(meshopt_encodeIndexBufferBound(indices.size(), vertex_count));
	encoded_indices.resize(meshopt_encodeIndexBuffer(
		encoded_indices.data(), encoded_indices.size(), indices.data(), indices.size()));
	document["accessors"][3]["bufferView"] =
		add_compressed_view(encoded_indices, sizeof(uint16_t), indices.size(), "TRIANGLES");

	document["accessors"][0]["bufferView"] =
		add_compressed_view(encode_vertices(positions.data(), 12), 12, vertex_count, "ATTRIBUTES");

	std::vector<float> padded_normals;
	for (size_t vertex = 0; vertex < vertex_count; ++vertex)
		padded_normals.insert(padded_normals.end(),
			{ normals[vertex * 3], normals[vertex * 3 + 1], normals[vertex * 3 + 2], 0.0f });
	std::vector<int8_t> octahedral(vertex_count * 4);
	meshopt_encodeFilterOct(octahedral.data(), vertex_count, 4, 8, padded_normals.data());
	document["accessors"][1]["bufferView"] = add_compressed_view(
		encode_vertices(octahedral.data(), 4), 4, vertex_count, "ATTRIBUTES", "OCTAHEDRAL");
	document["accessors"][1]["componentType"] = 5120; // BYTE
	document["accessors"][1]["normalized"] = true;

	std::vector<uint16_t> quantized_uvs;
	for (const float uv : uvs)
		quantized_uvs.push_back(static_cast<uint16_t>(meshopt_quantizeUnorm(uv, 16)));
	document["bufferViews"].push_back({
		{ "buffer", 0 },
		{ "byteOffset", asset.append(quantized_uvs.data(), quantized_uvs.size() * sizeof(uint16_t)) },
		{ "byteLength", quantized_uvs.size() * sizeof(uint16_t) },
	});
	document["accessors"][2]["bufferView"] = document["bufferViews"].size() - 1;
	document["accessors"][2]["componentType"] = 5123; // UNSIGNED_SHORT
	document["accessors"][2]["normalized"] = true;

	for (const auto* key : { "extensionsUsed", "extensionsRequired" })
	{
		document[key].push_back("EXT_meshopt_compression");
		document[key].push_back("KHR_mesh_quantization");
	}
	const GeneratedGlb compressed("meshopt", std::move(asset));

	ECS ecs;
	const auto mesh_of = [&ecs](const ResourceLoader::LoadedModel& model) -> const TexMesh&
	{
		return dynamic_cast<const TexMesh&>(
			ecs.meshes().get(model.meshes.at(0).renderables.at(0).mesh_owner->get_id()));
	};
	const auto source_model = TestAssets::load_model(ecs, "static_mesh_textured.gltf");
	const auto compressed_model = TestAssets::load_model(ecs, compressed.filename());
	const auto& source = mesh_of(source_model);
	const auto& decoded = mesh_of(compressed_model);
	EXPECT_EQ(decoded.get_indices(), source.get_indices());
	ASSERT_EQ(decoded.get_vertices().size(), source.get_vertices().size());
	for (size_t vertex = 0; vertex < source.get_vertices().size(); ++vertex)
	{
		SCOPED_TRACE(vertex);
		const auto& expected = source.get_vertices()[vertex];
		const auto& actual = decoded.get_vertices()[vertex];
		for (int axis = 0; axis < 3; ++axis)
		{
			EXPECT_FLOAT_EQ(actual.pos[axis], expected.pos[axis]);
			EXPECT_NEAR(actual.normal[axis], expected.normal[axis], 0.02f);
		}
		for (int axis = 0; axis < 2; ++axis)
			EXPECT_NEAR(actual.texCoord[axis], expected.texCoord[axis], 1.0f / 65535.0f);
	}
}

TEST(ResourceLoaderTexturedPbr, rejects_invalid_msft_texture_dds_declarations)
{
	constexpr uint32_t DXT5 = 0x35545844;
	GeneratedDDS dds(4, 4, 1, DXT5);
	MutatedGltf missing_used([&](nlohmann::json& document)
	{
		add_msft_texture_dds(document, { { "uri", dds.filename() } });
		document.erase("extensionsUsed");
	}, "static_mesh_textured.gltf", false);
	MutatedGltf missing_required([&](nlohmann::json& document)
	{
		add_msft_texture_dds(document, { { "uri", dds.filename() } }, false);
		document.erase("extensionsRequired");
	}, "static_mesh_textured.gltf", false);

	ECS ecs;
	EXPECT_THROW(TestAssets::load_model(ecs, missing_used.filename()), ResourceLoadError);
	EXPECT_THROW(TestAssets::load_model(ecs, missing_required.filename()), ResourceLoadError);
}

TEST(ResourceLoaderTexturedPbr, imports_static_buffer_view_png_and_texcoord_zero)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "static_mesh_textured.gltf");
	ASSERT_EQ(model.meshes.size(), 1);
	ASSERT_EQ(model.meshes[0].renderables.size(), 1);
	const auto& renderable = model.meshes[0].renderables[0];
	EXPECT_EQ(renderable.pipeline_render_type, ERenderType::STANDARD);
	const auto* pbr = find_pbr_material(renderable);
	ASSERT_NE(pbr, nullptr);
	const auto* base_color = find_texture_material(renderable, ETextureSemantic::COLOR);
	ASSERT_NE(base_color, nullptr);
	ASSERT_TRUE(pbr->textures.base_color.has_value());
	EXPECT_EQ(pbr->textures.base_color->texture, base_color->get_id());
	EXPECT_FALSE(pbr->textures.metallic_roughness.has_value());
	EXPECT_FALSE(pbr->textures.normal.has_value());
	EXPECT_EQ(base_color->width, 2u);
	EXPECT_EQ(base_color->height, 2u);
	const auto& mesh = dynamic_cast<const TexMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	ASSERT_EQ(mesh.get_vertices().size(), 3);
	EXPECT_EQ(mesh.get_vertices()[0].texCoord, glm::vec2(0.0f, 0.0f));
	EXPECT_EQ(mesh.get_vertices()[1].texCoord, glm::vec2(1.0f, 0.0f));
	EXPECT_EQ(mesh.get_vertices()[2].texCoord, glm::vec2(0.5f, 1.0f));
}

TEST(ResourceLoaderTexturedPbr, imports_all_optional_maps_factors_normal_scale_and_clamp_sampler)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		auto& pbr = document["materials"][0]["pbrMetallicRoughness"];
		pbr["baseColorFactor"] = { 0.125, 0.25, 0.5, 0.75 };
		pbr["metallicFactor"] = 0.375;
		pbr["roughnessFactor"] = 0.625;
		pbr["metallicRoughnessTexture"] = { { "index", 0 } };
		document["samplers"] = nlohmann::json::array({ {
			{ "magFilter", 9729 }, { "minFilter", 9729 },
			{ "wrapS", 33071 }, { "wrapT", 33071 },
		} });
		for (auto& texture : document["textures"])
			texture["sampler"] = 0;
	}, "normal_mapped_authored_tangents.gltf", false);
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto* pbr = find_pbr_material(renderable);
	ASSERT_NE(pbr, nullptr);
	EXPECT_TRUE(glm_equal(pbr->data.base_color_factor, glm::vec4(0.125f, 0.25f, 0.5f, 0.75f)));
	EXPECT_FLOAT_EQ(pbr->data.metallic_factor, 0.375f);
	EXPECT_FLOAT_EQ(pbr->data.roughness_factor, 0.625f);
	EXPECT_FLOAT_EQ(pbr->data.normal_scale, 0.5f);
	const auto* base_color = find_texture_material(renderable, ETextureSemantic::COLOR);
	const auto* metallic_roughness = find_texture_material(
		renderable, ETextureSemantic::LINEAR);
	const auto* normal = find_texture_material(renderable, ETextureSemantic::NORMAL);
	ASSERT_NE(base_color, nullptr);
	ASSERT_NE(metallic_roughness, nullptr);
	ASSERT_NE(normal, nullptr);
	ASSERT_TRUE(pbr->textures.base_color.has_value());
	ASSERT_TRUE(pbr->textures.metallic_roughness.has_value());
	ASSERT_TRUE(pbr->textures.normal.has_value());
	EXPECT_EQ(pbr->textures.base_color->texture, base_color->get_id());
	EXPECT_EQ(pbr->textures.metallic_roughness->texture, metallic_roughness->get_id());
	EXPECT_EQ(pbr->textures.normal->texture, normal->get_id());
	const auto sampler = PbrMaterial::TextureSampler::clamp_to_edge(
		PbrMaterial::TextureSampler::MipmapMode::NONE);
	EXPECT_EQ(pbr->textures.base_color->sampler, sampler);
	EXPECT_EQ(pbr->textures.metallic_roughness->sampler, sampler);
	EXPECT_EQ(pbr->textures.normal->sampler, sampler);
}

TEST(ResourceLoaderTexturedPbr, imports_exact_gltf_minification_and_magnification_filters)
{
	using FilterMode = PbrMaterial::TextureSampler::FilterMode;
	using MipmapMode = PbrMaterial::TextureSampler::MipmapMode;
	struct FilterCase
	{
		int gltf_min_filter;
		FilterMode min_filter;
		MipmapMode mipmap_mode;
	};
	const std::array cases{
		FilterCase{ 9728, FilterMode::NEAREST, MipmapMode::NONE },
		FilterCase{ 9729, FilterMode::LINEAR, MipmapMode::NONE },
		FilterCase{ 9984, FilterMode::NEAREST, MipmapMode::NEAREST },
		FilterCase{ 9985, FilterMode::LINEAR, MipmapMode::NEAREST },
		FilterCase{ 9986, FilterMode::NEAREST, MipmapMode::LINEAR },
		FilterCase{ 9987, FilterMode::LINEAR, MipmapMode::LINEAR },
	};
	for (const auto& test_case : cases)
	{
		MutatedGltf resource([&](nlohmann::json& document)
		{
			document["samplers"] = nlohmann::json::array({ {
				{ "magFilter", 9728 }, { "minFilter", test_case.gltf_min_filter },
				{ "wrapS", 10497 }, { "wrapT", 10497 },
			} });
			document["textures"][0]["sampler"] = 0;
		}, "static_mesh_textured.gltf", false);
		ECS ecs;
		const auto model = TestAssets::load_model(ecs, resource.filename());
		const auto* pbr = find_pbr_material(model.meshes[0].renderables[0]);
		ASSERT_NE(pbr, nullptr);
		ASSERT_TRUE(pbr->textures.base_color.has_value());
		const auto sampler = pbr->textures.base_color->sampler;
		EXPECT_EQ(sampler.mag_filter, FilterMode::NEAREST);
		EXPECT_EQ(sampler.min_filter, test_case.min_filter);
		EXPECT_EQ(sampler.mipmap_mode, test_case.mipmap_mode);
	}
}

TEST(ResourceLoaderTexturedPbr, imports_external_jpeg_uri)
{
	TemporaryExternalJpeg image;
	MutatedGltf resource([&](nlohmann::json& document)
	{
		document["images"][0] = { { "uri", image.filename() } };
	}, "static_mesh_textured.gltf", false);
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto* texture = find_texture_material(
		model.meshes[0].renderables[0], ETextureSemantic::COLOR);
	ASSERT_NE(texture, nullptr);
	EXPECT_GT(texture->width, 0u);
	EXPECT_GT(texture->height, 0u);
}

TEST(ResourceLoaderTexturedPbr, rejects_nonzero_texcoord_and_missing_texcoord_zero)
{
	MutatedGltf nonzero([](nlohmann::json& document)
	{
		document["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"]["texCoord"] = 1;
	}, "static_mesh_textured.gltf", false);
	ECS ecs;
	EXPECT_THROW(TestAssets::load_model(ecs, nonzero.filename()), ResourceLoadError);

	MutatedGltf missing([](nlohmann::json& document)
	{
		document["meshes"][0]["primitives"][0]["attributes"].erase("TEXCOORD_0");
	}, "static_mesh_textured.gltf", false);
	EXPECT_THROW(TestAssets::load_model(ecs, missing.filename()), ResourceLoadError);
}

TEST(ResourceLoaderTexturedPbr, rejects_invalid_texture_image_references)
{
	using Mutation = std::function<void(nlohmann::json&)>;
	const std::vector<Mutation> cases{
		[](auto& document) {
			document["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"]["index"] = 9; },
		[](auto& document) { document["textures"][0]["source"] = 9; },
	};
	for (const auto& mutate : cases)
	{
		MutatedGltf resource(mutate, "static_mesh_textured.gltf", false);
		ECS ecs;
		EXPECT_THROW(TestAssets::load_model(ecs, resource.filename()), ResourceLoadError);
	}
}

TEST(ResourceLoaderTexturedPbr, rejects_unsupported_sampler_wrap_modes)
{
	using Mutation = std::function<void(nlohmann::json&)>;
	const std::vector<Mutation> cases{
		[](auto& document) { document["samplers"][0]["wrapS"] = 33648; }, // MIRRORED_REPEAT
		[](auto& document) { document["samplers"][0]["wrapS"] = 33071; }, // unequal S/T
	};
	for (const auto& mutate : cases)
	{
		MutatedGltf resource([&](nlohmann::json& document)
		{
			document["samplers"] = nlohmann::json::array({ {
				{ "magFilter", 9729 }, { "minFilter", 9729 },
				{ "wrapS", 10497 }, { "wrapT", 10497 },
			} });
			document["textures"][0]["sampler"] = 0;
			mutate(document);
		}, "static_mesh_textured.gltf", false);
		ECS ecs;
		EXPECT_THROW(TestAssets::load_model(ecs, resource.filename()), ResourceLoadError);
	}
}

TEST(ResourceLoaderTexturedPbr, accepts_normal_map_without_base_color_map)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "normal_map_without_base_color.gltf");
	const auto& renderable = model.meshes[0].renderables[0];
	EXPECT_EQ(renderable.pipeline_render_type, ERenderType::STANDARD);
	const auto* pbr = find_pbr_material(renderable);
	ASSERT_NE(pbr, nullptr);
	EXPECT_EQ(find_texture_material(renderable, ETextureSemantic::COLOR), nullptr);
	const auto* normal = find_texture_material(renderable, ETextureSemantic::NORMAL);
	ASSERT_NE(normal, nullptr);
	EXPECT_FALSE(pbr->textures.base_color.has_value());
	ASSERT_TRUE(pbr->textures.normal.has_value());
	EXPECT_EQ(pbr->textures.normal->texture, normal->get_id());
}

TEST(ResourceLoaderTexturedPbr, generates_normal_mips_for_decoded_gltf_images)
{
	const auto image = npot_normal_png();
	MutatedGltf resource([&image](nlohmann::json& document)
	{
		document["materials"][0]["normalTexture"] = { { "index", 0 } };
		document["images"][0] = {
			{ "uri", "data:image/png;base64," + encode_base64(image) },
		};
	}, "static_mesh_textured.gltf", false);

	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto* normal = find_texture_material(renderable, ETextureSemantic::NORMAL);
	const auto* base_color = find_texture_material(renderable, ETextureSemantic::COLOR);
	ASSERT_NE(normal, nullptr);
	ASSERT_NE(base_color, nullptr);
	EXPECT_EQ(base_color->mip_sizes, (std::vector<size_t>{ 60 }));
	EXPECT_EQ(normal->width, 5);
	EXPECT_EQ(normal->height, 3);
	ASSERT_EQ(normal->mip_sizes, (std::vector<size_t>{ 60, 8, 4 }));
	ASSERT_NE(normal->data, nullptr);
	EXPECT_EQ(std::memcmp(base_color->data->get(), normal->data->get(), 60), 0);
	const auto* final_pixel = reinterpret_cast<const unsigned char*>(
		normal->data->get() + normal->data_len - normal->mip_sizes.back());
	const auto decode_channel = [final_pixel](const size_t channel)
	{
		return static_cast<float>(final_pixel[channel]) / 127.5f - 1.0f;
	};
	const float normal_length = std::sqrt(
		decode_channel(0) * decode_channel(0)
		+ decode_channel(1) * decode_channel(1)
		+ decode_channel(2) * decode_channel(2));
	EXPECT_NEAR(normal_length, 1.0f, 0.015f);
	EXPECT_GE(final_pixel[0], 131);
	EXPECT_EQ(final_pixel[2], 255);
}

TEST(ResourceLoaderTexturedPbr, preserves_authored_tangents)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "normal_mapped_authored_tangents.gltf");
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& mesh = dynamic_cast<const TexMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	for (const auto& vertex : mesh.get_vertices())
		EXPECT_TRUE(glm_equal(vertex.tangent, glm::vec4(-1.0f, 0.0f, 0.0f, -1.0f)));
}

TEST(ResourceLoaderTexturedPbr, validates_authored_tangents_after_basis_conversion)
{
	const float component = std::sqrt(0.5f);
	const auto resource = generate_tangent_frame(
		{ component, -component, 0.0f }, { component, component, 0.0f });
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& mesh = dynamic_cast<const TexMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	ASSERT_EQ(mesh.get_vertices().size(), 3);
	for (const auto& vertex : mesh.get_vertices())
	{
		EXPECT_TRUE(glm_equal(vertex.normal, glm::vec3(-component, -component, 0.0f)));
		EXPECT_TRUE(glm_equal(vertex.tangent,
			glm::vec4(-component, component, 0.0f, -1.0f)));
		EXPECT_NEAR(glm::dot(vertex.normal, glm::vec3(vertex.tangent)), 0.0f, 0.001f);
	}
}

TEST(ResourceLoaderTexturedPbr, rejects_authored_tangents_parallel_to_source_normals)
{
	const float component = std::sqrt(0.5f);
	const auto resource = generate_tangent_frame(
		{ component, -component, 0.0f }, { component, -component, 0.0f });
	ECS ecs;
	EXPECT_THROW(TestAssets::load_model(ecs, resource.filename()), ResourceLoadError);
}

TEST(ResourceLoaderTexturedPbr, generates_missing_mikktspace_tangents)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "normal_mapped_missing_tangents.gltf");
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& mesh = dynamic_cast<const TexMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	for (const auto& vertex : mesh.get_vertices())
	{
		EXPECT_NEAR(glm::length(glm::vec3(vertex.tangent)), 1.0f, 0.001f);
		EXPECT_NEAR(glm::dot(glm::vec3(vertex.tangent), vertex.normal), 0.0f, 0.001f);
		EXPECT_TRUE(glm_equal(vertex.tangent, glm::vec4(-1.0f, 0.0f, 0.0f, -1.0f)));
	}
	ASSERT_EQ(model.warnings.size(), 1);
	EXPECT_NE(model.warnings.front().message.find("generated missing tangents"), std::string::npos);
}

TEST(ResourceLoaderTexturedPbr, rejects_invalid_or_required_but_missing_authored_tangents)
{
	ECS ecs;
	EXPECT_THROW(
		TestAssets::load_model(ecs, "normal_mapped_invalid_tangents.gltf"),
		ResourceLoadError);
	ResourceLoader::LoadOptions no_generation;
	no_generation.generate_missing_tangents = false;
	EXPECT_THROW(
		TestAssets::load_model_document(
			ecs, "normal_mapped_missing_tangents.gltf", no_generation),
		ResourceLoadError);
}

TEST(ResourceLoaderTexturedPbr, imports_skinned_data_uri_png_and_tangents)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "skinned_normal_mapped.gltf");
	ASSERT_EQ(model.meshes.size(), 1);
	ASSERT_TRUE(model.meshes[0].skeleton_id.has_value());
	const auto& renderable = model.meshes[0].renderables[0];
	EXPECT_EQ(renderable.pipeline_render_type, ERenderType::SKINNED);
	EXPECT_NE(find_texture_material(renderable, ETextureSemantic::COLOR), nullptr);
	EXPECT_NE(find_texture_material(renderable, ETextureSemantic::NORMAL), nullptr);
	const auto& mesh = dynamic_cast<const SkinnedMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	ASSERT_EQ(mesh.get_vertices().size(), 3);
	for (const auto& vertex : mesh.get_vertices())
		EXPECT_TRUE(glm_equal(vertex.tangent, glm::vec4(-1.0f, 0.0f, 0.0f, -1.0f)));
}

TEST(ResourceLoaderTexturedPbr, generates_skinned_tangents_without_changing_skin_weights)
{
	ECS ecs;
	const auto model = TestAssets::load_model(
		ecs, "skinned_normal_mapped_missing_tangents.gltf");
	const auto& renderable = model.meshes[0].renderables[0];
	const auto& mesh = dynamic_cast<const SkinnedMesh&>(
		ecs.meshes().get(renderable.mesh_owner->get_id()));
	ASSERT_FALSE(mesh.get_vertices().empty());
	for (const auto& vertex : mesh.get_vertices())
	{
		EXPECT_NEAR(glm::length(glm::vec3(vertex.tangent)), 1.0f, 0.001f);
		EXPECT_EQ(vertex.bone_ids, glm::vec4(0.0f));
		EXPECT_EQ(vertex.bone_weights, glm::vec4(1.0f, 0.0f, 0.0f, 0.0f));
	}
}

TEST(ResourceLoaderTexturedPbr, shares_imported_material_resources_across_primitives)
{
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, "normal_mapped_shared_material.gltf");
	ASSERT_EQ(model.meshes[0].renderables.size(), 2);
	const auto& first = model.meshes[0].renderables[0];
	const auto& second = model.meshes[0].renderables[1];
	ASSERT_EQ(first.material_owners.size(), second.material_owners.size());
	ASSERT_GE(first.material_owners.size(), 3);
	for (size_t index = 0; index < first.material_owners.size(); ++index)
		EXPECT_EQ(first.material_owners[index], second.material_owners[index]);
}

TEST(ResourceLoaderTexturedPbr, shares_semantically_compatible_texture_across_distinct_materials)
{
	MutatedGltf resource([](nlohmann::json& document)
	{
		auto second = document["materials"][0];
		second["pbrMetallicRoughness"]["roughnessFactor"] = 0.25;
		document["materials"].push_back(std::move(second));
		document["meshes"][0]["primitives"][1]["material"] = 1;
	}, "static_mesh_textured_shared_material.gltf", false);
	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	ASSERT_EQ(model.meshes[0].renderables.size(), 2);
	const auto& first = model.meshes[0].renderables[0];
	const auto& second = model.meshes[0].renderables[1];
	const auto* first_pbr = find_pbr_material(first);
	const auto* second_pbr = find_pbr_material(second);
	ASSERT_NE(first_pbr, nullptr);
	ASSERT_NE(second_pbr, nullptr);
	EXPECT_NE(first_pbr->get_id(), second_pbr->get_id());
	const auto* first_texture = find_texture_material(first, ETextureSemantic::COLOR);
	const auto* second_texture = find_texture_material(second, ETextureSemantic::COLOR);
	ASSERT_NE(first_texture, nullptr);
	ASSERT_NE(second_texture, nullptr);
	EXPECT_EQ(first_texture->get_id(), second_texture->get_id());
	ASSERT_TRUE(first_pbr->textures.base_color.has_value());
	ASSERT_TRUE(second_pbr->textures.base_color.has_value());
	EXPECT_EQ(first_pbr->textures.base_color->texture, first_texture->get_id());
	EXPECT_EQ(second_pbr->textures.base_color->texture, second_texture->get_id());
}

TEST(ResourceLoaderSkinnedColor, imports_pbr_material_without_texture_upload)
{
	const auto path = "skinned_color.gltf";
	const auto model = TestAssets::load_model(general_loader_ecs, path);
	ASSERT_EQ(model.meshes.size(), 1);
	ASSERT_EQ(model.meshes[0].renderables.size(), 1);
	const auto& renderable = model.meshes[0].renderables[0];
	EXPECT_EQ(renderable.pipeline_render_type, ERenderType::SKINNED_COLOR);
	EXPECT_TRUE(model.meshes[0].skeleton_id.has_value());
	ASSERT_EQ(renderable.material_owners.size(), 1);
	const auto* material = dynamic_cast<const PbrMaterial*>(
		&general_loader_ecs.materials().get(renderable.material_owners[0]->get_id()));
	ASSERT_NE(material, nullptr);
	EXPECT_TRUE(glm_equal(material->data.base_color_factor, glm::vec4(0.25f, 0.5f, 0.75f, 1.0f)));
	EXPECT_FLOAT_EQ(material->data.metallic_factor, 0.0f);
	EXPECT_FLOAT_EQ(material->data.roughness_factor, 0.5f);
	EXPECT_NE(dynamic_cast<const SkinnedMesh*>(&general_loader_ecs.meshes().get(renderable.mesh_owner->get_id())), nullptr);
}

TEST(ResourceLoaderSkinning, rejects_more_than_four_bone_influences_per_vertex)
{
	const auto path = "skinned_too_many_influences.gltf";
	try
	{
		TestAssets::load_model(general_loader_ecs, path);
		FAIL() << "Expected ResourceLoadError";
	}
	catch (const ResourceLoadError& error)
	{
		EXPECT_NE(std::string(error.what()).find("maximum of 4 bone influences"), std::string::npos);
	}
}

TEST(ResourceLoaderStaticMesh, two_meshes_with_two_renderables_each)
{
	const auto model_path = "multi_mesh_multi_primitive.gltf";
	const auto model = TestAssets::load_model(general_loader_ecs, model_path);

	ASSERT_EQ(model.meshes.size(), 2);
	ASSERT_EQ(model.meshes[0].renderables.size(), 2);
	ASSERT_EQ(model.meshes[1].renderables.size(), 2);
	for (const auto& mesh : model.meshes)
	{
		for (const auto& renderable : mesh.renderables)
		{
			ASSERT_EQ(renderable.pipeline_render_type, ERenderType::COLOR);
			ASSERT_FALSE(mesh.skeleton_id.has_value());
			ASSERT_EQ(renderable.material_owners.size(), 1);
			const auto& material = general_loader_ecs.materials().get(renderable.material_owners[0]->get_id());
			ASSERT_NE(dynamic_cast<const PbrMaterial*>(&material), nullptr);
		}
	}
}

TEST(ResourceLoaderVariants, scene_nodes_create_distinct_mesh_instances)
{
	const auto model = TestAssets::load_model(general_loader_ecs, "import_variants.gltf");

	ASSERT_EQ(model.meshes.size(), 2);
	EXPECT_EQ(model.meshes[0].name, "Right instance");
	EXPECT_EQ(model.meshes[1].name, "Left instance");
	ASSERT_EQ(model.meshes[0].renderables.size(), 1);
	ASSERT_EQ(model.meshes[1].renderables.size(), 1);
	EXPECT_EQ(model.meshes[0].renderables[0].name, "Right instance");
	EXPECT_EQ(model.meshes[1].renderables[0].name, "Left instance");
	EXPECT_TRUE(glm_equal(
		model.meshes[0].renderables[0].local_transform.get_pos(),
		glm::vec3(-3.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(
		model.meshes[1].renderables[0].local_transform.get_pos(),
		glm::vec3(1.0f, 2.0f, 0.0f)));
}

TEST(ResourceLoaderVariants, explicit_scene_selection_uses_requested_scene)
{
	ResourceLoader::LoadOptions options;
	options.scene_index = 1;
	const auto model = TestAssets::load_model(general_loader_ecs, "import_variants.gltf", options);

	ASSERT_EQ(model.meshes.size(), 1);
	EXPECT_EQ(model.meshes[0].name, "Alternate scene mesh");
	EXPECT_EQ(model.meshes[0].source_node, 2);
	ASSERT_EQ(model.meshes[0].renderables.size(), 1);
	EXPECT_TRUE(glm_equal(
		model.meshes[0].renderables[0].local_transform.get_pos(),
		glm::vec3(0.0f, 4.0f, 0.0f)));
}

TEST(ResourceLoaderVariants, generates_normals_for_non_indexed_interleaved_triangle_strip)
{
	const auto model = TestAssets::load_model(general_loader_ecs, "import_variants.gltf");

	ASSERT_EQ(model.meshes[0].renderables.size(), 1);
	const auto& mesh = general_loader_ecs.meshes().get(model.meshes[0].renderables[0].mesh_owner->get_id());
	EXPECT_EQ(mesh.get_num_unique_vertices(), 4);
	EXPECT_EQ(mesh.get_indices(), (std::vector<uint32_t>{ 0, 2, 1, 2, 3, 1 }));
	ASSERT_EQ(model.warnings.size(), 4);
}

TEST(ResourceLoaderVariants, non_triangle_conversion_can_be_disabled)
{
	ResourceLoader::LoadOptions options;
	options.allow_non_triangle_primitives = false;
	EXPECT_THROW(
		TestAssets::load_model_document(general_loader_ecs, "import_variants.gltf", options),
		ResourceLoadError);
}

TEST(ResourceLoaderVariants, strict_mode_turns_import_warnings_into_errors)
{
	ResourceLoader::LoadOptions options;
	options.strict = true;
	EXPECT_THROW(
		TestAssets::load_model_document(general_loader_ecs, "import_variants.gltf", options),
		ResourceLoadError);
}

TEST(ResourceLoaderTexturedPbr, generates_frames_in_gltf_space_before_basis_conversion)
{
	const auto [positions, texcoords, indices] = GltfTestWriter::mirrored_grid();
	auto asset = load_glb_template("normal_mapped_missing_tangents.gltf");
	asset.replace_accessor(0, positions, 5126);
	asset.replace_accessor(2, texcoords, 5126);
	asset.replace_accessor(3, indices, 5125);
	asset.document["meshes"][0]["primitives"][0]["attributes"].erase("NORMAL");
	const GeneratedGlb resource("gltf_space_frames", std::move(asset));

	ECS ecs;
	const auto model = TestAssets::load_model(ecs, resource.filename());
	const auto& mesh = dynamic_cast<const TexMesh&>(
		ecs.meshes().get(model.meshes[0].renderables[0].mesh_owner->get_id()));

	auto normals = AssetProcessing::generate_normals(positions, indices);
	for (auto& normal : normals)
		normal = glm::normalize(normal);
	const auto expected = AssetProcessing::generate_tangents(positions, normals, texcoords, indices);
	ASSERT_GT(expected.source_vertices.size(), positions.size());
	const auto& vertices = mesh.get_vertices();
	ASSERT_EQ(vertices.size(), expected.source_vertices.size());
	const auto reflect_x = [](auto value)
	{
		value.x = -value.x;
		return value;
	};
	for (size_t vertex = 0; vertex < vertices.size(); ++vertex)
	{
		const auto source = expected.source_vertices[vertex];
		const auto& tangent = expected.tangents[vertex];
		EXPECT_EQ(vertices[vertex].pos, reflect_x(positions[source]));
		EXPECT_EQ(vertices[vertex].normal, reflect_x(normals[source]));
		EXPECT_EQ(vertices[vertex].texCoord, texcoords[source]);
		EXPECT_EQ(vertices[vertex].tangent, glm::vec4(-tangent.x, tangent.y, tangent.z, -tangent.w));
	}
	auto expected_indices = expected.indices;
	for (size_t corner = 0; corner < expected_indices.size(); corner += 3)
		std::swap(expected_indices[corner + 1], expected_indices[corner + 2]);
	EXPECT_EQ(mesh.get_indices(), expected_indices);
}
