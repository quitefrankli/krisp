#include "renderable_system.hpp"

#include "object_registry.hpp"
#include "transformation_system.hpp"
#include "mesh_system.hpp"
#include "material_system.hpp"
#include "skeletal.hpp"
#include "serialization/resource_provenance.hpp"
#include "serialization/scene_resources.hpp"
#include "serialization/serialization_helpers.hpp"
#include "serialization/serializer.hpp"
#include "renderable/material_group.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <ranges>
#include <stdexcept>

RenderableSystem::RenderableSystem(const ObjectRegistry& objects, const TransformationSystem& transforms,
	const ResourceProvenance& provenance, const MeshSystem& meshes,
	const MaterialSystem& materials, const SkeletalSystem& skeletons) :
	objects(&objects),
	transforms(&transforms),
	resource_provenance(&provenance),
	meshes(&meshes),
	materials(&materials),
	skeletons(&skeletons)
{
}

void RenderableSystem::validate_attachment(
	const Renderable& renderable,
	const std::optional<ObjectID> object_id,
	const std::optional<SkeletonID> skeleton_id) const
{
	if (object_id && !objects->contains(*object_id))
		throw std::out_of_range("RenderableSystem: object group not found");
	if (skeleton_id && !skeletons->has_skeleton(*skeleton_id))
		throw std::out_of_range("RenderableSystem: skeleton not found");
	if (is_skinned_render_type(renderable.pipeline_render_type) != skeleton_id.has_value())
		throw std::invalid_argument(
			"RenderableSystem: skinned renderables require exactly one skeleton binding");
	if (renderable.shading_mode != EShadingMode::LIT
		&& renderable.shading_mode != EShadingMode::UNLIT)
		throw std::invalid_argument("RenderableSystem: unknown shading mode");
	if (renderable.shading_mode == EShadingMode::UNLIT
		&& renderable.pipeline_render_type != ERenderType::COLOR
		&& renderable.pipeline_render_type != ERenderType::STANDARD
		&& renderable.pipeline_render_type != ERenderType::SKINNED_COLOR
		&& renderable.pipeline_render_type != ERenderType::SKINNED)
		throw std::invalid_argument(
			"RenderableSystem: unlit shading requires a PBR vertex layout");
	if (!std::isfinite(renderable.opacity)
		|| renderable.opacity < 0.0f || renderable.opacity > 1.0f)
		throw std::invalid_argument(
			"RenderableSystem: opacity must be finite and in [0, 1]");
	if (!meshes->owns(renderable.mesh_owner))
		throw std::invalid_argument("RenderableSystem: mesh belongs to another ECS");
	for (const auto& material : renderable.material_owners)
		if (!materials->owns(material))
			throw std::invalid_argument("RenderableSystem: material belongs to another ECS");
	if (renderable.pipeline_render_type == ERenderType::COLOR
		|| renderable.pipeline_render_type == ERenderType::STANDARD
		|| renderable.pipeline_render_type == ERenderType::SKINNED_COLOR
		|| renderable.pipeline_render_type == ERenderType::SKINNED)
	{
		const PbrMatGroup materials(renderable.material_owners);
		const auto& mesh = renderable.mesh_owner->get();
		if ((renderable.pipeline_render_type == ERenderType::STANDARD
				&& !dynamic_cast<const TexMesh*>(&mesh))
			|| (renderable.pipeline_render_type == ERenderType::SKINNED
				&& !dynamic_cast<const SkinnedMesh*>(&mesh)))
			throw std::invalid_argument(
				"RenderableSystem: textured PBR pipeline and mesh vertex layout do not match");
		const bool textured_pipeline = renderable.pipeline_render_type == ERenderType::STANDARD
			|| renderable.pipeline_render_type == ERenderType::SKINNED;
		if (!textured_pipeline && materials.pbr().has_textures())
			throw std::invalid_argument(
				"RenderableSystem: factor-only pipeline cannot use PBR texture slots");
		if (materials.pbr().textures.normal
			&& !supports_tangent_space_normal_mapping(mesh))
			throw std::invalid_argument(
				"RenderableSystem: normal maps require a valid mesh tangent basis");
	}
}

