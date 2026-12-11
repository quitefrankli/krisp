#include "piece.hpp"

#include <game_engine.hpp>
#include <graphics_engine/graphics_engine.hpp>
#include <resource_loader/resource_loader.hpp>
#include <renderable/mesh_factory.hpp>
#include <renderable/material_factory.hpp>
#include <iapplication.hpp>
#include <utility.hpp>
#include <camera.hpp>
#include <config.hpp>
#include <resource_paths.hpp>

#include <fmt/core.h>
#include <fmt/color.h>
#include <glm/gtx/string_cast.hpp>
#include <imgui.h>

#include <GLFW/glfw3.h> // for key macros

#include <iostream>
#include <mutex>
#include <utility>
#include <filesystem>


constexpr int height = 20;
constexpr int width = 10;


class TetrisGui : public ApplicationUiWindow, public GuiPhotoBase
{
public:
	TetrisGui() :
		ApplicationUiWindow({ "tetris", "Tetris" })
	{
	}

	bool take_restart_request()
	{
		const std::lock_guard lock(mutex);
		return std::exchange(restart_requested, false);
	}

	void set_level(const int value)
	{
		const std::lock_guard lock(mutex);
		level = value;
	}

	void reset_game()
	{
		const std::lock_guard lock(mutex);
		score = 0;
		game_over = false;
	}

	void add_score(const int value)
	{
		const std::lock_guard lock(mutex);
		score += value;
	}

	void set_game_over()
	{
		const std::lock_guard lock(mutex);
		game_over = true;
	}

private:
	void draw_contents() override
	{
		const std::lock_guard lock(mutex);
		ImGui::Text("Level: %d, Score: %d", level, score);
		if (ImGui::Button("New Game"))
			restart_requested = true;
		if (!game_over)
			ImGui::SameLine();
		else
			ImGui::Text("Game Over!");

		ImGui::Text("Next Piece");
		GuiPhotoBase::draw();
	}

	std::mutex mutex;
	int score = 0;
	int level = 0;
	bool restart_requested = false;
	bool game_over = false;
};

class Application : public IApplication
{
public:
	void create_ui(GameEngine&, ApplicationUiManager& ui) override
	{
		ui.set_theme({
			.text = { 0.91f, 0.96f, 1.0f, 1.0f },
			.window_background = { 0.05f, 0.08f, 0.13f, 0.94f },
			.accent = { 0.12f, 0.65f, 0.90f, 1.0f },
			.window_rounding = 8.0f,
			.window_border_size = 1.0f,
		});
		gui = &ui.register_window<TetrisGui>({
			.anchor = ApplicationUiAnchor::TOP_RIGHT,
			.offset = { -16.0f, 16.0f },
			.size = { 300.0f, 360.0f },
		});
	}


	virtual void on_tick(GameEngine&, float delta) override
	{
		if (gui->take_restart_request())
		{
			restart();
			return;
		}

		static float elapsed_sec = 0;
		elapsed_sec += delta;

		// actual game tick has occurred
		if (elapsed_sec > period)
		{
			elapsed_sec = 0;

			const glm::mat4 new_transform = glm::translate(glm::mat4(1.0f), -Maths::up_vec) *
				engine->get_ecs().transforms().get_transformation(get_latest_piece().get_id()).get_transform();
			try_transform_piece(new_transform);
		}
	}

	virtual void on_click(GameEngine&, Object&) override {}

