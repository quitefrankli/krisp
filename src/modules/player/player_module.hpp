#pragma once

#include "engine_module.hpp"

class PlayerCharacter;


// Opt-in third-person play. Entering normal mode activates the next
// PlayerCharacter (by object ID) and refuses when there is none. The active
// player follows keyboard input, jumps on Space, and is followed by the camera.
// Registers the `noclip` command.
class PlayerModule final : public EngineModule
{
public:
	explicit PlayerModule(GameEngine& engine);

	PlayerCharacter* get_active_player() const { return active_player; }

	void on_pre_tick(GameEngine& engine, float delta_secs) override;
	void on_post_tick(GameEngine& engine, float delta_secs) override;
	bool handle_key_input(GameEngine& engine, const KeyInput& key_input) override;
	bool on_enter_game_mode(GameEngine& engine, EGameMode mode) override;
	void on_object_removed(GameEngine& engine, ObjectID id) override;
	void on_scene_reset(GameEngine&) override { active_player = nullptr; }

private:
	PlayerCharacter* active_player = nullptr;
};
