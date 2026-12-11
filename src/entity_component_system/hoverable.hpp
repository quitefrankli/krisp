#pragma once

#include "pickable_entities.hpp"

#include <optional>


class HoverableSystem
{
public:
	HoverableSystem(const ObjectRegistry& objects, const PhysicsSystem& physics) :
		entities(objects, physics, "Hoverable", "hoverable_system") {}

	void add_hoverable_entity(EntityID id) { entities.add(id); }
	void remove_hoverable_entity(EntityID id)
	{
		entities.remove(id);
		if (hovered == id)
			hovered.reset();
	}

	DetectedEntityCollision check_any_entity_hovered(const Maths::Ray& ray) const
	{
		return entities.raycast(ray);
	}

	// Changes in the hovered entity since the previous call.
	struct HoverChange
	{
		std::optional<EntityID> entered;
		std::optional<EntityID> left;
	};
	HoverChange process_hover(const Maths::Ray& ray)
	{
		const auto hit = check_any_entity_hovered(ray);
		const std::optional<EntityID> current = hit.bCollided ? std::optional(hit.id) : std::nullopt;
		if (current == hovered)
			return {};
		HoverChange change{ current, hovered };
		hovered = current;
		return change;
	}

	void serialize(Serializer& out) const { entities.serialize(out); }
	void deserialize(const Deserializer& in)
	{
		entities.deserialize(in);
		hovered.reset();
	}

private:
	PickableEntities entities;
	std::optional<EntityID> hovered;
};
