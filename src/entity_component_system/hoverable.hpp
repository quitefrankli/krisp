#pragma once

#include "pickable_entities.hpp"

#include <optional>


class HoverableSystem
{
public:
	virtual ECS& get_ecs() = 0;
	virtual const ECS& get_ecs() const = 0;

	void add_hoverable_entity(EntityID id) { entities.add(get_ecs(), id); }
	void remove_hoverable_entity(EntityID id) { entities.remove(id); }

	DetectedEntityCollision check_any_entity_hovered(const Maths::Ray& ray) const
	{
		return entities.raycast(get_ecs(), ray);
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
		entities.deserialize(get_ecs(), in);
		hovered.reset();
	}

protected:
	void remove_entity(EntityID id)
	{
		entities.remove(id);
		if (hovered == id)
			hovered.reset();
	}

private:
	PickableEntities entities{"Hoverable", "hoverable_system"};
	std::optional<EntityID> hovered;
};
