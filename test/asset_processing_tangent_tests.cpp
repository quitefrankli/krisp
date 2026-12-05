#include "test_helper.hpp"

#include <asset_processing/asset_processing_error.hpp>
#include <asset_processing/tangents.hpp>

#include <gtest/gtest.h>

#include <algorithm>

TEST(AssetProcessingTangents, generates_unsplit_tangents_for_a_planar_quad)
{
	const std::vector<glm::vec3> positions = { { 0, 0, 0 }, { 1, 0, 0 }, { 1, 1, 0 }, { 0, 1, 0 } };
	const std::vector<glm::vec3> normals(4, glm::vec3(0, 0, 1));
	const std::vector<glm::vec2> texcoords = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
	const std::vector<uint32_t> indices = { 0, 1, 2, 0, 2, 3 };

	const auto remap = AssetProcessing::generate_tangents(positions, normals, texcoords, indices);

	ASSERT_EQ(remap.source_vertices.size(), 4);
	ASSERT_EQ(remap.tangents.size(), 4);
	ASSERT_EQ(remap.indices.size(), indices.size());
	for (size_t corner = 0; corner < indices.size(); ++corner)
		EXPECT_EQ(remap.source_vertices.at(remap.indices[corner]), indices[corner]);
	for (const auto& tangent : remap.tangents)
		EXPECT_TRUE(glm_equal(tangent, glm::vec4(1, 0, 0, 1)));
}

TEST(AssetProcessingTangents, rejects_out_of_range_indices)
{
	const std::vector<glm::vec3> positions(3, glm::vec3(0));
	const std::vector<glm::vec3> normals(3, glm::vec3(0, 0, 1));
	const std::vector<glm::vec2> texcoords(3, glm::vec2(0));
	const std::vector<uint32_t> indices = { 0, 1, 3 };
	EXPECT_THROW(AssetProcessing::generate_normals(positions, indices), AssetProcessingError);
	EXPECT_THROW(AssetProcessing::generate_tangents(positions, normals, texcoords, indices), AssetProcessingError);
}

TEST(AssetProcessingTangents, repairs_parallel_tangent_keeping_handedness)
{
	const glm::vec3 normal(0, 0, 1);
	const glm::vec4 parallel(0, 0, 1, -1);
	ASSERT_FALSE(AssetProcessing::is_valid_tangent(parallel, normal));

	const auto repaired = AssetProcessing::repair_tangent(parallel, normal);
	EXPECT_NEAR(glm::length(glm::vec3(repaired)), 1.0f, 1e-6f);
	EXPECT_NEAR(glm::dot(glm::vec3(repaired), normal), 0.0f, 1e-6f);
	EXPECT_EQ(repaired.w, -1.0f);
	EXPECT_TRUE(AssetProcessing::is_valid_tangent(repaired, normal));
}

TEST(AssetProcessingTangents, repair_orthogonalises_and_snaps_handedness)
{
	const glm::vec3 normal(0, 0, 1);
	const glm::vec4 skewed(2, 0, 1, 0.5f);
	ASSERT_FALSE(AssetProcessing::is_valid_tangent(skewed, normal));
	EXPECT_EQ(AssetProcessing::repair_tangent(skewed, normal), glm::vec4(1, 0, 0, 1));

	const glm::vec4 valid(0, 1, 0, -1);
	EXPECT_TRUE(AssetProcessing::is_valid_tangent(valid, normal));
	EXPECT_EQ(AssetProcessing::repair_tangent(valid, normal), valid);
	EXPECT_THROW(AssetProcessing::repair_tangent(valid, glm::vec3(0)), AssetProcessingError);
}