std::uint64_t RenderableSystem::next_topology_revision()
{
	static std::atomic<std::uint64_t> next{ 1 };
	return next.fetch_add(1, std::memory_order_relaxed);
}

void RenderableSystem::index(const RenderableID id, const RenderableAttachment& attachment)
{
	topology_revision = next_topology_revision();
	if (attachment.object_id)
		object_renderables[*attachment.object_id].push_back(id);
	if (attachment.skeleton_id)
		++skeleton_renderable_counts[*attachment.skeleton_id];
}

void RenderableSystem::unindex(const RenderableID id, const RenderableAttachment& attachment)
{
	topology_revision = next_topology_revision();
	if (attachment.object_id)
	{
		const auto group = object_renderables.find(*attachment.object_id);
		std::erase(group->second, id);
		if (group->second.empty())
			object_renderables.erase(group);
	}
	if (attachment.skeleton_id)
	{
		const auto count = skeleton_renderable_counts.find(*attachment.skeleton_id);
		if (--count->second == 0)
			skeleton_renderable_counts.erase(count);
	}
}

void RenderableSystem::insert(const RenderableID id, RenderableAttachment attachment)
{
	const auto [it, inserted] = renderables.emplace(id, std::move(attachment));
	if (!inserted)
		throw std::logic_error("RenderableSystem: duplicate renderable ID");
	index(id, it->second);
}

RenderableSystem::AttachmentMap::node_type RenderableSystem::extract(const RenderableID id)
{
	auto node = renderables.extract(id);
	unindex(id, node.mapped());
	return node;
}

RenderableID RenderableSystem::add_renderable(
	Renderable renderable,
	const std::optional<ObjectID> object_id,
	const std::optional<SkeletonID> skeleton_id)
{
	validate_attachment(renderable, object_id, skeleton_id);
	const auto id = RenderableID::generate_new_id();
	insert(id, RenderableAttachment{
		.renderable = std::move(renderable),
		.object_id = object_id,
		.skeleton_id = skeleton_id,
	});
	return id;
}

std::vector<RenderableID> RenderableSystem::add_renderables(
	std::vector<Renderable> values,
	const std::optional<ObjectID> object_id,
	const std::optional<SkeletonID> skeleton_id)
{
	for (const auto& renderable : values)
		validate_attachment(renderable, object_id, skeleton_id);
	std::vector<RenderableID> ids;
	ids.reserve(values.size());
	for (auto& renderable : values)
		ids.push_back(add_renderable(std::move(renderable), object_id, skeleton_id));
	return ids;
}

RenderableID RenderableSystem::clone_renderable(
	const RenderableID source_id,
	const std::optional<ObjectID> object_id)
{
	const auto source = renderables.at(source_id);
	const auto clone_id = add_renderable(
		source.renderable, object_id, source.skeleton_id);
	renderables.at(clone_id).visible = source.visible;
	return clone_id;
}

std::vector<RenderableID> RenderableSystem::get_renderable_ids() const
{
	std::vector<RenderableID> ids;
	ids.reserve(renderables.size());
	for (const auto& [id, _] : renderables)
		ids.push_back(id);
	std::ranges::sort(ids);
	return ids;
}

std::vector<RenderableID> RenderableSystem::get_renderable_ids(const ObjectID object_id) const
{
	const auto group = object_renderables.find(object_id);
	if (group == object_renderables.end())
		return {};
	auto ids = group->second;
	std::ranges::sort(ids);
	return ids;
}

void RenderableSystem::notify_removing(const RenderableID id)
{
	for (auto* listener : listeners)
		listener->on_renderable_removed(id);
}

void RenderableSystem::notify_replacing(
	const RenderableID old_id, const RenderableID new_id)
{
	for (auto* listener : listeners)
		listener->on_renderable_replaced(old_id, new_id);
}

bool RenderableSystem::remove_renderable(const RenderableID id)
{
	if (!renderables.contains(id))
		return false;
	notify_removing(id);
	extract(id);
	return true;
}

