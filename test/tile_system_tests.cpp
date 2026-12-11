#include <entity_component_system/ecs.hpp>
#include <modules/tiles/tile_system.hpp>
#include <serialization/serializer.hpp>

#include <gtest/gtest.h>

#include <memory>


class TileSystemFixture : public testing::Test
{
public:
	ECS ecs;
	TileSystem tiles{ecs};
	Object obj1, obj2;
	std::vector<std::unique_ptr<Object>> spawned_tiles;

	TileSystemFixture()
	{
		ecs.add_object(obj1);
		ecs.add_object(obj2);
	}

	void set_tile_spawner(glm::vec3 initial_position = glm::vec3(0.0f),
	                      glm::vec3 initial_scale = glm::vec3(1.0f))
	{
		tiles = TileSystem(ecs, [this, initial_position, initial_scale]() -> Object&
		{
			auto tile = std::make_unique<Object>();
			Object& ref = *tile;
			ecs.add_object(ref);
			ecs.transforms().set_position(ref.get_id(), initial_position);
			ecs.transforms().set_scale(ref.get_id(), initial_scale);
			spawned_tiles.push_back(std::move(tile));
			return ref;
		});
	}
};

TEST_F(TileSystemFixture, move_and_retrieve_objects)
{
	tiles.spawn_tileset(8, 8, 1.0f);
	tiles.move_to_tile({0, 0}, obj1.get_id());
	tiles.move_to_tile({1, 2}, obj2.get_id());

	auto* tile1 = tiles.get_tile({0, 0});
	ASSERT_NE(tile1, nullptr);
	ASSERT_FALSE(tile1->is_empty());
	ASSERT_EQ(tile1->get_objects().size(), 1);
	ASSERT_EQ(tile1->get_objects()[0], obj1.get_id());

	auto* tile2 = tiles.get_tile({1, 2});
	ASSERT_NE(tile2, nullptr);
	ASSERT_EQ(tile2->get_objects()[0], obj2.get_id());

	ASSERT_EQ(tiles.get_tile({5, 5}), nullptr);
}

TEST_F(TileSystemFixture, move_to_tile_places_objects_over_their_tile)
{
	set_tile_spawner();
	constexpr float cell_size = 5.0f;
	tiles.spawn_tileset(8, 8, cell_size);
	ecs.transforms().set_position(obj1.get_id(), glm::vec3(0.0f, 2.0f, 0.0f));

	for (const TileCoord coord : { TileCoord(3, 4), TileCoord(7, 2), TileCoord(0, 0) })
	{
		tiles.move_to_tile(coord, obj1.get_id());
		const auto tile = ecs.transforms().get_position(*tiles.get_tile_object(coord));
		const auto object = ecs.transforms().get_position(obj1.get_id());
		EXPECT_FLOAT_EQ(object.x, tile.x);
		EXPECT_FLOAT_EQ(object.z, tile.z);
		EXPECT_FLOAT_EQ(object.y, 2.0f);
		EXPECT_FLOAT_EQ(tiles.get_tile_center(coord).x, tile.x);
		EXPECT_FLOAT_EQ(tiles.get_tile_center(coord).z, tile.z);
	}
}

TEST(TileCoordHash, distinguishes_mirrored_and_diagonal_coordinates)
{
	const TileCoordHash hash;
	EXPECT_NE(hash({1, 1}), hash({2, 2}));
	EXPECT_NE(hash({1, 2}), hash({2, 1}));
	EXPECT_NE(hash({-1, 0}), hash({0, -1}));
}

TEST_F(TileSystemFixture, remove_entity_clears_from_all_tiles)
{
	tiles.spawn_tileset(4, 4, 1.0f);
	tiles.move_to_tile({0, 0}, obj1.get_id());
	tiles.move_to_tile({1, 1}, obj2.get_id());

	ASSERT_FALSE(tiles.get_tile({0, 0})->is_empty());
	ASSERT_FALSE(tiles.get_tile({1, 1})->is_empty());

	tiles.remove_entity(obj1.get_id());

	EXPECT_TRUE(tiles.get_tile({0, 0})->is_empty());
	EXPECT_FALSE(tiles.get_tile({1, 1})->is_empty());
}

TEST_F(TileSystemFixture, create_grid_scales_spawned_cube_to_tile_and_aligns_top_surface)
{
	set_tile_spawner();

	constexpr float cell_size = 2.5f;
	constexpr float tile_gap = 0.01f;
	constexpr float tile_thickness = 0.05f;
	tiles.spawn_tileset(1, 1, cell_size);

	ASSERT_EQ(spawned_tiles.size(), 1);
	const auto scale = ecs.transforms().get_scale(spawned_tiles[0]->get_id());
	const auto pos = ecs.transforms().get_position(spawned_tiles[0]->get_id());

	EXPECT_FLOAT_EQ(scale.x, cell_size - tile_gap);
	EXPECT_FLOAT_EQ(scale.y, tile_thickness);
	EXPECT_FLOAT_EQ(scale.z, cell_size - tile_gap);
	EXPECT_FLOAT_EQ(pos.x, 0.0f);
	EXPECT_FLOAT_EQ(pos.y + scale.y * 0.5f, 0.0f);
	EXPECT_FLOAT_EQ(pos.z, 0.0f);
	ASSERT_EQ(tiles.get_tile_coord(spawned_tiles[0]->get_id()), TileCoord(0, 0));
	ASSERT_EQ(tiles.get_tile_object({0, 0}), spawned_tiles[0]->get_id());
}

