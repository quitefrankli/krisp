#pragma once

#include "game_engine.hpp"
#include "type_registry.hpp"
#include "serialization/serializer.hpp"
#include "utility.hpp"

#include "camera.hpp"
#include "objects/objects.hpp"
#include "graphics_engine/graphics_engine.hpp"
#include "utility.hpp"
#include "analytics.hpp"
#include "interface/gizmo.hpp"
#include "gui/gui_manager.hpp"
#include "experimental.hpp"
#include "iapplication.hpp"
#include "game_objects/player_character.hpp"
#include "entity_component_system/material_system.hpp"
#include "renderable/material_factory.hpp"
#include "renderable/material_group.hpp"
#include "entity_component_system/mesh_system.hpp"
#include "renderable/mesh_factory.hpp"
#include "serialization/resource_provenance.hpp"
#include "serialization/serialization_helpers.hpp"
#include "serialization/scene_resources.hpp"
#include "save_file_store.hpp"
#include "constants.hpp"
#include "resource_paths.hpp"

#include <glm/glm.hpp>
#include <glm/ext.hpp>
#include <quill/LogMacros.h>
#include <fmt/core.h>
#include <fmt/color.h>

#include <iostream>
#include <array>
#include <ranges>
#include <fstream>
#include <sstream>
#include <vector>
#include <thread>
#include <chrono>
#include <future>

namespace
{
// Explicitly sized runs (benchmarks, captures) must not depend on or change per-user saved geometry.
std::optional<std::filesystem::path> window_geometry_file(const RuntimeOptions& options)
{
	if (options.width || options.height)
		return std::nullopt;
	return ResourcePaths::get_user_config_path("window.yaml");
}
}

GameEngine::GameEngine(std::unique_ptr<IApplication> app, RuntimeOptions options) :
	runtime_options([&] { validate_runtime_options(options); return std::move(options); }()),
	window(std::make_unique<App::Window>(runtime_options.width.value_or(1400), runtime_options.height.value_or(800),
		window_geometry_file(runtime_options))),
	mouse(std::make_unique<Mouse>(*window)),
	graphics_engine(std::make_unique<GraphicsEngine>(*window, runtime_options)),
	application(std::move(app))
{
	init();
}

GameEngine::GameEngine(std::unique_ptr<App::Window> win,
					   std::unique_ptr<IApplication> app,
					   std::unique_ptr<GraphicsEngineBase> gfx_engine, RuntimeOptions options) :
	runtime_options([&] { validate_runtime_options(options); return std::move(options); }()),
	window(std::move(win)),
	mouse(std::make_unique<Mouse>(*window)),
	graphics_engine(std::move(gfx_engine)),
	application(std::move(app))
{
	init();
}

void GameEngine::init()
{
	graphics_engine->set_frame_capture_session(runtime_options.frame_capture);
	// Before window callbacks, so the UI platform backend can chain them.
	ui_host = std::make_unique<UiHost>(*window, graphics_engine->get_ui_channel(), application_ui_manager,
		UiHost::Options{ .ui = runtime_options.ui, .performance_overlay = runtime_options.performance_overlay });
	auto camera_focus_object = std::make_shared<Object>();
	camera_focus_object->set_transient(true);
	auto& camera_focus = spawn_object(std::move(camera_focus_object));
	auto camera_focus_renderable = Renderable::make_default(
		ecs, ecs.get_mesh_system().add(MeshFactory::sphere()));
	camera_focus_renderable.shading_mode = EShadingMode::UNLIT;
	camera_focus_renderable.casts_shadow = false;
	if (runtime_options.ui) attach_renderable(camera_focus.get_id(), std::move(camera_focus_renderable));
	auto camera_upvector_object = std::make_shared<Arrow>();
	camera_upvector_object->set_transient(true);
	auto& camera_upvector = static_cast<Arrow&>(spawn_object(
		std::shared_ptr<Object>(std::move(camera_upvector_object))));
	if (runtime_options.ui) attach_renderable(camera_upvector.get_id(), Arrow::make_renderable(ecs));
	camera = std::make_unique<Camera>(
		ecs,
		Listener(audio_engine),
		static_cast<float>(window->get_width()) / static_cast<float>(window->get_height()),
		camera_focus,
		camera_upvector);
	gizmo = std::make_unique<Gizmo>(*this);
	window->setup_callbacks(*this);
	camera->look_at(Maths::zero_vec, glm::vec3(0.0f, 3.0f, -3.0f));
	experimental = std::make_unique<Experimental>(*this);

	get_gui_manager().template spawn_gui<GuiMusic>(audio_engine.create_source());
	TPS_counter = std::make_unique<Analytics>("TPS Tracker", [this](float tps) {
		set_tps(float(1e6) / tps);
	}, 1, CSTS::TRACKER_LOG_PERIOD_SECONDS);

	configure_ecs();
	commands.add("help", "List available commands", [](GameEngine& engine, std::string_view args) {
		if (!args.empty()) return std::string("Usage: help");
		std::string result;
		for (const auto& entry : engine.get_commands().matches(""))
			result += entry.name + " - " + entry.description + "\n";
		return result;
	});
	commands.add("exit", "Exit Krisp", [](GameEngine& engine, std::string_view args) {
		if (!args.empty()) return std::string("Usage: exit");
		engine.shutdown();
		return std::string("Exiting...");
	});
	commands.add("noclip", "Toggle active-player collision and gravity", [](GameEngine& engine, std::string_view args) {
		if (!args.empty()) return std::string("Usage: noclip");
		auto* player = engine.get_active_player();
		if (!player) return std::string("No active player.");
		const bool enabled = !player->is_noclip_enabled(engine.get_ecs());
		player->set_noclip_enabled(engine.get_ecs(), enabled);
		return std::string(enabled ? "Noclip enabled." : "Noclip disabled.");
	});
	application->create_ui(*this, application_ui_manager);
	application_ui_manager.seal();
	publish_completed_render_frame();
}