RenderableID RenderableSystem::replace_renderable(
	const RenderableID id, Renderable renderable)
{
	const auto& attachment = renderables.at(id);
	validate_attachment(renderable, attachment.object_id, attachment.skeleton_id);
	const auto object_id = attachment.object_id;
	const auto skeleton_id = attachment.skeleton_id;
	const bool visible = attachment.visible;
	const RenderableID replacement_id = RenderableID::generate_new_id();
	insert(replacement_id, RenderableAttachment{
		.renderable = std::move(renderable),
		.object_id = object_id,
		.skeleton_id = skeleton_id,
		.visible = visible,
	});
	notify_replacing(id, replacement_id);
	extract(id);
	return replacement_id;
}

RenderableID RenderableSystem::replace_renderable_with_clone(
	const RenderableID target_id,
	const RenderableID source_id)
{
	const auto target = renderables.at(target_id);
	const auto source = renderables.at(source_id);
	validate_attachment(source.renderable, target.object_id, source.skeleton_id);

	const RenderableID replacement_id = RenderableID::generate_new_id();
	insert(replacement_id, RenderableAttachment{
		.renderable = source.renderable,
		.object_id = target.object_id,
		.skeleton_id = source.skeleton_id,
		.visible = target.visible,
	});
	notify_removing(target_id);
	extract(target_id);
	return replacement_id;
}

void RenderableSystem::set_renderable_local_transform(
	const RenderableID id, Maths::Transform transform)
{
	renderables.at(id).renderable.local_transform = std::move(transform);
}

void RenderableSystem::remove_object_renderables(const ObjectID id)
{
	for (const auto renderable_id : get_renderable_ids(id))
		remove_renderable(renderable_id);
}

RenderableSystem::AttachmentMap RenderableSystem::take_renderables_if(
	const std::function<bool(ObjectID)>& predicate)
{
	std::vector<RenderableID> ids;
	for (const auto& [object_id, group] : object_renderables)
		if (predicate(object_id))
			ids.insert(ids.end(), group.begin(), group.end());
	AttachmentMap taken;
	for (const auto id : ids)
		taken.insert(extract(id));
	return taken;
}

void RenderableSystem::restore_renderables(AttachmentMap values)
{
	for (auto& [id, attachment] : values)
		insert(id, std::move(attachment));
}

void RenderableSystem::set_renderable_visibility(const RenderableID id, const bool visible)
{
	renderables.at(id).visible = visible;
}

glm::mat4 RenderableSystem::get_renderable_transform(const RenderableID id) const
{
	const auto& attachment = renderables.at(id);
	const auto local = attachment.renderable.local_transform.get_mat4();
	return attachment.object_id ? transforms->get_transform(*attachment.object_id) * local : local;
}

bool RenderableSystem::get_renderable_visibility(const RenderableID id) const
{
	const auto& attachment = renderables.at(id);
	return attachment.visible
		&& (!attachment.object_id || objects->get(*attachment.object_id).get_visibility());
}

bool RenderableSystem::references_skeleton(const SkeletonID id) const
{
	return skeleton_renderable_counts.contains(id);
}

void RenderableSystem::serialize(Serializer& out, SceneResourceWriter& resources) const
{
	auto entries = out.sequence("renderable_system");
	for (const auto id : get_renderable_ids())
	{
		const auto& attachment = renderables.at(id);
		if (attachment.object_id
			&& transforms->is_transient_transformation(*attachment.object_id))
			continue;
		auto entry = entries.append_map();
		entry.write("renderable_id", id.get_underlying());
		entry.write("name", attachment.renderable.name);
		if (attachment.object_id)
			entry.write("object_id", attachment.object_id->get_underlying());
		else
			entry.write_null("object_id");
		if (attachment.skeleton_id)
		{
			if (const auto* source = resource_provenance->skeleton(*attachment.skeleton_id))
				resources.write_imported_source(entry.map("skeleton_source"), *source);
			else
				entry.write("skeleton_id", attachment.skeleton_id->get_underlying());
		}
		else
			entry.write_null("skeleton_id");
		entry.write("visible", attachment.visible);
		entry.write("render_type", static_cast<int>(attachment.renderable.pipeline_render_type));
		entry.write("shading_mode", static_cast<int>(attachment.renderable.shading_mode));
		entry.write("opacity", attachment.renderable.opacity);
		entry.write("casts_shadow", attachment.renderable.casts_shadow);
		entry.write("render_on_top", attachment.renderable.render_on_top);
		Serialization::write_transform(entry, "local_transform", attachment.renderable.local_transform);

		resources.write_mesh_reference(entry.map("mesh"), attachment.renderable.get_mesh_id());
		auto materials = entry.sequence("materials");
		for (const auto material_id : attachment.renderable.get_material_ids())
			resources.write_material_reference(materials.append_map(), material_id);
	}
}

