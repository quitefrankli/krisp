#include "ecs.hpp"
#include "resource_loader/asset_registry.hpp"
#include "serialization/serializer.hpp"
#include "utility.hpp"

#include <quill/LogMacros.h>

#include <vector>


void ECS::process(const float delta_secs)
{
	SkeletalAnimationSystem::process(delta_secs);
	SkeletalSystem::process(delta_secs);
	PhysicsSystem::process(delta_secs);
	ParticleSystem::process(delta_secs);
}

void ECS::serialize(Serializer& out, SceneResourceWriter& resources) const
{
	TransformationSystem::serialize(out);
	ClickableSystem::serialize(out);
	HoverableSystem::serialize(out);
	LightSystem::serialize(out);
	PhysicsSystem::serialize(out, resources);
	SkeletalSystem::serialize(out, resources);
	RenderableSystem::serialize(out, resources);
	SkeletalAnimationSystem::serialize(out, resources);
	EquipmentSystem::serialize(out);
	TileSystem::serialize(out);
}

void ECS::deserialize(const Deserializer& in, SceneResourceReader& resources)
{
	TransformationSystem::deserialize(in);
	ClickableSystem::deserialize(in);
	HoverableSystem::deserialize(in);
	LightSystem::deserialize(in);
	SkeletalSystem::deserialize(in, resources);
	RenderableSystem::deserialize(in, resources);
	PhysicsSystem::deserialize(in, resources);
	SkeletalSystem::deserialize_bone_attachments(in, resources);
	SkeletalAnimationSystem::deserialize(in, resources);
	EquipmentSystem::deserialize(in, resources);
	TileSystem::deserialize(in);
}

void ECS::add_object(Object& object)
{
	objects.emplace(object.get_id(), &object);
	add_transformation(
		object.get_id(),
		object.is_transient()
			? TransformationPersistence::Transient
			: TransformationPersistence::Persistent);
}

void ECS::remove_object(const ObjectID id)
{
	EquipmentSystem::remove_entity(id);
	SkeletalSystem::remove_entity(id);
	RenderableSystem::remove_object_renderables(id);
	LightSystem::remove_entity(id);
	ClickableSystem::remove_entity(id);
	HoverableSystem::remove_entity(id);
	PhysicsSystem::remove_entity(id);
	ParticleSystem::remove_entity(id);
	TileSystem::remove_entity(id);
	objects.erase(id);
	remove_transformation(id);
}

AssetRegistry& ECS::assets()
{
	if (!asset_registry)
		asset_registry = std::make_shared<AssetRegistry>();
	return *asset_registry;
}

ECS ECS::make_scene_dry_run()
{
	ECS result;
	assets();
	result.asset_registry = asset_registry;
	static_cast<TransformationSystem&>(result) = snapshot_transient_transformations();
	return result;
}

void ECS::reset_preserving_transient_transformations()
{
	auto transformations = snapshot_transient_transformations();
	auto renderables = take_renderables_if([&transformations](const ObjectID id) {
		return transformations.has_transformation(id);
	});
	std::unordered_map<ObjectID, Object*> transient_objects;
	for (const auto& [id, object] : objects)
		if (transformations.has_transformation(id))
			transient_objects.emplace(id, object);
	auto meshes = std::move(mesh_system);
	auto materials = std::move(material_system);
	auto assets = std::move(asset_registry);
	*this = ECS{};
	asset_registry = std::move(assets);
	mesh_system = std::move(meshes);
	material_system = std::move(materials);
	static_cast<TransformationSystem&>(*this) = std::move(transformations);
	objects = std::move(transient_objects);
	restore_renderables(std::move(renderables));
}

Object& ECS::get_object(const ObjectID id)
{
	assert(objects.find(id) != objects.end());
	return *objects.at(id);
}

const Object& ECS::get_object(const ObjectID id) const
{
	assert(objects.find(id) != objects.end());
	return *objects.at(id);
}

void ECS::add_mesh_query_body(const EntityID id, const PhysicsPersistence persistence)
{
	MeshPhysicsShape shape;
	for (const auto renderable_id : get_renderable_ids(id))
	{
		const MeshHandle& mesh = get_renderable(renderable_id).renderable.mesh_owner;
		if (mesh->get().get_indices().size() >= 3)
			shape.meshes.push_back(mesh);
	}
	if (shape.meshes.empty())
	{
		LOG_WARNING(Utility::get_logger(), "ECS: Entity {} has no triangle mesh to query", id.get_underlying());
		return;
	}
	add_rigid_body(id, RigidBodyDefinition{
		.shape = std::move(shape),
		.participation = PhysicsParticipation::QueryOnly,
		.persistence = persistence,
	});
}
