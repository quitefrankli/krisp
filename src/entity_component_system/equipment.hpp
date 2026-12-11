#pragma once

#include "skeletal.hpp"

#include <array>
#include <optional>
#include <string>
#include <unordered_map>

class SceneResourceReader;

enum class EquipmentSlot
{
	MainHand,
	OffHand,
	Head,
	Chest,
};

struct EquipmentDefinition
{
	EquipmentSlot slot = EquipmentSlot::MainHand;
	std::string attachment_bone;
	Maths::Transform grip_transform;
};

class TransformationSystem;
class RenderableSystem;
class Serializer;
class Deserializer;

class EquipmentSystem final : public RenderableListener
{
public:
	EquipmentSystem(const TransformationSystem& transforms, const RenderableSystem& renderables,
		SkeletalSystem& skeletons) :
		transforms(&transforms), renderables(&renderables), skeletons(&skeletons) {}

	bool equip(Entity wearer, RenderableID source_renderable, Entity item,
		const EquipmentDefinition& definition);
	std::optional<Entity> unequip(Entity wearer, EquipmentSlot slot);
	std::optional<Entity> equipped_item(Entity wearer, EquipmentSlot slot) const;
	void serialize(Serializer& out) const;
	void deserialize(const Deserializer& in, SceneResourceReader& resources);

private:
	friend class ECS;
	void remove_entity(Entity id);
	void on_renderable_removed(RenderableID id) override;
	void on_renderable_replaced(RenderableID old_id, RenderableID new_id) override;

	static constexpr size_t slot_count = 4;

	struct EquippedItem
	{
		Entity item;
		RenderableID source_renderable;
		EquipmentDefinition definition;
	};

	using Slots = std::array<std::optional<EquippedItem>, slot_count>;
	const TransformationSystem* transforms;
	const RenderableSystem* renderables;
	SkeletalSystem* skeletons;
	std::unordered_map<Entity, Slots> equipment;
	std::unordered_map<Entity, std::pair<Entity, EquipmentSlot>> item_locations;
};
