#include <graphics_engine/resource_manager/graphics_buffer.hpp>

#include <gtest/gtest.h>

#include <utility>


class GraphicsBufferFixture : public testing::Test
{
public:
    GraphicsBufferFixture() :
		buffer1(nullptr, nullptr, nullptr, buffer_size_1),
		buffer2(nullptr, nullptr, nullptr, buffer_size_2, alignment)
    {
    }

	const uint32_t buffer_size_1 = 100;
	const uint32_t buffer_size_2 = 100;
	const uint32_t alignment = 4;
	GraphicsBuffer buffer1;
	GraphicsBuffer buffer2;
};

TEST_F(GraphicsBufferFixture, partially_fill_buffer)
{
	uint32_t id = 0;
	ASSERT_EQ(buffer1.reserve_slot(id++, 10), 0);
	ASSERT_EQ(buffer1.reserve_slot(id++, 30), 10);
	ASSERT_EQ(buffer1.reserve_slot(id++, 30), 40);

	ASSERT_EQ(buffer1.get_offset(0), 0);
	ASSERT_EQ(buffer1.get_offset(1), 10);
	ASSERT_EQ(buffer1.get_offset(2), 40);

	buffer1.free_slot(0);
	buffer1.free_slot(1);
	buffer1.free_slot(2);

	EXPECT_THROW(buffer1.get_offset(0), std::runtime_error);
	EXPECT_THROW(buffer1.get_offset(1), std::runtime_error);
	EXPECT_THROW(buffer1.get_offset(2), std::runtime_error);
}

TEST_F(GraphicsBufferFixture, overfill_buffer)
{
	uint32_t id = 0;
	ASSERT_EQ(buffer1.reserve_slot(id++, 10), 0);
	ASSERT_EQ(buffer1.reserve_slot(id++, 90), 10);

	ASSERT_EQ(buffer1.get_offset(0), 0);
	ASSERT_EQ(buffer1.get_offset(1), 10);

	EXPECT_THROW(buffer1.reserve_slot(id++, 90), std::runtime_error);
}

TEST_F(GraphicsBufferFixture, preserves_64_bit_slot_ids)
{
	const GraphicsBuffer::SlotID low_id = 7;
	const GraphicsBuffer::SlotID high_id = (GraphicsBuffer::SlotID{1} << 32) + low_id;

	EXPECT_EQ(buffer1.reserve_slot(low_id, 10), 0);
	EXPECT_EQ(buffer1.reserve_slot(high_id, 10), 10);
	EXPECT_EQ(buffer1.get_offset(low_id), 0);
	EXPECT_EQ(buffer1.get_offset(high_id), 10);
}

TEST_F(GraphicsBufferFixture, move_assignment_preserves_slot_accounting)
{
	GraphicsBuffer source(nullptr, nullptr, nullptr, 64, alignment);
	source.reserve_slot(42, 9);
	buffer1.reserve_slot(7, 20);

	buffer1 = std::move(source);

	EXPECT_EQ(buffer1.get_capacity(), 64);
	EXPECT_EQ(buffer1.get_filled_capacity(), 12);
	EXPECT_EQ(buffer1.get_offset(42), 0);
	EXPECT_EQ(buffer1.reserve_slot(43, 4), 12);
	EXPECT_EQ(buffer1.get_filled_capacity(), 16);
	EXPECT_EQ(source.get_capacity(), 0);
	EXPECT_EQ(source.get_filled_capacity(), 0);
}

TEST_F(GraphicsBufferFixture, buffer_simple_defragmentation)
{
	uint32_t id = 0;
	ASSERT_EQ(buffer1.reserve_slot(id++, 10), 0);
	ASSERT_EQ(buffer1.reserve_slot(id++, 30), 10);
	ASSERT_EQ(buffer1.reserve_slot(id++, 30), 40);

	// not enough room
	EXPECT_THROW(buffer1.reserve_slot(id++, 60), std::runtime_error);

	buffer1.free_slot(2);

	ASSERT_EQ(buffer1.reserve_slot(id++, 60), 40);
}

