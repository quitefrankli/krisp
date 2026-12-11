#include "game_engine.hpp"

#include "camera.hpp"

#include <glm/vector_relational.hpp>

#include <algorithm>
#include <ranges>
#include <stdexcept>


namespace
{
bool matrices_equal(const glm::mat4& lhs, const glm::mat4& rhs)
{
	for (glm::length_t column = 0; column < 4; ++column)
		if (!glm::all(glm::equal(lhs[column], rhs[column])))
			return false;
	return true;
}

bool renderable_matches(
	const RenderableDefinition& definition,
	const RenderableID id,
	const RenderableAttachment& attachment)
{
	const auto& renderable = attachment.renderable;
	return definition.pipeline_render_type == renderable.pipeline_render_type
		&& definition.shading_mode == renderable.shading_mode
		&& definition.opacity == renderable.opacity
		&& definition.casts_shadow == renderable.casts_shadow
		&& definition.render_on_top == renderable.render_on_top
		&& definition.id == id
		&& definition.object_id == attachment.object_id
		&& definition.skeleton_id == attachment.skeleton_id
		&& definition.mesh_owner == renderable.mesh_owner
		&& definition.material_owners == renderable.material_owners
		&& definition.environment_lighting_asset == renderable.environment_lighting_asset;
}

RenderableDefinition make_renderable_definition(
	const RenderableID id,
	const RenderableAttachment& attachment)
{
	const auto& renderable = attachment.renderable;
	return {
		.pipeline_render_type = renderable.pipeline_render_type,
		.shading_mode = renderable.shading_mode,
		.opacity = renderable.opacity,
		.casts_shadow = renderable.casts_shadow,
		.render_on_top = renderable.render_on_top,
		.id = id,
		.object_id = attachment.object_id,
		.skeleton_id = attachment.skeleton_id,
		.mesh_owner = renderable.mesh_owner,
		.material_owners = renderable.material_owners,
		.environment_lighting_asset = renderable.environment_lighting_asset,
	};
}

bool skeleton_definition_matches(
	const RenderSkeletonDefinition& definition,
	const SkeletalRenderStateSnapshot& snapshot)
{
	if (definition.bones.size() != snapshot.parent_indices.size()
		|| definition.bones.size() != snapshot.inverse_bind_poses.size())
		return false;

	for (size_t index = 0; index < definition.bones.size(); ++index)
		if (definition.bones[index].parent_index != snapshot.parent_indices[index]
			|| !matrices_equal(
				definition.bones[index].inverse_bind_pose,
				snapshot.inverse_bind_poses[index]))
			return false;
	return true;
}
}


RenderableDefinitionPtr GameEngine::get_renderable_definition(
	const RenderableID id,
	const RenderableAttachment& attachment)
{
	const auto cached = renderable_definitions.find(id);
	if (cached != renderable_definitions.end())
	{
		if (!renderable_matches(*cached->second, id, attachment))
			throw std::logic_error(
				"GameEngine: renderable topology changed without replacing its ID");
		return cached->second;
	}

	auto definition = std::make_shared<const RenderableDefinition>(
		make_renderable_definition(id, attachment));
	renderable_definitions.insert_or_assign(id, definition);
	return definition;
}

RenderSkeletonDefinitionPtr GameEngine::get_render_skeleton_definition(
	const SkeletonID id,
	const SkeletalRenderStateSnapshot& snapshot)
{
	const auto cached = render_skeleton_definitions.find(id);
	if (cached != render_skeleton_definitions.end())
	{
		if (!skeleton_definition_matches(*cached->second, snapshot))
			throw std::logic_error(
				"GameEngine: skeleton topology changed without replacing its ID");
		return cached->second;
	}

	std::vector<RenderBoneDefinition> bones;
	bones.reserve(snapshot.parent_indices.size());
	for (size_t index = 0; index < snapshot.parent_indices.size(); ++index)
		bones.push_back({
			.parent_index = snapshot.parent_indices[index],
			.inverse_bind_pose = snapshot.inverse_bind_poses[index],
		});

	auto definition = std::make_shared<const RenderSkeletonDefinition>(RenderSkeletonDefinition{
		.id = id,
		.bones = std::move(bones),
	});
	render_skeleton_definitions.insert_or_assign(id, definition);
	return definition;
}

