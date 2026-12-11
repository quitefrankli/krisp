#pragma once

#include <audio_engine/audio_source.hpp>

#include <optional>


class GameEngine;

// Sandbox demo triggered by a key: spawns Perlin-noise terrain, test particles
// and a sound.
class Experimental
{
public:
	explicit Experimental(GameEngine& engine) : engine(engine) {}

	void process();

private:
	GameEngine& engine;
	// Kept alive so the sound plays to the end.
	std::optional<AudioSource> audio_source;
};