void GameEngine::configure_ecs()
{
	ecs.set_tile_spawner([this]() -> Object&
	{
		MaterialHandle new_tile_material;
		if (!tile_renderable || !ecs.get_material_system().contains(tile_renderable->get_material_id(0)))
		{
			new_tile_material = ecs.get_material_system().add(
				std::make_unique<PbrMaterial>(glm::vec4(0.45f, 0.45f, 0.45f, 1.0f), 0.0f, 1.0f));
			auto tile_mesh = ecs.get_mesh_system().add(MeshFactory::cube());
			tile_renderable = Renderable{
				.pipeline_render_type = ERenderType::COLOR,
				.mesh_owner = std::move(tile_mesh),
				.material_owners = { new_tile_material },
			};
		}

		auto& object = spawn_object<Object>();
		attach_renderable(object.get_id(), *tile_renderable);
		return object;
	});
}

namespace
{
struct LoadingCancelled {};
}

void GameEngine::poll_window_events()
{
	// Window callbacks feed the UI context, which is owned by this thread.
	ui_host->make_current();
	window->poll_events();
}

void GameEngine::service_loading()
{
	poll_window_events();
	if (runtime_options.performance_overlay)
		get_gui_manager().process_performance_overlay(*this);
	ui_host->publish_frame();
	if (window->should_close()) shutdown();
}

void GameEngine::run(std::function<void(GameEngine&)> initialize_scene)
{
	run_failure = {};
	ready = false;
	ready_timestamp_ns = 0;
	get_gui_manager().set_loading(true);
	window->show();
	std::exception_ptr graphics_failure;
	graphics_engine_thread = std::thread([this, &graphics_failure] {
		try { graphics_engine->run(); }
		catch (...) {
			graphics_failure = std::current_exception();
			// Release game-thread waits on graphics (recording, captures).
			shutdown_impl();
		}
	});

	try
	{
		assets().set_loading_callbacks([this](std::function<void()> prepare) {
			service_loading();
			if (should_shutdown) throw LoadingCancelled{};
			auto work = std::async(std::launch::async, std::move(prepare));
			while (work.wait_for(std::chrono::milliseconds(10)) != std::future_status::ready)
				service_loading();
			work.get();
			if (should_shutdown) throw LoadingCancelled{};
		}, [this] {
			service_loading();
			if (should_shutdown) throw LoadingCancelled{};
		});
		while (!should_shutdown && !graphics_engine->has_presented_frame(next_render_frame_number - 1))
		{
			service_loading();
			Utility::sleep(std::chrono::milliseconds(10));
		}
		service_loading();
		if (should_shutdown) throw LoadingCancelled{};
		if (initialize_scene) initialize_scene(*this);
		if (should_shutdown) throw LoadingCancelled{};
		application->on_begin(*this);
		if (runtime_options.ui) gizmo->init();
		assets().set_loading_callbacks({}, {});
		clear_input_state();
		publish_completed_render_frame();
		while (!should_shutdown && !graphics_engine->has_presented_frame(next_render_frame_number - 1))
		{
			service_loading();
			Utility::sleep(std::chrono::milliseconds(10));
		}
		if (should_shutdown) throw LoadingCancelled{};
		get_gui_manager().set_loading(false);
		LOG_INFO(Utility::get_logger(), "GameEngine: startup loading complete");
		ready_timestamp_ns = runtime_now_ns();
		ready = true;

		Analytics analytics(
			"GameEngine: avg loop processing period (excluding sleep)",
			CSTS::TRACKER_LOG_PERIOD_SECONDS);

		auto time = std::chrono::steady_clock::now();

		TPS_counter->start();
		Utility::LoopSleeper loop_sleeper(std::chrono::milliseconds(17));
		std::optional<RuntimePacer> pacer;
		if (runtime_options.simulation_hz && *runtime_options.simulation_hz > 0.0)
			pacer.emplace(*runtime_options.simulation_hz);
		while (!should_shutdown && !window->should_close())
		{
			const auto recording_frame =
				graphics_engine->get_recording_session().begin_game_frame();
			float time_delta = 0.0f;
			if (recording_frame)
			{
				time_delta = recording_frame->delta_seconds;
			}
			else
			{
				if (pacer)
				{
					const auto pacing = pacer->wait();
					if (runtime_options.observation)
					{
						runtime_options.observation->record_game(RuntimeSample{
							.kind = RuntimeSampleKind::GameSleep,
							.begin_ns = pacing.begin_ns, .end_ns = pacing.end_ns });
						runtime_options.observation->record_game(RuntimeSample{
							.kind = RuntimeSampleKind::GameDeadline,
							.begin_ns = pacing.deadline_ns, .end_ns = pacing.end_ns,
							.missed_slots = pacing.missed_slots });
					}
				}
				else if (!runtime_options.simulation_hz)
					loop_sleeper();
				const auto new_time = std::chrono::steady_clock::now();
				time_delta = std::chrono::duration<float>(new_time - time).count();
				time = new_time;
				if (runtime_options.fixed_simulation_timestep && runtime_options.simulation_hz)
					time_delta = static_cast<float>(1.0 / *runtime_options.simulation_hz);
			}
			analytics.start();

			// for ticks per second
			TPS_counter->stop();
			TPS_counter->start();
			const auto work_start = runtime_options.observation ? runtime_now_ns() : 0;
			++simulation_tick;
			main_loop(time_delta);
			if (runtime_options.observation)
				runtime_options.observation->record_game(RuntimeSample{
					.kind = RuntimeSampleKind::Simulation,
					.begin_ns = work_start, .end_ns = runtime_now_ns(),
					.frame_number = next_render_frame_number - 1, .tick_index = simulation_tick,
					.publication_ns = last_publication_ns });
			if (recording_frame)
			{
				graphics_engine->get_recording_session().await_capture(
					*recording_frame, next_render_frame_number - 1);
				// Exclude time spent waiting for graphics from the first real-time
				// update after recording stops.
				time = std::chrono::steady_clock::now();
			}
			if (runtime_options.frame_capture)
			{
				const auto target = runtime_options.frame_capture->bind_and_wait(
					next_render_frame_number - 1);
				if (target)
				{
					const auto capture = runtime_options.frame_capture->try_get_result(target->request_id);
					if (capture && capture->status == FrameCaptureStatus::Failed)
						throw std::runtime_error("frame capture failed: " + capture->error);
				}
			}

			analytics.stop();
		}
    } catch (const LoadingCancelled&) {
		// Close requests are serviced throughout CPU preparation.
    } catch (const std::exception& e) { // if an exception occurs in the game engine we need to cleanly shutdown graphics_engine first
		run_failure = std::current_exception();
		fmt::print(fg(fmt::color::red), "Exception Thrown!: {}\n", e.what());
	} catch (...) {
		run_failure = std::current_exception();
		fmt::print(fg(fmt::color::red), "Exception Thrown!: UNKNOWN\n");
	}

	assets().set_loading_callbacks({}, {});
	get_gui_manager().set_loading(false);
	shutdown();
	graphics_engine_thread.join();
	if (!run_failure) run_failure = graphics_failure;
}

