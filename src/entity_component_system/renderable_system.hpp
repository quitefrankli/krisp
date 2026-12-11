#pragma once

#include "identifications.hpp"
#include "renderable_listener.hpp"
#include "mesh_system.hpp"
#include "material_system.hpp"
#include "renderable/renderable.hpp"

#include <cstdint>
#include <optional>
#include <functional>
#include <unordered_map>
#include <vector>


class ObjectRegistry;
class TransformationSystem;
class ResourceProvenance;
class SkeletalSystem;
class Serializer;
class Deserializer;
class SceneResourceWriter;
class SceneResourceReader;

struct RenderableAttachment
{
	Renderable renderable;
	std::optional<ObjectID> object_id;
	std::optional<SkeletonID> skeleton_id;
	bool visible = true;
};

class RenderableSystem
{
public:
	RenderableSystem(const ObjectRegistry& objects, const TransformationSystem& transforms,
		const ResourceProvenance& provenance, const MeshSystem& meshes,
		const MaterialSystem& materials, const SkeletalSystem& skeletons);

	void add_listener(RenderableListener& listener) { listeners.push_back(&listener); }

	RenderableID add_renderable(
		Renderable renderable,
		std::optional<ObjectID> object_id = {},
		std::optional<SkeletonID> skeleton_id = {});
	std::vector<RenderableID> add_renderables(
		std::vector<Renderable> renderables,
		std::optional<ObjectID> object_id = {},
		std::optional<SkeletonID> skeleton_id = {});
	RenderableID clone_renderable(
		RenderableID source_id,
		std::optional<ObjectID> object_id = {});

	bool has_renderable(RenderableID id) const { return renderables.contains(id); }
	const RenderableAttachment& get_renderable(RenderableID id) const { return renderables.at(id); }
	std::vector<RenderableID> get_renderable_ids() const;
	std::vector<RenderableID> get_renderable_ids(ObjectID object_id) const;

	bool remove_renderable(RenderableID id);
	// Structural fields are immutable for an ID. Replacement preserves grouping,
	// skeleton binding, and visibility, but returns a fresh ID.
	RenderableID replace_renderable(RenderableID id, Renderable renderable);
	// Clones the source payload and skeleton binding into the target's object
	// group, preserves target visibility, and deletes the target.
	RenderableID replace_renderable_with_clone(
		RenderableID target_id, RenderableID source_id);
	void set_renderable_local_transform(RenderableID id, Maths::Transform transform);
	void set_renderable_visibility(RenderableID id, bool visible);
	glm::mat4 get_renderable_transform(RenderableID id) const;
	bool get_renderable_visibility(RenderableID id) const;

	bool references_skeleton(SkeletonID id) const;
	// Changes whenever a renderable is added, removed or replaced. Revisions are unique
	// across every ECS, so an unchanged revision means the same renderables.
	std::uint64_t get_renderable_topology_revision() const { return topology_revision; }
	void serialize(Serializer& out, SceneResourceWriter& resources) const;
	void deserialize(const Deserializer& in, SceneResourceReader& resources);

private:
	friend class ECS;
	using AttachmentMap = std::unordered_map<RenderableID, RenderableAttachment>;
	AttachmentMap take_renderables_if(const std::function<bool(ObjectID)>& predicate);
	void restore_renderables(AttachmentMap values);
	void remove_object_renderables(ObjectID id);

	void validate_attachment(const Renderable& renderable,
		std::optional<ObjectID> object_id, std::optional<SkeletonID> skeleton_id) const;
	void notify_removing(RenderableID id);
	void notify_replacing(RenderableID old_id, RenderableID new_id);
	// Every change to `renderables` goes through these to keep the indices below in step.
	void insert(RenderableID id, RenderableAttachment attachment);
	AttachmentMap::node_type extract(RenderableID id);
	void index(RenderableID id, const RenderableAttachment& attachment);
	void unindex(RenderableID id, const RenderableAttachment& attachment);
	static std::uint64_t next_topology_revision();

	const ObjectRegistry* objects;
	const TransformationSystem* transforms;
	const ResourceProvenance* resource_provenance;
	const MeshSystem* meshes;
	const MaterialSystem* materials;
	const SkeletalSystem* skeletons;
	std::vector<RenderableListener*> listeners;
	AttachmentMap renderables;
	std::unordered_map<ObjectID, std::vector<RenderableID>> object_renderables;
	std::unordered_map<SkeletonID, std::size_t> skeleton_renderable_counts;
	std::uint64_t topology_revision = next_topology_revision();
};
