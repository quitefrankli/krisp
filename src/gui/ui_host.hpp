#pragma once

#include "gui_manager.hpp"
#include "ui_frame_builder.hpp"

#include <imgui.h>

#include <cstdint>
#include <string>


namespace App { class Window; }
class ApplicationUiManager;

// Owns the UI context on the UI (game) thread: the GLFW platform backend,
// panel state and frame building. Completed frames are published to the
// renderer through the UiRendererChannel; nothing here touches the graphics API.
class UiHost
{
public:
	struct Options
	{
		bool ui = true;
		bool performance_overlay = false;
	};

	// Must be constructed before window callbacks are installed, so the
	// platform backend can chain them.
	UiHost(App::Window& window, UiRendererChannel& channel, ApplicationUiManager& application_ui, Options options);
	~UiHost();
	UiHost(const UiHost&) = delete;
	UiHost& operator=(const UiHost&) = delete;

	EngineUiManager& get_engine_ui_manager() { return engine_ui_manager; }
	// Makes the UI context current on the calling thread, which must be the
	// thread that processes window events.
	void make_current();
	void set_layers_active(bool engine_active, bool application_active);
	bool is_engine_ui_active() const { return engine_ui_active; }
	bool is_application_ui_active() const { return application_ui_active; }

	// Applies renderer feedback, builds one UI frame and publishes it. Does
	// nothing without a native window, as nothing can present the frame.
	void publish_frame();

private:
	void setup_context();
	void draw_frame();
	void draw_loading_screen();
	void draw_workspace();
	void draw_application_ui();
	void build_default_layout(ImGuiID dockspace_id, const ImVec2& size);

	UiRendererChannel& channel;
	ApplicationUiManager& application_ui;
	Options options;
	EngineUiManager engine_ui_manager;
	ImGuiContext* context = nullptr;
	bool platform_backend = false;
	UiTextureTable textures;
	std::uint64_t applied_feedback_sequence = 0;
	std::string ini_path;
	bool reset_layout_requested = false;
	bool engine_ui_active = true;
	bool application_ui_active = false;
};
