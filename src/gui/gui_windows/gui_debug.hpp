#pragma once

#include "gui_windows.hpp"
#include "gui/ui_frame.hpp"
#include "entity_component_system/material_system.hpp"

#include <unordered_map>
#include <unordered_set>
#include <optional>

class GuiDebug : public EngineUiWindow
{
public:
	explicit GuiDebug(UiRendererChannel& channel);
	void process(GameEngine& engine) override;
	void draw() override;
	void request_screenshot() { channel.request_screenshot(); }
	void request_recording_toggle() { channel.request_recording_toggle(static_cast<uint32_t>(recording_fps)); }

private:
	struct PhysicsVisual { ObjectID object; uint32_t body_id; };
	void refresh_physics_visualiser(GameEngine& engine);
	void clear_physics_visualiser(GameEngine& engine);

	bool should_refresh_objects_list = false;
	bool should_toggle_pause = false;
	UiRendererChannel& channel;
	int recording_fps = 60;
	bool is_paused = false;
	std::vector<ObjectID> object_ids;
	std::vector<std::string> object_ids_strs;
	GuiVar<ObjectID> selected_object = ObjectID(0);
	GuiVar<bool> show_bone_visualisers = false;
	GuiVar<bool> show_collider_visualisers = false;
	std::unordered_map<EntityID, PhysicsVisual> physics_visuals;
	std::unordered_set<EntityID> suppressed_physics_visuals;
	std::vector<MaterialHandle> physics_visual_materials;
	std::string filter_text = std::string(1024, '\0');
};