	virtual void on_begin(GameEngine& engine) override
	{
		this->engine = &engine;
		engine.get_camera().look_at(glm::vec3(0.0f), glm::vec3(0.0f, 0.0f, -50.0f));
		
		spawn_environment();
		generate_next_piece();
		engine.set_game_mode(EGameMode::NORMAL);
		// engine.get_camera().set_orthographic_projection(glm::vec2(-22.0f, 22.0f));
		// engine.get_camera().toggle_projection();

	}
	virtual void on_key_press(GameEngine&, const KeyInput& key_input) override
	{
		const glm::mat4 curr_transform = engine->get_ecs().transforms().get_transformation(
			get_latest_piece().get_id()).get_transform();
		glm::mat4 transform;

		if (key_input.action == EInputAction::PRESS)
		{
			switch (key_input.key)
			{
				case GLFW_KEY_LEFT:
					transform = glm::translate(Maths::identity_mat, -Maths::right_vec) * curr_transform;
					if (!check_for_collision(transform))
					{
						engine->get_ecs().transforms().get_transformation(get_latest_piece().get_id()).set_transform(transform);
					}
					break;
				case GLFW_KEY_RIGHT:
					transform = glm::translate(Maths::identity_mat, Maths::right_vec) * curr_transform;
					if (!check_for_collision(transform))
					{
						engine->get_ecs().transforms().get_transformation(get_latest_piece().get_id()).set_transform(transform);
					}
					break;
				case GLFW_KEY_UP:
					transform = curr_transform * glm::rotate(Maths::identity_mat, -Maths::PI/2.0f, Maths::forward_vec);
					if (!check_for_collision(transform))
					{
						engine->get_ecs().transforms().get_transformation(get_latest_piece().get_id()).set_transform(transform);
					}
					break;
				case GLFW_KEY_DOWN:
					try_transform_piece(glm::translate(Maths::identity_mat, -Maths::up_vec) * curr_transform);
					break;
				case GLFW_KEY_SPACE:
					transform = glm::translate(Maths::identity_mat, -Maths::up_vec);
					while (try_transform_piece(transform * engine->get_ecs().transforms().get_transformation(
						get_latest_piece().get_id()).get_transform()));
					break;
				case GLFW_KEY_Z:
					break;
				default:
					break;
			}
		}
	}

	TetrisPiece& get_latest_piece()
	{
		return *current_piece;
	}

private:
	// includes floor and walls
	void spawn_environment()
	{
		auto& ecs = engine->get_ecs();
		const auto cube_mesh = ecs.meshes().add(MeshFactory::cube());
		const auto cube_renderable = Renderable::make_default(ecs, cube_mesh);

		// slightly grey side walls
		const auto side_wall_material = ecs.materials().add(
			std::make_unique<PbrMaterial>(glm::vec4(0.8f, 0.8f, 0.8f, 1.0f), 0.0f, 0.8f));
		const auto side_wall_renderable = Renderable{
			.mesh_owner = cube_mesh,
			.material_owners = { side_wall_material }
		};

		auto& root = engine->spawn_object<Object>();
		root.set_visibility(false);
		auto& root_transform = ecs.transforms().get_transformation(root.get_id());
		root_transform.set_position(glm::vec3(-0.5f, 0.5f, 0.0f));

		auto& floor = engine->spawn_object<Object>();
		engine->attach_renderable(floor.get_id(), cube_renderable);
		auto& floor_transform = ecs.transforms().get_transformation(floor.get_id());
		floor_transform.set_position(glm::vec3(0.0f, -10.75f, 0.5f));
		floor_transform.set_scale(glm::vec3(width*2, 1.5f, 4.0f));
		floor_transform.attach_to(root.get_id());

		auto& left_wall = engine->spawn_object<Object>();
		engine->attach_renderable(left_wall.get_id(), side_wall_renderable);
		auto& left_transform = ecs.transforms().get_transformation(left_wall.get_id());
		left_transform.set_position(glm::vec3(-width/2-0.5f, 0.0f, 0.0f));
		left_transform.set_scale(glm::vec3(1.0f, height, 3.0f));
		left_transform.attach_to(root.get_id());

		auto& right_wall = engine->spawn_object<Object>();
		engine->attach_renderable(right_wall.get_id(), side_wall_renderable);
		auto& right_transform = ecs.transforms().get_transformation(right_wall.get_id());
		right_transform.set_position(glm::vec3(width/2+0.5f, 0.0f, 0.0f));
		right_transform.set_scale(glm::vec3(1.0f, height, 3.0f));
		right_transform.attach_to(root.get_id());

		auto& back_wall = engine->spawn_object<Object>();
		engine->attach_renderable(back_wall.get_id(), cube_renderable);
		auto& back_transform = ecs.transforms().get_transformation(back_wall.get_id());
		back_transform.set_position(glm::vec3(0.0f, 0.0f, 2.0f));
		back_transform.set_scale(glm::vec3(width+2, height, 1.0f));
		back_transform.attach_to(root.get_id());
	}

