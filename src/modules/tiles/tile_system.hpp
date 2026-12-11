#pragma once

#include "identifications.hpp"
#include "maths.hpp"

#include <glm/vec2.hpp>
#include <glm/vec3.hpp>

#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <functional>
#include <optional>


using TileCoord = glm::ivec2;
using TileSetID = std::string;

class Object;
class ECS;

struct TileCoordHash
{
	std::size_t operator()(const TileCoord& coord) const noexcept
	{
		const auto packed = (static_cast<std::uint64_t>(static_cast<std::uint32_t>(coord.x)) << 32)
			| static_cast<std::uint32_t>(coord.y);
		return std::hash<std::uint64_t>()(packed);
	}
};

struct Tile
{
	void add_object(const ObjectID& object_id)
	{
		objects.insert(object_id);
	}
	
	void remove_object(const ObjectID& object_id)
	{
		objects.erase(object_id);
	}

	bool is_empty() const
	{
		return objects.empty();
	}

	std::vector<ObjectID> get_objects() const
	{
		return {objects.begin(), objects.end()};
	}

	std::unordered_set<ObjectID> objects;
};

// Tile (0, 0) is centred on `origin` in the XZ plane; tile (x, y) is offset by
// x and y cells along +X and +Z. Tile tops lie at Y = 0.
struct TileSet
{
	float cell_size = 1.0f;
	glm::vec2 origin{ 0.0f };
	std::unordered_map<TileCoord, Tile, TileCoordHash> tiles;
	std::unordered_map<ObjectID, TileCoord> object_to_coord;
	std::unordered_map<TileCoord, ObjectID, TileCoordHash> coord_to_tile_object;
	std::unordered_map<ObjectID, TileCoord> tile_object_to_coord;

	void move_to_tile(const TileCoord& coord, ObjectID object_id, ECS& ecs);
	void remove_object(const ObjectID& object_id);

	// Centre of the tile's top surface.
	glm::vec3 get_tile_center(const TileCoord& coord) const;
};

using TileSets = std::unordered_map<TileSetID, TileSet>;

class Serializer;
class Deserializer;

// Square tile grids in the XZ plane. Tile objects come from the spawner and
// are hoverable; other objects can occupy one tile per tileset.
class TileSystem
{
public:
	using TileObjectSpawner = std::function<Object&()>;

	explicit TileSystem(ECS& ecs, TileObjectSpawner tile_spawner = {})
		: ecs(&ecs), tile_spawner(std::move(tile_spawner)) {}

	void spawn_tileset(int rows, int cols, float cell_size, const TileSetID& tileset_id = {});
	void move_to_tile(const TileCoord& coord, const ObjectID& object_id, const TileSetID& tileset_id = {});

	Tile* get_tile(const TileCoord& coord, const TileSetID& tileset_id = {});
	const Tile* get_tile(const TileCoord& coord, const TileSetID& tileset_id = {}) const;
	std::optional<TileCoord> get_tile_coord(const ObjectID& object_id, const TileSetID& tileset_id = {}) const;
	std::optional<ObjectID> get_tile_object(const TileCoord& coord, const TileSetID& tileset_id = {}) const;
	glm::vec3 get_tile_center(const TileCoord& coord, const TileSetID& tileset_id = {}) const;

	void remove_entity(const ObjectID& object_id);
	void clear() { tilesets.clear(); }

	void serialize(Serializer& out) const;
	// Replaces all tilesets. Throws SerializationError for malformed state or
	// objects that the ECS does not hold.
	void deserialize(const Deserializer& in);

private:
	ECS* ecs;
	TileObjectSpawner tile_spawner;
	TileSets tilesets;
};
