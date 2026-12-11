#pragma once

#include "skeletal.hpp"
#include "renderable_system.hpp"
#include "equipment.hpp"
#include "light_source.hpp"
#include "clickable.hpp"
#include "hoverable.hpp"
#include "physics/physics.hpp"
#include "particle_system.hpp"
#include "transformation_system.hpp"
#include "object_registry.hpp"
#include "material_system.hpp"
#include "mesh_system.hpp"
#include "serialization/resource_provenance.hpp"

#include <memory>
#include <optional>

class SceneResourceWriter;
class SceneResourceReader;
class AssetRegistry;

// Owns the component systems for a set of objects. Each system receives only
// the systems it depends on. The ECS is not movable because its systems refer
// to each other; reset() rebuilds them in place, so references to systems stay
// valid.
class ECS
{
public:
	ECS();
	ECS(const ECS&) = delete;
	ECS& operator=(const ECS&) = delete;

	void process(const float delta_secs);

	TransformationSystem& transforms() { return systems->transforms; }
	const TransformationSystem& transforms() const { return systems->transforms; }
	RenderableSystem& renderables() { return systems->renderables; }
	const RenderableSystem& renderables() const { return systems->renderables; }
	SkeletalSystem& skeletons() { return systems->skeletons; }
	const SkeletalSystem& skeletons() const { return systems->skeletons; }
	SkeletalAnimationSystem& animations() { return systems->animations; }
	const SkeletalAnimationSystem& animations() const { return systems->animations; }
	EquipmentSystem& equipment() { return systems->equipment; }
	const EquipmentSystem& equipment() const { return systems->equipment; }
	LightSystem& lights() { return systems->lights; }
	const LightSystem& lights() const { return systems->lights; }
	ClickableSystem& clickables() { return systems->clickables; }
	const ClickableSystem& clickables() const { return systems->clickables; }
	HoverableSystem& hoverables() { return systems->hoverables; }
	const HoverableSystem& hoverables() const { return systems->hoverables; }
	PhysicsSystem& physics() { return systems->physics; }
	const PhysicsSystem& physics() const { return systems->physics; }
	ParticleSystem& particles() { return systems->particles; }
	const ParticleSystem& particles() const { return systems->particles; }
	MeshSystem& meshes() { return mesh_system; }
	const MeshSystem& meshes() const { return mesh_system; }
	MaterialSystem& materials() { return material_system; }
	const MaterialSystem& materials() const { return material_system; }
	AssetRegistry& assets();
	ResourceProvenance& provenance() { return resource_provenance; }
	const ResourceProvenance& provenance() const { return resource_provenance; }

	// Used by GameEngine
	void add_object(Object& object);
	void remove_object(const ObjectID id);
	void reset_preserving_transient_transformations();
	// Returns an ECS without this scene's content that shares the asset registry
	// and copies the transient transformations. Restoring a saved scene into it
	// checks the scene, including conflicts with transient entities, without
	// changing this ECS.
	std::unique_ptr<ECS> make_scene_dry_run();

	Object& get_object(const ObjectID id) { return objects.get(id); }
	const Object& get_object(const ObjectID id) const { return objects.get(id); }
	bool has_object(const ObjectID id) const { return objects.contains(id); }
	// Adds a static, query-only body shaped like the entity's renderable meshes,
	// so rays can pick it without it taking part in the simulation.
	void add_mesh_query_body(EntityID id, PhysicsPersistence persistence = PhysicsPersistence::Persistent);

	void serialize(Serializer& out, SceneResourceWriter& resources) const;
	void deserialize(const Deserializer& in, SceneResourceReader& resources);

private:
	// Declared in dependency order; a system may also refer to a later one it
	// does not use while being constructed.
	struct Systems
	{
		Systems(const ObjectRegistry& objects, ResourceProvenance& provenance,
			const MeshSystem& meshes, const MaterialSystem& materials);

		TransformationSystem transforms;
		LightSystem lights;
		PhysicsSystem physics;
		ParticleSystem particles;
		ClickableSystem clickables;
		HoverableSystem hoverables;
		RenderableSystem renderables;
		SkeletalSystem skeletons;
		SkeletalAnimationSystem animations;
		EquipmentSystem equipment;
	};

	void rebuild_systems();

	std::shared_ptr<AssetRegistry> asset_registry;
	MeshSystem mesh_system;
	MaterialSystem material_system;
	ResourceProvenance resource_provenance;
	ObjectRegistry objects;
	std::optional<Systems> systems;
};