	bool try_transform_piece(const glm::mat4& transform)
	{
		if (check_for_collision(transform))
		{
			on_collision();
			return false;
		} else 
		{
			engine->get_ecs().transforms().get_transformation(get_latest_piece().get_id()).set_transform(transform);
			return true;
		}
	}

	void generate_next_piece()
	{
		assert(!current_piece);

		const auto generate_new_piece = [&]()
		{
			const int piece_type = Maths::random_uniform(static_cast<int>(TetrisPieceType::I), static_cast<int>(TetrisPieceType::Z));
			// offsets due to some shapes such as L that can poke past the walls
			auto* new_piece = &engine->spawn_object<TetrisPiece>(static_cast<TetrisPieceType>(piece_type));
			new_piece->initialize(*engine);
			auto& transform = engine->get_ecs().transforms().get_transformation(new_piece->get_id());
			transform.set_position(glm::vec3(0.0f, 0.0f, 10.0f)); // position out of view
			transform.set_scale(glm::vec3(3.0f)); // make it larger so it looks normal size in preview
			return new_piece;
		};

		if (!next_piece)
		{
			next_piece = generate_new_piece();
		}

		current_piece = next_piece;
		const glm::vec3 position = glm::vec3(Maths::random_uniform(-width/2+2, width/2-3), height/2.0f, 0.0f);
		auto& transform = engine->get_ecs().transforms().get_transformation(current_piece->get_id());
		transform.set_position(position + current_piece->get_type_specific_offset());
		current_piece->set_visibility(true);
		transform.set_scale(glm::vec3(1.0f)); // reset scale to normal size
		next_piece = generate_new_piece();

		// if we are already colliding with another piece then this is game over
		if (check_for_collision(engine->get_ecs().transforms().get_transformation(
			get_latest_piece().get_id()).get_transform()))
		{
			game_over();
		}

		++piece_count;
		gui->set_level(get_level());
		period = std::clamp(1.0f - get_level() * 0.04f, 0.1f, 1.0f);
	}

	bool check_for_collision(const glm::mat4& transform)
	{
		// check for collision with other pieces
		const auto cell_locations = get_latest_piece().get_cell_locations(transform);
		for (glm::ivec2 cell : cell_locations)
		{
			if (filled_spots.find(cell) != filled_spots.end())
			{
				return true;
			}
		}

		// check for collision with environment
		for (glm::ivec2 cell : cell_locations)
		{
			if (cell.x < -width/2 || cell.x >= width/2 || cell.y <= -height/2)
			{
				return true;
			}
		}

		return false;
	}

	void restart()
	{
		// destroy remnants of previous game
		for (auto& row : entrenched_cells)
		{
			for (auto* cell : row)
			{
				engine->delete_object(cell->get_id());
			}
			row.clear();
		}

		filled_spots.clear();
		engine->delete_object(get_latest_piece().get_id());
		current_piece = nullptr;

		// prepare for next game
		generate_next_piece();
		gui->reset_game();
		piece_count = 0;
	}