void GameEngine::close_command_prompt()
{
	get_gui_manager().command_prompt.set_visible(false);
	if (command_prompt_active)
	{
		window->set_cursor_captured(command_prompt_cursor_captured);
		command_prompt_active = false;
		clear_input_state();
	}
}

void GameEngine::main_loop(const float time_delta)
{
	poll_window_events();

	const bool prompt_open = get_gui_manager().is_command_prompt_open();
	if (prompt_open != command_prompt_active)
	{
		clear_input_state();
		if (prompt_open) command_prompt_cursor_captured = window->is_cursor_captured();
		window->set_cursor_captured(prompt_open ? false : command_prompt_cursor_captured);
		command_prompt_active = prompt_open;
	}

	process_objs_to_delete();

	if (runtime_options.ui)
	{
		get_gui_manager().process_persistent(*this);
		if (game_mode == EGameMode::EDITOR)
			get_gui_manager().process(*this);
		else
			get_gui_manager().process_application(application_ui_manager, *this);
	}
	else if (runtime_options.performance_overlay)
		get_gui_manager().process_performance_overlay(*this);
	ui_host->publish_frame();

	if (runtime_options.interactive && !command_prompt_active)
	{
		if ((game_mode == EGameMode::NORMAL && !free_camera_movement && window->is_cursor_captured())
			|| mouse->mmb_down || (camera_orbit_with_right_mouse && mouse->rmb_down))
		{
			// if (window->is_shift_down())
			if (false) // TODO: implement shift key tracking
			{
				// panning
				const float min_threshold = 0.01f;
				mouse->update_pos();
				const glm::vec2 offset_vec = mouse->get_orig_offset();
				const float magnitude = glm::length(offset_vec);
				if (magnitude > min_threshold)
				{
					camera->pan(offset_vec, magnitude);
				}
			} else
			{
				// orbiting
				const float min_threshold = 0.001f;
				mouse->update_pos();
				glm::vec2 offset = mouse->get_prev_offset();
				float magnitude = glm::length(offset);
				if (magnitude > min_threshold)
				{
					constexpr float NORMAL_LOOK_SENSITIVITY = 0.25f;
					const glm::vec2 rotation_offset = game_mode == EGameMode::NORMAL
						? -offset * NORMAL_LOOK_SENSITIVITY : offset;
					camera->rotate_camera(rotation_offset, time_delta);
				}
			}
		} else if (mouse->lmb_down)
		{
			const float sensitivity = 2.0f;
			const float min_threshold = 0.01f;

			// check w/ IMMEDIATE prev pos if offset is big enough
			if (mouse->update_pos_on_significant_offset(min_threshold))
			{
				const auto offset = mouse->get_orig_offset();
				glm::vec2 screen_axis(offset.x, offset.y);
				float magnitude = glm::length(screen_axis);

				const Maths::Ray r1 = camera->get_ray(mouse->orig_pos);
				const Maths::Ray r2 = camera->get_ray(mouse->curr_pos);
				if (game_mode == EGameMode::EDITOR)
					gizmo->process(r1, r2);
			}
		}

		if (game_mode == EGameMode::EDITOR || free_camera_movement)
			camera->process_keyboard_movement(keyboard, time_delta);
		// I just realised there is a MUCH more efficient method of doing this
		// all we need to do is find intersection point of ray with plane of tileset
		// and check if that point is within bounds of tileset, then we can calculate hovered tile coord from that point
		// and take into account gaps between tiles as well, this is way more efficient than checking ray intersection with every single tile's collider
		const auto hover_result = ecs.process_hover(get_mouse_ray());
		if (hover_result.prev_hovered)
		{
			unhighlight_object(*get_object(*hover_result.prev_hovered));
		}

		if (hover_result.new_hovered)
		{
			highlight_object(*get_object(*hover_result.new_hovered));
		}

	}

	if (!is_paused())
	{
		if (game_mode == EGameMode::NORMAL && active_player)
		{
			active_player->pre_update(keyboard, *camera, ecs, time_delta);
		}
		application->on_pre_tick(*this, time_delta);
		ecs.process(time_delta);
		experimental->process(time_delta);
		application->on_tick(*this, time_delta);
		application->on_post_tick(*this, time_delta);
		if (game_mode == EGameMode::NORMAL && active_player)
			camera->update_follow();
	}
	camera->sync_audio_listener();
	publish_completed_render_frame();
}