TEST_F(TileSystemFixture, tile_coordinates_track_moved_objects)
{
	set_tile_spawner();
	tiles.spawn_tileset(2, 2, 1.0f);
	tiles.move_to_tile({1, 0}, obj1.get_id());

	ASSERT_EQ(tiles.get_tile_coord(obj1.get_id()), TileCoord(1, 0));
	tiles.move_to_tile({0, 1}, obj1.get_id());
	ASSERT_EQ(tiles.get_tile_coord(obj1.get_id()), TileCoord(0, 1));

	tiles.remove_entity(obj1.get_id());
	EXPECT_FALSE(tiles.get_tile_coord(obj1.get_id()).has_value());
}

TEST_F(TileSystemFixture, create_grid_centers_odd_sized_tileset_and_keeps_no_gaps)
{
	set_tile_spawner();

	constexpr float cell_size = 2.0f;
	tiles.spawn_tileset(3, 3, cell_size);

	ASSERT_EQ(spawned_tiles.size(), 9);
	const auto& left = *spawned_tiles[3];
	const auto& center = *spawned_tiles[4];
	const auto& right = *spawned_tiles[5];
	const auto& top = *spawned_tiles[1];
	const auto& bottom = *spawned_tiles[7];

	EXPECT_FLOAT_EQ(ecs.transforms().get_position(center.get_id()).x, 0.0f);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(center.get_id()).z, 0.0f);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(center.get_id()).y + ecs.transforms().get_scale(center.get_id()).y * 0.5f, 0.0f);

	EXPECT_FLOAT_EQ(ecs.transforms().get_position(center.get_id()).x - ecs.transforms().get_position(left.get_id()).x, cell_size);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(right.get_id()).x - ecs.transforms().get_position(center.get_id()).x, cell_size);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(center.get_id()).z - ecs.transforms().get_position(top.get_id()).z, cell_size);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(bottom.get_id()).z - ecs.transforms().get_position(center.get_id()).z, cell_size);
}

TEST_F(TileSystemFixture, create_grid_centers_even_rows_and_cols_and_overrides_initial_height_offset)
{
	set_tile_spawner(glm::vec3(13.0f, 7.0f, -9.0f), glm::vec3(1.0f, 0.2f, 1.0f));

	constexpr float cell_size = 3.0f;
	constexpr float tile_gap = 0.01f;
	tiles.spawn_tileset(2, 4, cell_size);

	ASSERT_EQ(spawned_tiles.size(), 8);
	const auto& first = *spawned_tiles[0];   // row 0, col 0
	const auto& second = *spawned_tiles[1];  // row 0, col 1
	const auto& last = *spawned_tiles[7];    // row 1, col 3

	EXPECT_FLOAT_EQ(ecs.transforms().get_scale(first.get_id()).x, cell_size - tile_gap);
	EXPECT_FLOAT_EQ(ecs.transforms().get_scale(first.get_id()).z, cell_size - tile_gap);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(first.get_id()).x, -4.5f);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(first.get_id()).z, -1.5f);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(last.get_id()).x, 4.5f);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(last.get_id()).z, 1.5f);
	EXPECT_FLOAT_EQ(ecs.transforms().get_position(first.get_id()).y + ecs.transforms().get_scale(first.get_id()).y * 0.5f, 0.0f);

	EXPECT_FLOAT_EQ(ecs.transforms().get_position(second.get_id()).x - ecs.transforms().get_position(first.get_id()).x, cell_size);
}

TEST_F(TileSystemFixture, deserialization_restores_tilesets_and_rejects_unknown_objects)
{
	set_tile_spawner();
	tiles.spawn_tileset(2, 2, 1.0f);
	tiles.move_to_tile({1, 1}, obj1.get_id());
	Serializer serializer;
	tiles.serialize(serializer);
	const auto saved = Deserializer::parse(serializer.emit());

	TileSystem restored(ecs);
	restored.deserialize(saved);
	EXPECT_EQ(restored.get_tile_coord(obj1.get_id()), TileCoord(1, 1));
	EXPECT_EQ(restored.get_tile_object({0, 0}), tiles.get_tile_object({0, 0}));

	ECS empty;
	EXPECT_THROW(TileSystem(empty).deserialize(saved), SerializationError);
}
