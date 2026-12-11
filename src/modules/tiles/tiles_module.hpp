#pragma once

#include "engine_module.hpp"
#include "modules/tiles/tile_system.hpp"
#include "renderable/renderable.hpp"

#include <optional>


// Opt-in tile grids. Tiles are hoverable grey slabs that the engine highlights.
class TilesModule final : public EngineModule
{
public:
	explicit TilesModule(GameEngine& engine);

	TileSystem& tiles() { return tile_system; }
	const TileSystem& tiles() const { return tile_system; }

	void on_object_removed(GameEngine&, ObjectID id) override { tile_system.remove_entity(id); }
	void on_scene_reset(GameEngine&) override;

	std::string_view scene_key() const override { return "tiles"; }
	void serialize_scene(Serializer& out) const override { tile_system.serialize(out); }
	void check_scene(ECS& dry_run, const Deserializer& in) const override { TileSystem(dry_run).deserialize(in); }
	void deserialize_scene(GameEngine&, const Deserializer& in) override { tile_system.deserialize(in); }

private:
	Object& spawn_tile();

	GameEngine& engine;
	// Shared by every tile; recreated when a scene reset releases its material.
	std::optional<Renderable> tile_renderable;
	TileSystem tile_system;
};
