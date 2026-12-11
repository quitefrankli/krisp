#pragma once

#include "pickable_entities.hpp"


class ClickableSystem
{
public:
	virtual ECS& get_ecs() = 0;
	virtual const ECS& get_ecs() const = 0;

	void add_clickable_entity(EntityID id) { entities.add(get_ecs(), id); }
	void remove_clickable_entity(EntityID id) { entities.remove(id); }

	DetectedEntityCollision check_any_entity_clicked(const Maths::Ray& ray) const
	{
		return entities.raycast(get_ecs(), ray);
	}
	void serialize(Serializer& out) const { entities.serialize(out); }
	void deserialize(const Deserializer& in) { entities.deserialize(get_ecs(), in); }

protected:
	void remove_entity(EntityID id) { entities.remove(id); }

private:
	PickableEntities entities{"Clickable", "clickable_system"};
};
