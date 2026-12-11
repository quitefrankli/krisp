#pragma once

#include "objects/object.hpp"

#include <cassert>
#include <unordered_map>


// The objects an ECS holds components for. Objects are owned elsewhere.
class ObjectRegistry
{
public:
	void add(Object& object) { objects.emplace(object.get_id(), &object); }
	void remove(ObjectID id) { objects.erase(id); }
	bool contains(ObjectID id) const { return objects.contains(id); }
	Object& get(ObjectID id)
	{
		assert(contains(id));
		return *objects.at(id);
	}
	const Object& get(ObjectID id) const
	{
		assert(contains(id));
		return *objects.at(id);
	}
	const std::unordered_map<ObjectID, Object*>& all() const { return objects; }

private:
	std::unordered_map<ObjectID, Object*> objects;
};