void GameEngine::refresh_render_topology()
{
	const auto revision = ecs.renderables().get_renderable_topology_revision();
	if (render_topology_revision == revision)
		return;

	render_topology_renderables.clear();
	std::vector<SkeletonID> attached_skeletons;
	for (const RenderableID id : ecs.renderables().get_renderable_ids())
	{
		const auto& attachment = ecs.renderables().get_renderable(id);
		if (attachment.skeleton_id)
			attached_skeletons.push_back(*attachment.skeleton_id);
		render_topology_renderables.push_back(get_renderable_definition(id, attachment));
	}

	std::ranges::sort(attached_skeletons);
	const auto unique_skeletons = std::ranges::unique(attached_skeletons);
	attached_skeletons.erase(unique_skeletons.begin(), attached_skeletons.end());
	render_topology_skeletons.clear();
	for (const SkeletonID id : attached_skeletons)
		render_topology_skeletons.push_back(get_render_skeleton_definition(
			id, ecs.skeletons().get_skeletal_component(id).snapshot_render_state()));

	std::erase_if(renderable_definitions, [this](const auto& entry) {
		return !ecs.renderables().has_renderable(entry.first);
	});
	std::erase_if(render_skeleton_definitions, [this](const auto& entry) {
		return !ecs.skeletons().has_skeleton(entry.first);
	});
	render_topology_revision = revision;
}

RenderFrame GameEngine::build_render_frame()
{
	refresh_render_topology();

	RenderFrame frame;
	frame.frame_number = next_render_frame_number;
	frame.simulation_tick = simulation_tick;
	frame.topology_revision = render_topology_revision;
	frame.view = render_view_state;
	frame.camera = {
		.view = camera->get_view(),
		.projection = camera->get_projection(),
		.position = camera->get_position(),
	};

	frame.renderables.reserve(render_topology_renderables.size());
	for (const auto& definition : render_topology_renderables)
		frame.renderables.push_back({
			.definition = definition,
			.model_transform = ecs.renderables().get_renderable_transform(definition->id),
			.visible = ecs.renderables().get_renderable_visibility(definition->id),
		});

	frame.skeletons.reserve(render_topology_skeletons.size());
	for (const auto& definition : render_topology_skeletons)
		frame.skeletons.push_back({
			.definition = definition,
			.local_transforms = ecs.skeletons().get_skeletal_component(definition->id).snapshot_local_transforms(),
		});

	ecs.particles().prepare_render_data(frame.particles);
	const auto light_ids = ecs.lights().get_light_source_ids();
	frame.lights.reserve(light_ids.size());
	for (const ObjectID light_id : light_ids)
	{
		if (!ecs.has_object(light_id))
			throw std::runtime_error(
				"GameEngine::build_render_frame: light object is missing");
		const LightComponent* component = ecs.lights().get_light_component(light_id);
		validate_light_component(*component);
		frame.lights.push_back(RenderLightState{
			.object_id = light_id,
			.position = glm::vec3(ecs.transforms().get_transform(light_id)[3]),
			.intensity = component->intensity,
			.color = component->color,
			.enabled = component->enabled,
			.casts_shadow = component->casts_shadow,
		});
	}

	++next_render_frame_number;
	return frame;
}

void GameEngine::publish_completed_render_frame()
{
	const auto presentation = window->get_presentation_state();
	if (presentation.framebuffer_width > 0 && presentation.framebuffer_height > 0)
		camera->set_aspect_ratio(static_cast<float>(presentation.framebuffer_width)
			/ static_cast<float>(presentation.framebuffer_height));
	const auto& observation = runtime_options.observation;
	const auto begin_ns = observation && observation->active() ? runtime_now_ns() : 0;
	auto frame = build_render_frame();
	frame.publication_ns = runtime_options.observation ? runtime_now_ns() : 0;
	last_publication_ns = frame.publication_ns;
	graphics_engine->publish_completed_render_frame(
		std::make_shared<const RenderFrame>(std::move(frame)));
	if (begin_ns)
		observation->record_game(RuntimeSample{
			.kind = RuntimeSampleKind::SnapshotConstruction,
			.begin_ns = begin_ns, .end_ns = runtime_now_ns() });
}