void GameEngine::set_game_mode(const EGameMode mode)
{
	if (game_mode == mode)
		return;
	if (mode == EGameMode::NORMAL)
	{
		std::vector<PlayerCharacter*> players;
		for (const auto& [_, object] : objects)
			if (auto* player = dynamic_cast<PlayerCharacter*>(object.get()))
				players.push_back(player);
		std::ranges::sort(players, {}, [](const PlayerCharacter* player)
		{
			return player->get_id().get_underlying();
		});
		if (players.empty())
		{
			if (!application->allows_playerless_normal_mode())
			{
				LOG_WARNING(Utility::get_logger(),
					"Cannot enter normal game mode without a PlayerCharacter");
				return;
			}
			active_player = nullptr;
		}
		else
		{
			const auto current = std::ranges::find(players, active_player);
			active_player = current == players.end() || std::next(current) == players.end()
				? players.front() : *std::next(current);
		}
	}
	game_mode = mode;
	ui_host->set_layers_active(runtime_options.ui && game_mode == EGameMode::EDITOR,
		runtime_options.ui && game_mode == EGameMode::NORMAL);
	if (game_mode == EGameMode::EDITOR)
	{
		camera->stop_follow();
		window->set_cursor_captured(false);
		return;
	}
	// Gizmo children are ordinary overlay renderables, so hiding the selected
	// gizmo also removes it from the graphics pass outside editor mode.
	gizmo->deselect();
	if (active_player)
	{
		camera->follow(
			*active_player,
			active_player->get_definition().camera_focus_offset,
			active_player->get_definition().camera_horizontal_offset);
	}
	window->set_cursor_captured(normal_mode_cursor_captured);
	mouse->update_pos();
}

void GameEngine::toggle_game_mode()
{
	set_game_mode(game_mode == EGameMode::EDITOR
		? EGameMode::NORMAL : EGameMode::EDITOR);
}

void GameEngine::set_render_mode(const ERenderMode mode)
{
	render_view_state.render_mode = mode == ERenderMode::RAYTRACING
		? ERenderMode::RASTERIZED
		: mode;
}

void GameEngine::set_exposure_ev(const float exposure_ev)
{
	render_view_state.exposure_ev = std::clamp(exposure_ev, -10.0f, 10.0f);
}

void GameEngine::shutdown_impl()
{
	if (should_shutdown.exchange(true))
		return;
	graphics_engine->get_recording_session().stop();
	graphics_engine->request_shutdown();
	if (runtime_options.frame_capture)
		runtime_options.frame_capture->cancel_all();
}

GameEngine::~GameEngine() = default;

Object& GameEngine::spawn_object(std::shared_ptr<Object>&& object)
{
	if (objects.contains(object->get_id()))
		throw std::runtime_error("GameEngine::spawn_object: duplicate object id");
	auto it = objects.emplace(object->get_id(), std::move(object));
	Object& new_obj = *(it.first->second);
	ecs.add_object(new_obj);

	// TODO: restore bone visualizers using skeletal renderable attachments.

	return new_obj;
}

RenderableID GameEngine::attach_renderable(
	const ObjectID object_id,
	Renderable renderable,
	const std::optional<SkeletonID> skeleton_id)
{
	validate_renderable_resources(renderable);
	return ecs.add_renderable(std::move(renderable), object_id, skeleton_id);
}

std::vector<RenderableID> GameEngine::attach_renderables(
	const ObjectID object_id,
	std::vector<Renderable> renderables,
	const std::optional<SkeletonID> skeleton_id)
{
	for (const auto& renderable : renderables)
		validate_renderable_resources(renderable);
	return ecs.add_renderables(std::move(renderables), object_id, skeleton_id);
}