void RenderableSystem::deserialize(const Deserializer& in, SceneResourceReader& resources)
{
	std::unordered_map<RenderableID, RenderableAttachment> restored;
	const auto entries = in.child("renderable_system").elements();
	for (std::size_t index = 0; index < entries.size(); ++index)
	{
		const auto& entry = entries[index];
		const RenderableID saved_id(entry.read<std::uint64_t>("renderable_id"));
		const auto id = RenderableID::generate_new_id();
		resources.register_renderable_id(saved_id, id);
		Renderable renderable;
		renderable.name = entry.read<std::string>("name");
		renderable.mesh_owner = resources.read_mesh_reference(entry.child("mesh"));
		for (const auto& material : entry.child("materials").elements())
			renderable.material_owners.push_back(resources.read_material_reference(material));
		renderable.pipeline_render_type = Serialization::read_enum<ERenderType>(entry, "render_type");
		renderable.shading_mode = Serialization::read_enum<EShadingMode>(entry, "shading_mode");
		renderable.opacity = entry.read<float>("opacity");
		renderable.casts_shadow = entry.read<bool>("casts_shadow");
		renderable.render_on_top = entry.read<bool>("render_on_top");
		renderable.local_transform = Serialization::read_transform(entry, "local_transform");
		const auto object = entry.child("object_id");
		const auto object_id = object.kind() == SerializationKind::Null
			? std::optional<ObjectID>{} : std::optional<ObjectID>{ ObjectID(object.as<std::uint64_t>()) };
		std::optional<SkeletonID> skeleton_id;
		const auto fields = entry.keys();
		if (std::ranges::find(fields, "skeleton_source") != fields.end())
		{
			skeleton_id = resource_provenance->find_skeleton(
				resources.read_imported_source(entry.child("skeleton_source")));
			if (!skeleton_id)
				throw SerializationError("Missing imported skeleton resource at " + entry.path());
		}
		else if (std::ranges::find(fields, "skeleton_id") != fields.end())
		{
			const auto skeleton = entry.child("skeleton_id");
			if (skeleton.kind() != SerializationKind::Null)
				skeleton_id = resources.read_skeleton_id(SkeletonID(skeleton.as<std::uint64_t>()));
		}
		validate_attachment(renderable, object_id, skeleton_id);
		// Duplicate saved IDs are rejected by register_renderable_id; restored IDs are fresh.
		restored.emplace(id, RenderableAttachment{
			.renderable = std::move(renderable),
			.object_id = object_id,
			.skeleton_id = skeleton_id,
			.visible = entry.read<bool>("visible"),
		});
	}
	for (const auto& [id, attachment] : renderables)
		if (attachment.object_id
			&& transforms->is_transient_transformation(*attachment.object_id)
			&& restored.contains(id))
		{
			throw SerializationError(
				"Persistent renderable conflicts with transient renderable "
				+ std::to_string(id.get_underlying()));
		}
	for (auto& [id, attachment] : renderables)
	{
		if (attachment.object_id
			&& transforms->is_transient_transformation(*attachment.object_id))
		{
			restored.emplace(id, std::move(attachment));
		}
		else
			notify_removing(id);
	}
	renderables.clear();
	object_renderables.clear();
	skeleton_renderable_counts.clear();
	for (auto& [id, attachment] : restored)
		insert(id, std::move(attachment));
}
