#pragma once

#include "pickable_entities.hpp"


class ClickableSystem
{
public:
	ClickableSystem(const ObjectRegistry& objects, const PhysicsSystem& physics) :
		entities(objects, physics, "Clickable", "clickable_system") {}

	void add_clickable_entity(EntityID id) { entities.add(id); }
	void remove_clickable_entity(EntityID id) { entities.remove(id); }

	DetectedEntityCollision check_any_entity_clicked(const Maths::Ray& ray) const
	{
		return entities.raycast(ray);
	}
	void serialize(Serializer& out) const { entities.serialize(out); }
	void deserialize(const Deserializer& in) { entities.deserialize(in); }

private:
	PickableEntities entities;
};