void GameEngine::spawn_cubemap(
	std::optional<std::filesystem::path> environment_lighting_asset)
{
	constexpr std::array skybox_faces{ "right", "left", "top", "bottom", "front", "back" };
	if (!environment_lighting_asset)
	{
		const auto engine_resources = ResourcePaths::get_engine_paths().resources.lexically_normal();
		const bool uses_engine_defaults = std::ranges::all_of(skybox_faces, [&](const char* face) {
			const auto texture = ResourcePaths::get_texture(fmt::format("skybox/{}.jpg", face)).lexically_normal();
			const auto relative = texture.lexically_relative(engine_resources);
			return !relative.empty() && !relative.is_absolute()
				&& *relative.begin() != std::filesystem::path("..");
		});
		const auto default_environment = ResourcePaths::get_engine_paths().environment_lighting;
		if (uses_engine_defaults && std::filesystem::is_regular_file(default_environment))
			environment_lighting_asset = default_environment;
	}
	Renderable renderable;
	renderable.pipeline_render_type = ERenderType::CUBEMAP;
	renderable.casts_shadow = false;
	renderable.environment_lighting_asset = std::move(environment_lighting_asset);
	auto mesh_owner = ecs.get_mesh_system().add(MeshFactory::cube(MeshFactory::EVertexType::COLOR));
	renderable.mesh_owner = std::move(mesh_owner);
	for (const auto texture_name : skybox_faces)
	{
		const auto name = fmt::format("engine/skybox/{}", texture_name);
		AssetLoadOptions options;
		options.name = name;
		assets().load_asset(fmt::format("textures/skybox/{}.jpg", texture_name), options);
		renderable.material_owners.push_back(assets().acquire_texture(ecs, name));
	}
	auto& object = spawn_object<Object>();
	attach_renderable(object.get_id(), std::move(renderable));
}

void GameEngine::validate_renderable_resources(const Renderable& renderable) const
{
	if (!renderable.mesh_owner || !ecs.get_mesh_system().contains(renderable.get_mesh_id()))
		throw std::runtime_error("GameEngine::attach_renderable: mesh owner is missing or invalid");
	for (const auto& material_owner : renderable.material_owners)
	{
		if (!material_owner || !ecs.get_material_system().contains(material_owner->get_id()))
			throw std::runtime_error("GameEngine::attach_renderable: material owner is missing or invalid");
	}
}

Object & GameEngine::spawn_particle_emitter(const ParticleEmitterConfig & config)
{
	auto& obj = spawn_object<Object>();
	attach_renderable(obj.get_id(), Renderable::make_default(ecs));
	ecs.get_transformation(obj.get_id()).set_scale(glm::vec3(0.2f));
	obj.set_visibility(false);
	ecs.spawn_particle_emitter(obj.get_id(), config);
	return obj;
}

void GameEngine::delete_object(ObjectID id)
{
	if (!objects.contains(id) || !pending_deletions.insert(id).second)
		return;
	entities_to_delete.push(id);
}

void GameEngine::process_objs_to_delete()
{
	while (!entities_to_delete.empty())
	{
		const ObjectID id = entities_to_delete.front();
		entities_to_delete.pop();
		pending_deletions.erase(id);
		if (!objects.contains(id))
			continue;

		// TODO: fix visualisers
		// if (ecs.has_skeletal_component(id))
		// {
		// 	const auto& bone_visualisers = ecs.get_skeletal_component(id).get_visualisers();
		// 	for (const auto bone_visualiser : bone_visualisers)
		// 	{
		// 		delete_object(bone_visualiser);
		// 	}
		// }

		ecs.remove_clickable_entity(id);
		const Object& object = *get_object(id);
		if (&object == active_player)
		{
			set_game_mode(EGameMode::EDITOR);
			active_player = nullptr;
		}
		ecs.remove_object(id);
		objects.erase(id);
		render_view_state.stenciled_objects.erase(id);
	}
}

void GameEngine::reset_scene()
{
	reset_scene_state();
}

void GameEngine::reset_scene_state()
{
	gizmo->deselect();

	camera->stop_follow();
	ecs.reset_preserving_transient_transformations();
	std::erase_if(objects, [](const auto& entry) {
		return !entry.second->is_transient();
	});
	active_player = nullptr;
	game_mode = EGameMode::EDITOR;
	ui_host->set_layers_active(true, false);
	entities_to_delete = {};
	pending_deletions.clear();
	render_view_state.stenciled_objects.clear();
	render_view_state.exposure_ev = 0.0f;
	render_view_state.shadows_enabled = true;
	tile_renderable.reset();
	configure_ecs();
	for (const auto& [_, object] : objects)
		if (!ecs.has_object(object->get_id()))
			ecs.add_object(*object);
	gizmo->register_colliders();

	camera->set_mode(Camera::Mode::ORBIT);
	camera->look_at(Maths::zero_vec, glm::vec3(0.0f, 3.0f, -3.0f));
}

void GameEngine::highlight_object(const Object& object)
{
	render_view_state.stenciled_objects.insert(object.get_id());
}

void GameEngine::unhighlight_object(const Object& object)
{
	render_view_state.stenciled_objects.erase(object.get_id());
}

RenderableID GameEngine::set_renderable_pbr_material(
	const RenderableID renderable_id,
	const glm::vec4 base_color_factor,
	const float metallic_factor,
	const float roughness_factor)
{
	if (!ecs.has_renderable(renderable_id))
		throw std::runtime_error("GameEngine::set_renderable_pbr_material: renderable not found");
	const auto& renderable = ecs.get_renderable(renderable_id).renderable;
	const PbrMatGroup current(renderable.material_owners);
	return set_renderable_pbr_material(renderable_id, PbrMaterialEdit{
		.base_color_factor = base_color_factor,
		.metallic_factor = metallic_factor,
		.roughness_factor = roughness_factor,
		.normal_scale = current.pbr().data.normal_scale,
		.alpha_mode = current.pbr().properties.alpha_mode,
		.alpha_cutoff = current.pbr().properties.alpha_cutoff,
		.double_sided = current.pbr().properties.double_sided,
		.emissive_factor = current.pbr().properties.emissive_factor,
		.occlusion_strength = current.pbr().properties.occlusion_strength,
	});
}

