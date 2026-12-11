#include "player_module.hpp"
#include "game_engine.hpp"
#include "camera.hpp"
#include "game_objects/player_character.hpp"
#include "utility.hpp"

#include <GLFW/glfw3.h>
#include <quill/LogMacros.h>

#include <algorithm>
#include <string>
#include <vector>


PlayerModule::PlayerModule(GameEngine& engine)
{
	engine.get_commands().add("noclip", "Toggle active-player collision and gravity",
		[this](GameEngine& engine, std::string_view args) {
			if (!args.empty()) return std::string("Usage: noclip");
			if (!active_player) return std::string("No active player.");
			const bool enabled = !active_player->is_noclip_enabled(engine.get_ecs());
			active_player->set_noclip_enabled(engine.get_ecs(), enabled);
			return std::string(enabled ? "Noclip enabled." : "Noclip disabled.");
		});
}

void PlayerModule::on_pre_tick(GameEngine& engine, const float delta_secs)
{
	if (engine.get_game_mode() == EGameMode::NORMAL && active_player)
		active_player->pre_update(engine.get_keyboard(), engine.get_camera(), engine.get_ecs(), delta_secs);
}

void PlayerModule::on_post_tick(GameEngine& engine, float)
{
	if (engine.get_game_mode() == EGameMode::NORMAL && active_player)
		engine.get_camera().update_follow();
}

bool PlayerModule::handle_key_input(GameEngine& engine, const KeyInput& key_input)
{
	// Space also stays held for noclip ascent, so the key is not consumed.
	if (key_input.eq(GLFW_KEY_SPACE, EKeyModifier::NONE, EInputAction::PRESS)
		&& engine.get_game_mode() == EGameMode::NORMAL && !engine.is_paused() && active_player)
		active_player->request_jump();
	return false;
}

bool PlayerModule::on_enter_game_mode(GameEngine& engine, const EGameMode mode)
{
	if (mode != EGameMode::NORMAL)
		return true;
	std::vector<PlayerCharacter*> players;
	for (const auto& [_, object] : engine.get_objects())
		if (auto* player = dynamic_cast<PlayerCharacter*>(object.get()))
			players.push_back(player);
	if (players.empty())
	{
		LOG_WARNING(Utility::get_logger(), "Cannot enter normal game mode without a PlayerCharacter");
		return false;
	}
	std::ranges::sort(players, {}, [](const PlayerCharacter* player) { return player->get_id(); });
	const auto current = std::ranges::find(players, active_player);
	active_player = current == players.end() || std::next(current) == players.end()
		? players.front() : *std::next(current);
	engine.get_camera().follow(
		*active_player,
		active_player->get_definition().camera_focus_offset,
		active_player->get_definition().camera_horizontal_offset);
	return true;
}

void PlayerModule::on_object_removed(GameEngine& engine, const ObjectID id)
{
	if (!active_player || active_player->get_id() != id)
		return;
	engine.set_game_mode(EGameMode::EDITOR);
	active_player = nullptr;
}
