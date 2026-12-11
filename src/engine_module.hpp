#pragma once

#include "identifications.hpp"

#include <string_view>


class GameEngine;
class ECS;
class Serializer;
class Deserializer;
struct KeyInput;
enum class EGameMode;

// Optional engine behaviour that an application opts into with
// GameEngine::add_module. Modules are called in the order they were added.
class EngineModule
{
public:
	virtual ~EngineModule() = default;

	// Before the application's pre-tick, while the game is not paused.
	virtual void on_pre_tick(GameEngine&, float) {}
	// After the application's post-tick, while the game is not paused.
	virtual void on_post_tick(GameEngine&, float) {}
	// Return true to consume a key after the application and before engine shortcuts.
	virtual bool handle_key_input(GameEngine&, const KeyInput&) { return false; }
	// Return false to keep the engine in its current mode.
	virtual bool on_enter_game_mode(GameEngine&, EGameMode) { return true; }
	// Before the object leaves the ECS.
	virtual void on_object_removed(GameEngine&, ObjectID) {}
	// After non-transient scene content has been removed.
	virtual void on_scene_reset(GameEngine&) {}

	// Modules with scene state save it under scene_key() in the scene document.
	virtual std::string_view scene_key() const { return {}; }
	virtual void serialize_scene(Serializer&) const {}
	// Throws SerializationError if the saved state does not match the restored
	// ECS. Called against a dry-run ECS before the live scene changes.
	virtual void check_scene(ECS&, const Deserializer&) const {}
	// Called after objects and ECS state have been restored.
	virtual void deserialize_scene(GameEngine&, const Deserializer&) {}
};
