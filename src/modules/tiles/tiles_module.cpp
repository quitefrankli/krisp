#include "tiles_module.hpp"
#include "game_engine.hpp"
#include "entity_component_system/material_system.hpp"
#include "entity_component_system/mesh_system.hpp"
#include "renderable/material.hpp"
#include "renderable/mesh_factory.hpp"


TilesModule::TilesModule(GameEngine& engine) :
	engine(engine),
	tile_system(engine.get_ecs(), [this]() -> Object& { return spawn_tile(); })
{
}

void TilesModule::on_scene_reset(GameEngine&)
{
	tile_system.clear();
	tile_renderable.reset();
}

Object& TilesModule::spawn_tile()
{
	auto& ecs = engine.get_ecs();
	if (!tile_renderable)
	{
		tile_renderable = Renderable{
			.pipeline_render_type = ERenderType::COLOR,
			.mesh_owner = ecs.get_mesh_system().add(MeshFactory::cube()),
			.material_owners = { ecs.get_material_system().add(
				std::make_unique<PbrMaterial>(glm::vec4(0.45f, 0.45f, 0.45f, 1.0f), 0.0f, 1.0f)) },
		};
	}
	auto& object = engine.spawn_object<Object>();
	engine.attach_renderable(object.get_id(), *tile_renderable);
	return object;
}
