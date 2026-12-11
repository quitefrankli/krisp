#include "ecs.hpp"
#include "resource_loader/asset_registry.hpp"
#include "serialization/serializer.hpp"
#include "utility.hpp"

#include <quill/LogMacros.h>

#include <vector>


ECS::Systems::Systems(const ObjectRegistry& objects, ResourceProvenance& provenance,
	const MeshSystem& meshes, const MaterialSystem& materials) :
	physics(transforms),
	particles(transforms),
	clickables(objects, physics),
	hoverables(objects, physics),
	renderables(objects, transforms, provenance, meshes, materials, skeletons),
	skeletons(transforms, renderables, provenance),
	animations(skeletons, provenance),
	equipment(transforms, renderables, skeletons)
{
	renderables.add_listener(skeletons);
	renderables.add_listener(equipment);
	skeletons.add_listener(animations);
}

ECS::ECS()
{
	rebuild_systems();
}

void ECS::rebuild_systems()
{
	systems.reset();
	systems.emplace(objects, resource_provenance, mesh_system, material_system);
}

void ECS::process(const float delta_secs)
{
	systems->animations.process(delta_secs);
	systems->skeletons.process(delta_secs);
	systems->physics.process(delta_secs);
	systems->particles.process(delta_secs);
}

void ECS::serialize(Serializer& out, SceneResourceWriter& resources) const
{
	systems->transforms.serialize(out);
	systems->clickables.serialize(out);
	systems->hoverables.serialize(out);
	systems->lights.serialize(out);
	systems->physics.serialize(out, resources);
	systems->skeletons.serialize(out, resources);
	systems->renderables.serialize(out, resources);
	systems->animations.serialize(out, resources);
	systems->equipment.serialize(out);
}

void ECS::deserialize(const Deserializer& in, SceneResourceReader& resources)
{
	systems->transforms.deserialize(in);
	systems->clickables.deserialize(in);
	systems->hoverables.deserialize(in);
	systems->lights.deserialize(in);
	systems->skeletons.deserialize(in, resources);
	systems->renderables.deserialize(in, resources);
	systems->physics.deserialize(in, resources);
	systems->skeletons.deserialize_bone_attachments(in, resources);
	systems->animations.deserialize(in, resources);
	systems->equipment.deserialize(in, resources);
}

void ECS::add_object(Object& object)
{
	objects.add(object);
	systems->transforms.add_transformation(
		object.get_id(),
		object.is_transient()
			? TransformationPersistence::Transient
			: TransformationPersistence::Persistent);
}

void ECS::remove_object(const ObjectID id)
{
	systems->equipment.remove_entity(id);
	systems->skeletons.remove_entity(id);
	systems->renderables.remove_object_renderables(id);
	systems->lights.remove_light_source(id);
	systems->clickables.remove_clickable_entity(id);
	systems->hoverables.remove_hoverable_entity(id);
	systems->physics.remove_entity(id);
	systems->particles.remove_entity(id);
	objects.remove(id);
	systems->transforms.remove_transformation(id);
}

AssetRegistry& ECS::assets()
{
	if (!asset_registry)
		asset_registry = std::make_shared<AssetRegistry>();
	return *asset_registry;
}

std::unique_ptr<ECS> ECS::make_scene_dry_run()
{
	auto result = std::make_unique<ECS>();
	assets();
	result->asset_registry = asset_registry;
	result->transforms() = systems->transforms.snapshot_transient_transformations();
	return result;
}

void ECS::reset_preserving_transient_transformations()
{
	auto transformations = systems->transforms.snapshot_transient_transformations();
	auto renderables = systems->renderables.take_renderables_if([&transformations](const ObjectID id) {
		return transformations.has_transformation(id);
	});
	ObjectRegistry transient_objects;
	for (const auto& [id, object] : objects.all())
		if (transformations.has_transformation(id))
			transient_objects.add(*object);
	objects = std::move(transient_objects);
	resource_provenance = ResourceProvenance{};
	rebuild_systems();
	systems->transforms = std::move(transformations);
	systems->renderables.restore_renderables(std::move(renderables));
}

void ECS::add_mesh_query_body(const EntityID id, const PhysicsPersistence persistence)
{
	MeshPhysicsShape shape;
	for (const auto renderable_id : systems->renderables.get_renderable_ids(id))
	{
		const MeshHandle& mesh = systems->renderables.get_renderable(renderable_id).renderable.mesh_owner;
		if (mesh->get().get_indices().size() >= 3)
			shape.meshes.push_back(mesh);
	}
	if (shape.meshes.empty())
	{
		LOG_WARNING(Utility::get_logger(), "ECS: Entity {} has no triangle mesh to query", id.get_underlying());
		return;
	}
	systems->physics.add_rigid_body(id, RigidBodyDefinition{
		.shape = std::move(shape),
		.participation = PhysicsParticipation::QueryOnly,
		.persistence = persistence,
	});
}