RenderableID GameEngine::set_renderable_pbr_material(
	const RenderableID renderable_id,
	const PbrMaterialEdit& edit)
{
	if (!ecs.has_renderable(renderable_id))
		throw std::runtime_error("GameEngine::set_renderable_pbr_material: renderable not found");
	auto renderable = ecs.get_renderable(renderable_id).renderable;
	const PbrMatGroup current_group(renderable.material_owners);
	const auto& current = current_group.pbr();
	auto slots = current.textures;
	std::vector<MaterialHandle> replacement_textures;

	std::optional<ImportedPbrMaterialOverride> material_override;
	if (const auto* previous = ecs.provenance().material_override(
		renderable.material_owners.front()->get_id()))
		material_override = *previous;
	else if (const auto* source = ecs.provenance().material(
		renderable.material_owners.front()->get_id()); source
		&& source->kind == EExternalResourceKind::Model && source->image < 0)
		material_override = ImportedPbrMaterialOverride{
			.source = *source,
			.original = {
				.base_color_factor = current.data.base_color_factor,
				.metallic_factor = current.data.metallic_factor,
				.roughness_factor = current.data.roughness_factor,
				.normal_scale = current.data.normal_scale,
				.properties = current.properties,
				.textures = current.textures,
			},
		};

	const bool textured_pipeline = renderable.pipeline_render_type == ERenderType::STANDARD
		|| renderable.pipeline_render_type == ERenderType::SKINNED;
	if (edit.normal_texture.action == PbrTextureEdit::Action::Replace
		&& !supports_tangent_space_normal_mapping(renderable.mesh_owner->get()))
		throw std::runtime_error(
			"GameEngine::set_renderable_pbr_material: normal maps require valid mesh tangents");
	const auto apply_texture = [&](
		const PbrTextureEdit& texture_edit,
		const ETextureSemantic semantic,
		std::optional<PbrMaterial::TextureBinding>& slot,
		std::optional<PbrTextureOverride> ImportedPbrMaterialOverride::* override_slot,
		const bool allows_overlays = false)
	{
		if (texture_edit.action == PbrTextureEdit::Action::Keep)
			return;
		if (!textured_pipeline && texture_edit.action != PbrTextureEdit::Action::Clear)
			throw std::runtime_error(
				"GameEngine::set_renderable_pbr_material: mesh has no editable texture coordinates");
		if (texture_edit.action == PbrTextureEdit::Action::Clear)
		{
			slot.reset();
			if (material_override)
				(*material_override).*override_slot = PbrTextureOverride{
					.mode = PbrTextureOverride::Mode::Cleared };
			return;
		}
		MaterialHandle owner;
		auto sampler = PbrMaterial::TextureSampler::repeat();
		if (texture_edit.action == PbrTextureEdit::Action::AppendOverlays)
		{
			if (!allows_overlays || !slot)
				throw std::invalid_argument("Base-color overlays require an existing base-color texture");
			if (texture_edit.overlays.empty())
				return;
			const auto& base_owner = current_group.texture_owner(*slot);
			const auto& base = dynamic_cast<const SampledMaterial&>(base_owner->get());
			std::vector<TextureCompositionLayer> layers;
			if (const auto* composition = dynamic_cast<const CompositedTextureMaterial*>(&base))
				layers = composition->layers;
			else
				layers.push_back({ .source = base_owner });
			if (texture_edit.overlays.size() > CSTS::MAX_TEXTURE_COMPOSITION_LAYERS - layers.size())
				throw std::invalid_argument("Base-color overlay layer limit exceeded");
			for (const auto& overlay : texture_edit.overlays)
				layers.push_back({
					.source = assets().acquire_texture(
						ecs, overlay.texture_asset, ETextureSemantic::COLOR),
					.centre = overlay.centre,
					.scale = overlay.scale,
					.rotation_radians = overlay.rotation_radians,
					.tint = overlay.tint,
					.opacity = overlay.opacity,
				});
			owner = ecs.get_material_system().add(std::make_unique<CompositedTextureMaterial>(
				base.width, base.height, std::move(layers)));
			sampler = slot->sampler;
		}
		else
		{
			if (texture_edit.source.empty())
				throw std::runtime_error(
					"GameEngine::set_renderable_pbr_material: replacement texture name is empty");
			owner = assets().acquire_texture(
				ecs, texture_edit.source, semantic);
		}
		slot = PbrMaterial::TextureBinding{
			owner->get_id(), sampler };
		if (material_override)
			(*material_override).*override_slot = PbrTextureOverride{
				.mode = PbrTextureOverride::Mode::Replaced,
				.texture = owner->get_id(),
				.sampler = sampler,
			};
		replacement_textures.push_back(std::move(owner));
	};
	apply_texture(edit.base_color_texture, ETextureSemantic::COLOR,
		slots.base_color, &ImportedPbrMaterialOverride::base_color_texture, true);
	apply_texture(edit.metallic_roughness_texture, ETextureSemantic::LINEAR,
		slots.metallic_roughness, &ImportedPbrMaterialOverride::metallic_roughness_texture);
	apply_texture(edit.normal_texture, ETextureSemantic::NORMAL,
		slots.normal, &ImportedPbrMaterialOverride::normal_texture);
	apply_texture(edit.emissive_texture, ETextureSemantic::COLOR,
		slots.emissive, &ImportedPbrMaterialOverride::emissive_texture);
	apply_texture(edit.occlusion_texture, ETextureSemantic::LINEAR,
		slots.occlusion, &ImportedPbrMaterialOverride::occlusion_texture);

	if (material_override)
	{
		const auto& original = material_override->original;
		material_override->base_color_factor = glm::any(glm::notEqual(
			original.base_color_factor, edit.base_color_factor))
			? std::optional(edit.base_color_factor) : std::nullopt;
		material_override->metallic_factor = original.metallic_factor != edit.metallic_factor
			? std::optional(edit.metallic_factor) : std::nullopt;
		material_override->roughness_factor = original.roughness_factor != edit.roughness_factor
			? std::optional(edit.roughness_factor) : std::nullopt;
		material_override->normal_scale = original.normal_scale != edit.normal_scale
			? std::optional(edit.normal_scale) : std::nullopt;
		material_override->alpha_mode = original.properties.alpha_mode != edit.alpha_mode
			? std::optional(edit.alpha_mode) : std::nullopt;
		material_override->alpha_cutoff = original.properties.alpha_cutoff != edit.alpha_cutoff
			? std::optional(edit.alpha_cutoff) : std::nullopt;
		material_override->double_sided = original.properties.double_sided != edit.double_sided
			? std::optional(edit.double_sided) : std::nullopt;
		material_override->emissive_factor = glm::any(glm::notEqual(
			original.properties.emissive_factor, edit.emissive_factor))
			? std::optional(edit.emissive_factor) : std::nullopt;
		material_override->occlusion_strength =
			original.properties.occlusion_strength != edit.occlusion_strength
			? std::optional(edit.occlusion_strength) : std::nullopt;
		if (slots.base_color == original.textures.base_color)
			material_override->base_color_texture.reset();
		if (slots.metallic_roughness == original.textures.metallic_roughness)
			material_override->metallic_roughness_texture.reset();
		if (slots.normal == original.textures.normal)
			material_override->normal_texture.reset();
		if (slots.emissive == original.textures.emissive)
			material_override->emissive_texture.reset();
		if (slots.occlusion == original.textures.occlusion)
			material_override->occlusion_texture.reset();
	}

	auto material = std::make_unique<PbrMaterial>(
		edit.base_color_factor,
		edit.metallic_factor,
		edit.roughness_factor,
		slots,
		edit.normal_scale,
		PbrMaterial::Properties{
			.alpha_mode = edit.alpha_mode,
			.alpha_cutoff = edit.alpha_cutoff,
			.double_sided = edit.double_sided,
			.emissive_factor = edit.emissive_factor,
			.occlusion_strength = edit.occlusion_strength,
		});
	auto material_owner = ecs.get_material_system().add(std::move(material));
	const MaterialID material_id = material_owner->get_id();
	std::vector<MaterialHandle> owners{ material_owner };
	const auto retain_slot = [&](const std::optional<PbrMaterial::TextureBinding>& slot)
	{
		if (!slot || std::ranges::any_of(owners, [&slot](const MaterialHandle& owner)
			{ return owner->get_id() == slot->texture; }))
			return;
		const auto replacement = std::ranges::find_if(
			replacement_textures, [&slot](const MaterialHandle& owner)
			{ return owner->get_id() == slot->texture; });
		owners.push_back(replacement != replacement_textures.end()
			? *replacement : current_group.texture_owner(*slot));
	};
	retain_slot(slots.base_color);
	retain_slot(slots.metallic_roughness);
	retain_slot(slots.normal);
	retain_slot(slots.emissive);
	retain_slot(slots.occlusion);
	renderable.material_owners = std::move(owners);
	if (material_override)
		ecs.provenance().register_material_override(material_id, std::move(*material_override));
	return ecs.replace_renderable(renderable_id, std::move(renderable));
}

