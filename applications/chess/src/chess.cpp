#include "pieces.hpp"
#include "board.hpp"

#include <game_engine.hpp>
#include <window.hpp>
#include <config.hpp>
#include <utility.hpp>
#include <iapplication.hpp>
#include <camera.hpp>
#include <renderable/mesh_factory.hpp>
#include <renderable/material_factory.hpp>
#include <entity_component_system/light_source.hpp>
#include <modules/tiles/tiles_module.hpp>
#include <resource_paths.hpp>

#include <fmt/core.h>
#include <fmt/color.h>
#include <GLFW/glfw3.h> // for key macros

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <optional>
#include <utility>


class Application : public IApplication
{
public:
	virtual void on_tick(GameEngine& engine, float) override
	{
		// Hover highlighting runs each frame in the engine and can clear stenciling.
		// Re-apply selection highlights to keep legal moves visible while selected.
		for (const auto tile_id : highlighted_tiles)
		{
			if (auto* tile = engine.get_object(tile_id))
			{
				engine.highlight_object(*tile);
			}
		}
	}

	virtual void on_click(GameEngine& engine, Object& object) override
	{
		const auto clicked_coord = tiles->get_tile_coord(object.get_id());
		if (!clicked_coord)
		{
			clear_selection(engine);
			return;
		}

		if (selected_piece && is_legal_move(*clicked_coord))
		{
			tiles->move_to_tile(*clicked_coord, *selected_piece);
			clear_selection(engine);
			return;
		}

		Piece* piece = get_piece_on_tile(engine.get_ecs(), *clicked_coord);
		if (!piece)
		{
			clear_selection(engine);
			return;
		}

		select_piece(engine, *piece, *clicked_coord);
	}

	virtual void on_begin(GameEngine& engine) override
	{
		tiles = &engine.add_module<TilesModule>().tiles();
		tiles->spawn_tileset(BOARD_SIZE, BOARD_SIZE, TILE_SIZE);
		board.emplace([&engine](std::vector<Renderable> renderables, Piece::Type type, Piece::Side side) -> Piece& {
			auto& piece = engine.spawn_object<Piece>(type, side);
			engine.attach_renderables(piece.get_id(), std::move(renderables));
			return piece;
		}, engine.get_ecs(), *tiles);

		engine.get_camera().look_at(glm::vec3(0.0f), glm::vec3(0.0f, 20.0f, -50.0f));
	}

	virtual void on_key_press(GameEngine&, const KeyInput&) override {}

private:
	static constexpr int BOARD_SIZE = 8;
	static constexpr float TILE_SIZE = 5.0f;

	static bool in_bounds(const TileCoord& coord)
	{
		return coord.x >= 0 && coord.x < BOARD_SIZE && coord.y >= 0 && coord.y < BOARD_SIZE;
	}

	Piece* get_piece_on_tile(ECS& ecs, const TileCoord& coord) const
	{
		const auto* tile = tiles->get_tile(coord);
		if (!tile)
			return nullptr;

		for (const auto object_id : tile->get_objects())
		{
			Object& object = ecs.get_object(object_id);
			if (auto* piece = dynamic_cast<Piece*>(&object))
				return piece;
		}

		return nullptr;
	}

	std::vector<TileCoord> get_legal_moves(ECS& ecs, Piece& piece, const TileCoord& from) const
	{
		auto moves = piece.get_move_set(from);
		std::vector<TileCoord> legal_moves;
		legal_moves.reserve(moves.size());

		for (const auto& move : moves)
		{
			if (!in_bounds(move))
				continue;

			const Piece* occupying_piece = get_piece_on_tile(ecs, move);
			if (occupying_piece && occupying_piece->side == piece.side)
				continue;

			legal_moves.push_back(move);
		}

		return legal_moves;
	}

	void clear_selection(GameEngine& engine)
	{
		for (const auto tile_id : highlighted_tiles)
		{
			if (auto* tile = engine.get_object(tile_id))
			{
				engine.unhighlight_object(*tile);
			}
		}

		selected_piece.reset();
		legal_moves.clear();
		highlighted_tiles.clear();
	}

	bool is_legal_move(const TileCoord& coord) const
	{
		return std::find(legal_moves.begin(), legal_moves.end(), coord) != legal_moves.end();
	}

	void select_piece(GameEngine& engine, Piece& piece, const TileCoord& from)
	{
		clear_selection(engine);
		selected_piece = piece.get_id();
		legal_moves = get_legal_moves(engine.get_ecs(), piece, from);

		for (const auto& move : legal_moves)
		{
			const auto tile_id = tiles->get_tile_object(move);
			if (!tile_id)
				continue;

			auto* tile = engine.get_object(*tile_id);
			if (!tile)
				continue;

			engine.highlight_object(*tile);
			highlighted_tiles.push_back(*tile_id);
		}
	}

	TileSystem* tiles = nullptr;
	std::optional<Board> board;
	std::optional<ObjectID> selected_piece;
	std::vector<TileCoord> legal_moves;
	std::vector<ObjectID> highlighted_tiles;
};

int main()
{
	auto runtime_paths = ResourcePaths::paths_for_executable(PROJECT_NAME);
	runtime_paths.app_resources = std::filesystem::path(KRISP_SOURCE_DIR) / "resources/chess";
	Config::init(PROJECT_NAME, std::move(runtime_paths));

	auto engine = GameEngine::create<Application>();
	auto& ecs = engine.get_ecs();

	// Add skybox
	engine.spawn_cubemap();

	// Add light source
	auto& light_source = engine.spawn_object<Object>();
	engine.attach_renderable(light_source.get_id(), Renderable{
		.pipeline_render_type = ERenderType::COLOR,
		.casts_shadow = false,
		.mesh_owner = ecs.meshes().add(MeshFactory::sphere()),
		.material_owners = { ecs.materials().add(
			MaterialFactory::fetch_preset(EMaterialPreset::LIGHT_SOURCE)) },
	});
	ecs.transforms().get_transformation(light_source.get_id()).set_position(glm::vec3(0.0f, 10.0f, 0.0f));
	ecs.transforms().get_transformation(light_source.get_id()).set_scale(glm::vec3(2.0f));

	ecs.physics().add_rigid_body(light_source.get_id(), RigidBodyDefinition{
		.shape = SpherePhysicsShape{},
		.participation = PhysicsParticipation::QueryOnly,
	});
	ecs.clickables().add_clickable_entity(light_source.get_id());

	LightComponent light;
	light.intensity = 1.0f;
	light.color = glm::vec3(1.0f, 0.95f, 0.9f);
	ecs.lights().add_light_source(light_source.get_id(), light);

	engine.run();
}
