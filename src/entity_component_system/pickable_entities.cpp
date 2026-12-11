#include "pickable_entities.hpp"
#include "ecs.hpp"
#include "utility.hpp"
#include "serialization/serializer.hpp"

#include <quill/LogMacros.h>
#include <fmt/core.h>

#include <algorithm>
#include <stdexcept>

void PickableEntities::add(const ECS& ecs, const EntityID id)
{
	if (!ecs.has_object(id))
		throw std::invalid_argument(fmt::format(
			"{}: Entity {} is not registered with the ECS", label, id.get_underlying()));
	if (!ecs.has_rigid_body(id) && !ecs.has_character_controller(id))
		LOG_WARNING(Utility::get_logger(), "{}: Added Entity {} with no physics shape", label, id.get_underlying());
	const auto position = std::ranges::lower_bound(entities, id);
	if (position == entities.end() || *position != id)
		entities.insert(position, id);
}

void PickableEntities::remove(const EntityID id)
{
	const auto position = std::ranges::lower_bound(entities, id);
	if (position != entities.end() && *position == id)
		entities.erase(position);
}

DetectedEntityCollision PickableEntities::raycast(const ECS& ecs, const Maths::Ray& ray) const
{
	return ecs.PhysicsSystem::raycast(ray, entities);
}

void PickableEntities::serialize(Serializer& out) const
{
	auto entries = out.sequence(key);
	for (const auto id : entities)
		entries.append_map().write("entity_id", id.get_underlying());
}

void PickableEntities::deserialize(const ECS& ecs, const Deserializer& in)
{
	std::vector<EntityID> restored;
	const auto entries = in.child(key).elements();
	for (std::size_t index = 0; index < entries.size(); ++index)
	{
		const EntityID id(entries[index].read<std::uint64_t>("entity_id"));
		const auto path = fmt::format("$.{}[{}].entity_id", key, index);
		if (!ecs.has_object(id))
			throw SerializationError(fmt::format("{} entity references missing object at {}", label, path));
		const auto position = std::ranges::lower_bound(restored, id);
		if (position != restored.end() && *position == id)
			throw SerializationError(fmt::format("{} entity is duplicated at {}", label, path));
		restored.insert(position, id);
	}
	entities = std::move(restored);
}