RenderableID GameEngine::composite_renderable_base_color(
	const RenderableID renderable_id,
	const std::vector<TextureCompositionOverlay>& overlays)
{
	if (!ecs.has_renderable(renderable_id))
		throw std::runtime_error("GameEngine::composite_renderable_base_color: renderable not found");
	if (overlays.empty())
		return renderable_id;
	const PbrMatGroup materials(ecs.get_renderable(renderable_id).renderable.material_owners);
	const auto& current = materials.pbr();
	return set_renderable_pbr_material(renderable_id, PbrMaterialEdit{
		.base_color_factor = current.data.base_color_factor,
		.metallic_factor = current.data.metallic_factor,
		.roughness_factor = current.data.roughness_factor,
		.normal_scale = current.data.normal_scale,
		.alpha_mode = current.properties.alpha_mode,
		.alpha_cutoff = current.properties.alpha_cutoff,
		.double_sided = current.properties.double_sided,
		.emissive_factor = current.properties.emissive_factor,
		.occlusion_strength = current.properties.occlusion_strength,
		.base_color_texture = {
			.action = PbrTextureEdit::Action::AppendOverlays,
			.overlays = overlays,
		},
	});
}

uint32_t GameEngine::get_window_width()
{
	return window->get_width();
}

uint32_t GameEngine::get_window_height()
{
	return window->get_height();
}

Maths::Ray GameEngine::get_mouse_ray() const
{
	return camera->get_ray(mouse->get_curr_pos());
}

Gizmo& GameEngine::get_gizmo() { return *gizmo; }

