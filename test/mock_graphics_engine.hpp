#pragma once

#include <graphics_engine/engine_base.hpp>


class MockGraphicsEngine : public GraphicsEngineBase
{
public:
	MockGraphicsEngine() = default;
    MockGraphicsEngine(GameEngine& engine)
    {
    }

	virtual ~MockGraphicsEngine() override = default;

    template<class T = int> 
	constexpr T get_window_width() const { return T(1980); }
	template<class T = int>
	constexpr T get_window_height() const { return T(1080); }

	void request_shutdown() override { shutdown_requested = true; }

	virtual float get_fps() const override { return 1.0f; }

	virtual void run() override {}
	bool shutdown_requested = false;
};