TEST_F(GraphicsBufferFixture, buffer_two_way_defragmentation)
{
	uint32_t id = 0;
	ASSERT_EQ(buffer1.reserve_slot(id++, 10), 0);
	ASSERT_EQ(buffer1.reserve_slot(id++, 30), 10);
	ASSERT_EQ(buffer1.reserve_slot(id++, 30), 40);

	// not enough room
	EXPECT_THROW(buffer1.reserve_slot(id++, 100), std::runtime_error);
	buffer1.free_slot(2);
	EXPECT_THROW(buffer1.reserve_slot(id++, 100), std::runtime_error);
	buffer1.free_slot(0);
	EXPECT_THROW(buffer1.reserve_slot(id++, 100), std::runtime_error);
	buffer1.free_slot(1);

	ASSERT_EQ(buffer1.reserve_slot(id++, 100), 0);
}

TEST_F(GraphicsBufferFixture, reserves_the_smallest_free_range_that_fits)
{
	// Free ranges of 30 bytes at 0, 10 bytes at 40 and 40 bytes at 60.
	ASSERT_EQ(buffer1.reserve_slot(0, 30), 0);
	ASSERT_EQ(buffer1.reserve_slot(1, 10), 30);
	ASSERT_EQ(buffer1.reserve_slot(2, 10), 40);
	ASSERT_EQ(buffer1.reserve_slot(3, 10), 50);
	buffer1.free_slot(0);
	buffer1.free_slot(2);

	EXPECT_EQ(buffer1.reserve_slot(4, 10), 40);
	EXPECT_EQ(buffer1.reserve_slot(5, 35), 60);
	EXPECT_EQ(buffer1.reserve_slot(6, 30), 0);
	EXPECT_FALSE(buffer1.fits(6));
	EXPECT_TRUE(buffer1.fits(5));
}

TEST_F(GraphicsBufferFixture, alignment)
{
	uint32_t id = 0;
	ASSERT_EQ(buffer2.reserve_slot(id++, 10), 0);
	ASSERT_EQ(buffer2.reserve_slot(id++, 30), 12);
	ASSERT_EQ(buffer2.reserve_slot(id++, 30), 44);

	// without alignment this should not throw as we only occupy 70/100
	// however with alignment it occupies 76/100 hence a throw
	EXPECT_THROW(buffer2.reserve_slot(id++, 28), std::runtime_error);

	ASSERT_EQ(buffer2.reserve_slot(id++, 24), 76);
}

TEST_F(GraphicsBufferFixture, growth_preserves_slots_and_extends_trailing_free_space)
{
	ASSERT_EQ(buffer2.reserve_slot(0, 40), 0);
	ASSERT_EQ(buffer2.reserve_slot(1, 40), 40);
	EXPECT_FALSE(buffer2.fits(40));

	buffer2.grow(GraphicsBuffer(nullptr, nullptr, nullptr, 200, alignment));

	EXPECT_EQ(buffer2.get_capacity(), 200);
	EXPECT_EQ(buffer2.get_filled_capacity(), 80);
	EXPECT_EQ(buffer2.get_offset(0), 0);
	EXPECT_EQ(buffer2.get_offset(1), 40);
	// The 20 trailing bytes of the old buffer merge with the 100 added bytes.
	EXPECT_TRUE(buffer2.fits(120));
	EXPECT_FALSE(buffer2.fits(121));
	EXPECT_EQ(buffer2.reserve_slot(2, 120), 80);
}

TEST_F(GraphicsBufferFixture, growth_rejects_a_replacement_that_is_not_larger_and_empty)
{
	EXPECT_THROW(buffer2.grow(GraphicsBuffer(nullptr, nullptr, nullptr, 100, alignment)), std::invalid_argument);
	GraphicsBuffer used(nullptr, nullptr, nullptr, 200, alignment);
	used.reserve_slot(0, 4);
	EXPECT_THROW(buffer2.grow(std::move(used)), std::invalid_argument);
	EXPECT_THROW(buffer2.grow(GraphicsBuffer(nullptr, nullptr, nullptr, 200, 1)), std::invalid_argument);
}
