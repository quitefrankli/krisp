#pragma once

#include "skeletal.hpp"
#include "renderable_system.hpp"
#include "equipment.hpp"
#include "light_source.hpp"
#include "clickable.hpp"
#include "hoverable.hpp"
#include "physics/physics.hpp"
#include "particle_system.hpp"
#include "tile_system.hpp"
#include "transformation_system.hpp"
#include "objects/object.hpp"
#include "material_system.hpp"
#include "mesh_system.hpp"
#include "serialization/resource_provenance.hpp"

#include <unordered_map>
#include <memory>
#include <limits>
#include <span>

class SceneResourceWriter;
class SceneResourceReader;
class AssetRegistry;

class ECS :
	public RenderableSystem,
	public SkeletalSystem,
	public SkeletalAnimationSystem,
	public EquipmentSystem,
	public LightSystem,
	public ClickableSystem,
	public HoverableSystem,
	public PhysicsSystem,
	public ParticleSystem,
	public TileSystem,
	public TransformationSystem
{
public:
	ECS() = default;
	ECS(const ECS&) = delete;
	ECS& operator=(const ECS&) = delete;
	ECS(ECS&&) = default;
	ECS& operator=(ECS&&) = default;

	void process(const float delta_secs);

	virtual ECS& get_ecs() override { return *this; }
	virtual const ECS& get_ecs() const override { return *this; }
	MeshSystem& get_mesh_system() { return mesh_system; }
	const MeshSystem& get_mesh_system() const { return mesh_system; }
	MaterialSystem& get_material_system() { return material_system; }
	const MaterialSystem& get_material_system() const { return material_system; }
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
	ECS make_scene_dry_run();

	// Used by ECSComponents
	Object& get_object(const ObjectID id);
	const Object& get_object(const ObjectID id) const;
	bool has_object(const ObjectID id) const { return objects.contains(id); }
	// Adds a static, query-only body shaped like the entity's renderable meshes,
	// so rays can pick it without it taking part in the simulation.
	void add_mesh_query_body(EntityID id, PhysicsPersistence persistence = PhysicsPersistence::Persistent);

	void serialize(Serializer& out, SceneResourceWriter& resources) const;
	void deserialize(const Deserializer& in, SceneResourceReader& resources);

private:
	std::shared_ptr<AssetRegistry> asset_registry;
	MeshSystem mesh_system;
	MaterialSystem material_system;
	ResourceProvenance resource_provenance;
	std::unordered_map<ObjectID, Object*> objects;
};