void GameEngine::save_scene(const std::string_view save_name) const
{
	const auto path = SaveFileStore(Utility::get_saves_path()).path_for_overwrite(save_name);
	std::filesystem::create_directories(path.parent_path());
	const auto nonce = std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
	const auto staging = path.parent_path() / (".krisp-save-stage-" + nonce);
	const auto backup = path.parent_path() / (".krisp-save-backup-" + nonce);
	std::filesystem::create_directory(staging);
	const auto remove_without_throwing = [](const std::filesystem::path& target)
	{
		std::error_code ignored;
		std::filesystem::remove_all(target, ignored);
	};
	try
	{
		Serializer document;
		SceneResourceWriter resources(document, ecs, staging);
		auto engine_state = document.map("engine");
		engine_state.write("paused", paused);
		engine_state.write("game_mode", static_cast<int>(game_mode));
		engine_state.write("camera_orbit_with_right_mouse", camera_orbit_with_right_mouse);
		auto render_settings = document.map("render_settings");
		render_settings.write("exposure_ev", render_view_state.exposure_ev);
		auto saved_camera = document.map("camera");
		camera->serialize(saved_camera);
		auto saved_objects = document.sequence("objects");
		for (const auto &[_, object] : objects)
		{
			if (object->is_transient())
				continue;
			if (!TypeRegistry::contains(object->serialization_type()))
				throw SerializationError("Unsupported object type at $.objects: " +
				                         std::string(object->serialization_type()));
			auto saved = saved_objects.append_map();
			object->serialize(saved);
		}
		auto saved_ecs = document.map("ecs");
		ecs.serialize(saved_ecs, resources);
		auto saved_application = document.map("application");
		application->serialize_scene(saved_application);

		const auto temporary = staging / "scene.yaml.tmp";
		{
			std::ofstream stream(temporary, std::ios::binary | std::ios::trunc);
			if (!stream)
				throw SerializationError("Unable to open scene temporary file: " + temporary.string());
			stream << document.emit();
			if (!stream)
				throw SerializationError("Unable to write scene temporary file: " + temporary.string());
		}
		std::filesystem::rename(temporary, staging / "scene.yaml");
		if (std::filesystem::exists(path))
			std::filesystem::rename(path, backup);
		try
		{
			std::filesystem::rename(staging, path);
		} catch (...)
		{
			if (std::filesystem::exists(backup))
				std::filesystem::rename(backup, path);
			throw;
		}
		remove_without_throwing(backup);
	} catch (...)
	{
		remove_without_throwing(staging);
		throw;
	}
}

namespace
{
// Restores a saved scene's objects and ECS state into `target`. The caller keeps
// the returned objects alive for as long as `target` refers to them.
std::vector<std::shared_ptr<Object>> restore_scene_content(
	ECS& target, const Deserializer& document, const std::filesystem::path& directory)
{
	SceneResourceReader resources(target, directory);
	resources.prepare(document);
	std::vector<std::shared_ptr<Object>> restored;
	for (const auto& saved : document.child("objects").elements())
	{
		if (!TypeRegistry::contains(saved.read<std::string>("type")))
			throw SerializationError("Unsupported object type at " + saved.path());
		auto object = TypeRegistry::create(saved.read<std::string>("type"));
		object->deserialize(saved);
		// Transient engine objects keep their transformations across a scene reset.
		if (target.has_transformation(object->get_id()))
			throw SerializationError("Duplicate object id at " + saved.path());
		target.add_object(*object);
		restored.push_back(std::move(object));
	}
	target.deserialize(document.child("ecs"), resources);
	return restored;
}
}

void GameEngine::load_scene(const std::string_view save_name)
{
	const auto path = SaveFileStore(Utility::get_saves_path()).path_for_overwrite(save_name);
	std::ifstream stream(path / "scene.yaml", std::ios::binary);
	if (!stream)
		throw SerializationError("Unable to open scene: " + (path / "scene.yaml").string());
	std::ostringstream contents;
	contents << stream.rdbuf();
	const auto document = Deserializer::parse(contents.str());

	// Read and check everything before the current scene is touched, so a
	// malformed save leaves it intact. Application scene state is restored last
	// and cannot be checked in advance.
	const auto engine_state = document.child("engine");
	const auto saved_paused = engine_state.read<bool>("paused");
	const auto saved_game_mode = Serialization::read_enum<EGameMode>(engine_state, "game_mode");
	const auto saved_orbit_with_right_mouse = engine_state.read<bool>("camera_orbit_with_right_mouse");
	const auto saved_exposure_ev = document.child("render_settings").read<float>("exposure_ev");
	const auto saved_view = Camera::read_saved_view(document.child("camera"));
	{
		std::vector<std::shared_ptr<Object>> dry_run_objects;
		ECS dry_run = ecs.make_scene_dry_run();
		dry_run_objects = restore_scene_content(dry_run, document, path);
	}

	reset_scene_state();
	for (auto& object : restore_scene_content(ecs, document, path))
	{
		const auto id = object->get_id();
		objects.emplace(id, std::move(object));
	}
	paused = saved_paused;
	camera_orbit_with_right_mouse = saved_orbit_with_right_mouse;
	set_exposure_ev(saved_exposure_ev);
	camera->restore_view(saved_view);
	set_game_mode(saved_game_mode);
	application->deserialize_scene(*this, document.child("application"));
	application->on_scene_loaded(*this);
}

void GameEngine::clear_input_state()
{
	keyboard = Keyboard{};
	mouse->lmb_down = false;
	mouse->rmb_down = false;
	mouse->mmb_down = false;
	mouse->update_pos();
}
