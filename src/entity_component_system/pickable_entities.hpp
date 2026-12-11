#pragma once

#include "identifications.hpp"
#include "common.hpp"
#include "maths.hpp"

#include <string_view>
#include <vector>

class ObjectRegistry;
class PhysicsSystem;
class Serializer;
class Deserializer;

// A serializable set of ECS objects that ray picking may select by their
// physics shapes. Clicking and hovering each keep one. Entities are stored
// sorted so picking needs no per-query allocation and serialization is
// deterministic.
class PickableEntities
{
public:
	// `label` names the set in errors; `key` is its serialized section name.
	PickableEntities(const ObjectRegistry& objects, const PhysicsSystem& physics,
		std::string_view label, std::string_view key) :
		objects(&objects), physics(&physics), label(label), key(key) {}

	void add(EntityID id);
	void remove(EntityID id);
	DetectedEntityCollision raycast(const Maths::Ray& ray) const;
	void serialize(Serializer& out) const;
	void deserialize(const Deserializer& in);

private:
	const ObjectRegistry* objects;
	const PhysicsSystem* physics;
	std::string_view label;
	std::string_view key;
	std::vector<EntityID> entities;
};