	void on_collision()
	{
		auto& latest_piece = get_latest_piece();
		// move piece to filled spots and generate new piece
		const auto cell_locations = latest_piece.get_cell_locations(
			engine->get_ecs().transforms().get_transformation(latest_piece.get_id()).get_transform());
		for (unsigned i = 0; i < cell_locations.size(); ++i)
		{
			auto* cell = engine->get_object(latest_piece.get_cells()[i]);
			const auto& loc = cell_locations[i];
			filled_spots.insert(loc);
			entrenched_cells[loc.y+height/2].push_back(cell);
		}

		engine->get_ecs().transforms().get_transformation(latest_piece.get_id()).detach_all_children();
		engine->delete_object(latest_piece.get_id());
		current_piece = nullptr;

		// check for full rows, go from bottom to top
		int rows_cleared = 0;
		for (int row = 0; row < entrenched_cells.size();)
		{
			if (clear_row_if_necessary(row))
			{
				++rows_cleared;
				// move all rows above down
				for (int row_above = row+1; row_above < entrenched_cells.size(); row_above++)
				{
					for (auto* cell : entrenched_cells[row_above])
					{
						auto& transform = engine->get_ecs().transforms().get_transformation(cell->get_id());
						const auto position = transform.get_position();
						filled_spots.erase(glm::ivec2(std::round(position.x), std::round(position.y)));
						filled_spots.insert(glm::ivec2(
							std::round(position.x), std::round(position.y) - 1));
						transform.set_position(position - Maths::up_vec);
					}
					entrenched_cells[row_above-1] = std::move(entrenched_cells[row_above]);
				}
			} else
			{
				++row;
			}
		}

		if (rows_cleared)
		{
			gui->add_score(rows_cleared * rows_cleared * 100);
		}

		generate_next_piece();
	}

	bool clear_row_if_necessary(int row)
	{
		if (entrenched_cells[row].size() == width)
		{
			for (auto* cell : entrenched_cells[row])
			{
				const auto pos = engine->get_ecs().transforms().get_transformation(cell->get_id()).get_position();
				filled_spots.erase(glm::ivec2(std::round(pos.x), std::round(pos.y)));
				engine->delete_object(cell->get_id());
			}
			entrenched_cells[row].clear();
			return true;
		}
		return false;
	}

	int get_level() const 
	{
		return std::min(piece_count / 10 + 1, 20);
	}

	void game_over()
	{
		gui->set_game_over();
	}

private:
	GameEngine* engine = nullptr;
	TetrisPiece* next_piece = nullptr;
	TetrisPiece* current_piece = nullptr;
	TetrisGui* gui = nullptr;
	int piece_count = 0;
	float period = 0.5f; // periodicity of piece movement in sec

	std::array<std::vector<Object*>, height+2> entrenched_cells;
	std::unordered_set<glm::ivec2> filled_spots;
};

int main()
{
	auto runtime_paths = ResourcePaths::paths_for_executable(PROJECT_NAME);
	runtime_paths.app_resources = std::filesystem::path(KRISP_SOURCE_DIR) / "resources/tetris";
	Config::init(PROJECT_NAME, std::move(runtime_paths));
	auto engine = GameEngine::create<Application>();
	// Add skybox
	engine.spawn_cubemap();
	
	// Add light source
	auto& ecs = engine.get_ecs();
	auto& light_source = engine.spawn_object<Object>();
	engine.attach_renderable(light_source.get_id(), Renderable{
		.pipeline_render_type = ERenderType::COLOR,
		.mesh_owner = ecs.meshes().add(MeshFactory::sphere()),
		.material_owners = { ecs.materials().add(
			MaterialFactory::fetch_preset(EMaterialPreset::LIGHT_SOURCE)) },
	});
	ecs.transforms().get_transformation(light_source.get_id()).set_position(glm::vec3(-4.0f, 20.0f, -50.0f));
	LightComponent light_component{
		.intensity = 1.0f,
		.color = { 1.0f, 0.9f, 0.2f }
	};
	engine.get_ecs().lights().add_light_source(light_source.get_id(), light_component);
	engine.run();
}
