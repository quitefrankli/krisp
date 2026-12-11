#include "graphics_engine/gpu_resource_references.hpp"
#include "identifications.hpp"

#include <gtest/gtest.h>


TEST(GpuResourceReferences, frees_only_after_the_last_user_is_released)
{
	GpuResourceReferences<MeshID> references;
	const MeshID id(7);
	references.acquire(id);
	references.acquire(id);

	EXPECT_FALSE(references.release(id));
	const auto generation = references.release(id);
	ASSERT_TRUE(generation);
	EXPECT_TRUE(references.take_if_unused(id, *generation));
	EXPECT_THROW(references.release(id), std::logic_error);
}

TEST(GpuResourceReferences, reuse_of_an_id_cancels_an_earlier_retirement)
{
	GpuResourceReferences<MeshID> references;
	const MeshID id(7);
	references.acquire(id);
	const auto first_retirement = references.release(id);
	ASSERT_TRUE(first_retirement);

	// The same content is instantiated again before the retirement completes.
	references.acquire(id);
	EXPECT_FALSE(references.take_if_unused(id, *first_retirement));

	const auto second_retirement = references.release(id);
	ASSERT_TRUE(second_retirement);
	EXPECT_FALSE(references.take_if_unused(id, *first_retirement));
	EXPECT_TRUE(references.take_if_unused(id, *second_retirement));
}
