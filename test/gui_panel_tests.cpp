#include "gui/gui_windows/gui_windows.hpp"
#include "gui/gui_windows/gui_animation_selector.hpp"
#include "gui/gui_windows/gui_window_helpers.hpp"
#include "gui/gui_manager.hpp"
#include "gui/application_ui_manager.hpp"
#include "audio_engine/audio_engine_pimpl.hpp"
#include "input.hpp"

#include <gtest/gtest.h>
#include <GLFW/glfw3.h>
#include <imgui.h>
#include <imgui_internal.h>
#include "../third_party/ImGui/imgui_impl_glfw.h"
#include "window.hpp"

namespace
{
class TestEnginePanel : public EngineUiWindow
{
public:
	explicit TestEnginePanel(GuiPanelInfo info) : EngineUiWindow(std::move(info)) {}

	void draw() override {}
};

class TestApplicationWindow : public ApplicationUiWindow
{
public:
	explicit TestApplicationWindow(GuiPanelInfo info) : ApplicationUiWindow(std::move(info)) {}

private:
	void draw_contents() override {}
};

class TestApplicationOverlay : public ApplicationUiOverlay
{
public:
	explicit TestApplicationOverlay(GuiPanelInfo info) : ApplicationUiOverlay(std::move(info)) {}

private:
	void draw_contents() override {}
};
}

TEST(GuiPanel, stores_stable_docking_metadata)
{
	TestEnginePanel panel({ "asset_preview", "Asset Preview", GuiPanelDock::BOTTOM, false });

	EXPECT_EQ(panel.get_panel_info().id, "asset_preview");
	EXPECT_EQ(panel.get_panel_info().title, "Asset Preview");
	EXPECT_EQ(panel.get_panel_info().default_dock, GuiPanelDock::BOTTOM);
	EXPECT_STREQ(panel.get_imgui_name(), "Asset Preview###asset_preview");
	EXPECT_FALSE(panel.is_visible());
}

TEST(GuiPanel, save_manager_is_registered_and_visible_by_default)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);
	EXPECT_EQ(manager.save_manager.get_panel_info().id, "save_manager");
	EXPECT_EQ(manager.save_manager.get_panel_info().title, "Save Manager");
	EXPECT_TRUE(manager.save_manager.is_visible());
}

TEST(GuiPanel, mesh_editor_is_registered_hidden_and_docked_right)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);

	EXPECT_EQ(manager.mesh_editor.get_panel_info().id, "mesh_editor");
	EXPECT_EQ(manager.mesh_editor.get_panel_info().title, "Mesh Editor");
	EXPECT_EQ(manager.mesh_editor.get_panel_info().default_dock, GuiPanelDock::RIGHT);
	EXPECT_FALSE(manager.mesh_editor.is_visible());
}

TEST(GuiPanel, persistent_engine_ui_includes_fps_counter_and_command_prompt)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);

	ASSERT_EQ(manager.get_persistent_windows().size(), 2u);
	EXPECT_EQ(manager.get_persistent_windows().front().get(), &manager.fps_counter);
	EXPECT_EQ(manager.get_persistent_windows().back().get(), &manager.command_prompt);
	EXPECT_FALSE(manager.command_prompt.is_open());
	EXPECT_FALSE(manager.fps_counter.is_visible());
}

TEST(GuiPanel, f1_toggles_fps_counter_globally_on_unmodified_press_only)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);

	EXPECT_TRUE(manager.handle_key_input(
		{ GLFW_KEY_F1, EKeyModifier::NONE, EInputAction::PRESS }, false));
	EXPECT_TRUE(manager.fps_counter.is_visible());
	EXPECT_FALSE(manager.handle_key_input(
		{ GLFW_KEY_F1, EKeyModifier::NONE, EInputAction::RELEASE }, false));
	EXPECT_FALSE(manager.handle_key_input(
		{ GLFW_KEY_F1, EKeyModifier::SHIFT, EInputAction::PRESS }, false));
	EXPECT_TRUE(manager.fps_counter.is_visible());
	EXPECT_TRUE(manager.handle_key_input(
		{ GLFW_KEY_F1, EKeyModifier::NONE, EInputAction::PRESS }, false));
	EXPECT_FALSE(manager.fps_counter.is_visible());
}

TEST(GuiPanel, f2_toggles_recording_globally)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);

	EXPECT_TRUE(manager.handle_key_input(
		{ GLFW_KEY_F2, EKeyModifier::NONE, EInputAction::PRESS }, false));
	EXPECT_EQ(channel.consume_start_recording_request(), 60u);

	channel.set_recording(true);
	EXPECT_TRUE(manager.handle_key_input(
		{ GLFW_KEY_F2, EKeyModifier::NONE, EInputAction::PRESS }, false));
	EXPECT_TRUE(channel.consume_stop_recording_request());

	EXPECT_FALSE(manager.handle_key_input(
		{ GLFW_KEY_F2, EKeyModifier::SHIFT, EInputAction::PRESS }, false));
}

TEST(GuiResourceTree, groups_nested_paths_and_preserves_source_indices)
{
	const auto tree = GuiWindowDetail::build_resource_tree({
		"Zulu.png",
		"characters/villains/orc.png",
		"alpha.png",
		"Characters/hero.png",
	});

	ASSERT_EQ(tree.size(), 4u);
	EXPECT_EQ(tree[0].name, "Characters");
	ASSERT_EQ(tree[0].children.size(), 1u);
	EXPECT_EQ(tree[0].children[0].name, "hero.png");
	EXPECT_EQ(tree[0].children[0].resource_index, 3u);
	EXPECT_EQ(tree[1].name, "characters");
	ASSERT_EQ(tree[1].children.size(), 1u);
	EXPECT_EQ(tree[1].children[0].name, "villains");
	ASSERT_EQ(tree[1].children[0].children.size(), 1u);
	EXPECT_EQ(tree[1].children[0].children[0].name, "orc.png");
	EXPECT_EQ(tree[1].children[0].children[0].resource_index, 1u);
	EXPECT_EQ(tree[2].name, "alpha.png");
	EXPECT_EQ(tree[2].resource_index, 2u);
	EXPECT_EQ(tree[3].name, "Zulu.png");
	EXPECT_EQ(tree[3].resource_index, 0u);
}

TEST(GuiPanel, visibility_can_be_restored_after_closing)
{
	TestEnginePanel panel({ "debug", "Debug", GuiPanelDock::RIGHT });

	EXPECT_TRUE(panel.is_visible());
	panel.set_visible(false);
	EXPECT_FALSE(panel.is_visible());
	panel.set_visible(true);
	EXPECT_TRUE(panel.is_visible());
}

TEST(GuiPanel, manager_applies_saved_visibility_and_resets_defaults)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);
	manager.get_or_create_saved_panel_visibility("debug") = false;
	manager.get_or_create_saved_panel_visibility("texture_viewer") = true;
	manager.apply_saved_panel_visibility();

	EXPECT_FALSE(manager.debug.is_visible());
	EXPECT_TRUE(manager.photo.is_visible());
	EXPECT_FALSE(manager.material_editor.is_visible());

	manager.reset_panel_visibility();
	EXPECT_TRUE(manager.debug.is_visible());
	EXPECT_FALSE(manager.photo.is_visible());
	EXPECT_FALSE(manager.material_editor.is_visible());
}

TEST(GuiPanel, dynamically_spawned_panels_restore_saved_visibility)
{
	UiRendererChannel channel;
	EngineUiManager manager(channel);
	manager.get_or_create_saved_panel_visibility("dynamic_panel") = false;
	auto& panel = manager.spawn_gui<TestEnginePanel>(
		GuiPanelInfo{ "dynamic_panel", "Dynamic Panel", GuiPanelDock::RIGHT, true });

	EXPECT_FALSE(panel.is_visible());
}

TEST(ApplicationUi, registers_windows_and_fixed_overlays_separately)
{
	ApplicationUiManager manager;
	auto& window = manager.register_window<TestApplicationWindow>(
		{ ApplicationUiAnchor::TOP_LEFT, { 12.0f, 16.0f }, { 320.0f, 240.0f } },
		GuiPanelInfo{ "game_menu", "Game Menu", GuiPanelDock::NONE });
	auto& overlay = manager.register_overlay<TestApplicationOverlay>(
		{ ApplicationUiAnchor::BOTTOM_RIGHT, { -16.0f, -12.0f }, { 240.0f, 80.0f } },
		GuiPanelInfo{ "hud", "HUD", GuiPanelDock::NONE });

	ASSERT_EQ(manager.get_windows().size(), 2u);
	EXPECT_EQ(&window, manager.get_windows()[0].get());
	EXPECT_EQ(&overlay, manager.get_windows()[1].get());
	EXPECT_FALSE(manager.is_overlay(0));
	EXPECT_TRUE(manager.is_overlay(1));
	EXPECT_EQ(manager.get_layout(0).size, (std::array<float, 2>{ 320.0f, 240.0f }));
	EXPECT_EQ(manager.get_layout(1).anchor, ApplicationUiAnchor::BOTTOM_RIGHT);
}

TEST(ApplicationUi, retains_the_application_declared_theme)
{
	ApplicationUiManager manager;
	ApplicationUiTheme theme;
	theme.accent = { 0.1f, 0.2f, 0.3f, 1.0f };
	theme.window_rounding = 2.0f;
	manager.set_theme(theme);

	EXPECT_EQ(manager.get_theme().accent, theme.accent);
	EXPECT_FLOAT_EQ(manager.get_theme().window_rounding, 2.0f);
}

TEST(ApplicationUi, rejects_registration_after_initialization)
{
	ApplicationUiManager manager;
	manager.seal();

	EXPECT_TRUE(manager.is_sealed());
	EXPECT_THROW(
		manager.register_window<TestApplicationWindow>(
			{}, GuiPanelInfo{ "late", "Late", GuiPanelDock::NONE }),
		std::logic_error);
}

TEST(GuiMusic, safely_selects_only_existing_songs)
{
	const std::vector<std::string> songs{ "first.wav", "second.ogg" };
	EXPECT_FALSE(GuiMusic::selected_path({}, 0));
	EXPECT_FALSE(GuiMusic::selected_path(songs, -1));
	EXPECT_FALSE(GuiMusic::selected_path(songs, 2));
	EXPECT_EQ(GuiMusic::selected_path(songs, 1), songs[1]);
}

TEST(GuiMusic, sorts_audio_paths_alphabetically)
{
	const auto paths = GuiMusic::sort_paths({ "Zulu.wav", "alpha.wav", "middle.wav" });
	EXPECT_EQ(paths, (std::vector<std::string>{ "alpha.wav", "middle.wav", "Zulu.wav" }));
}

TEST(GuiAnimationSelector, sorts_and_keeps_all_animation_choices)
{
	const std::vector<GuiAnimationSelector::AnimationChoice> choices{
		{ AnimationID(3), "walk.glb: Walk" },
		{ AnimationID(2), "idle.glb: Idle" },
		{ AnimationID(1), "walk.glb: Walk" },
	};
	const auto sorted = GuiAnimationSelector::sort_animation_choices(choices);
	ASSERT_EQ(sorted.size(), 3u);
	EXPECT_EQ(sorted[0].second, "idle.glb: Idle");
	EXPECT_EQ(sorted[1].first, AnimationID(1));
	EXPECT_EQ(sorted[2].first, AnimationID(3));
}

TEST(GuiAnimationSelector, discovers_only_animations_for_the_selected_rig)
{
	const SkeletalRigSignature selected_rig{ { .name = "root" } };
	const SkeletalRigSignature other_rig{ { .name = "other" } };
	const std::unordered_map<AnimationID, SkeletalAnimation> animations{
		{ AnimationID(1), { .name = "Walk", .source = "movement.glb",
			.rig_signature = selected_rig } },
		{ AnimationID(2), { .name = "Idle", .source = "movement.glb",
			.rig_signature = selected_rig } },
		{ AnimationID(3), { .name = "Walk", .source = "movement.glb",
			.rig_signature = other_rig } },
	};

	const auto choices =
		GuiAnimationSelector::animation_choices_for_rig(animations, selected_rig);

	ASSERT_EQ(choices.size(), 2u);
	EXPECT_EQ(choices[0], GuiAnimationSelector::AnimationChoice(
		AnimationID(2), "movement.glb: Idle"));
	EXPECT_EQ(choices[1], GuiAnimationSelector::AnimationChoice(
		AnimationID(1), "movement.glb: Walk"));
	EXPECT_TRUE(GuiAnimationSelector::animation_source_is_loaded(
		animations, selected_rig, "movement.glb"));
	EXPECT_FALSE(GuiAnimationSelector::animation_source_is_loaded(
		animations, other_rig, "missing.glb"));
}

TEST(GuiAnimationSelector, cycles_animation_choices_with_wraparound)
{
	const std::vector<GuiAnimationSelector::AnimationChoice> choices{
		{ AnimationID(1), "Idle" },
		{ AnimationID(2), "Walk" },
		{ AnimationID(3), "Run" },
	};

	EXPECT_EQ(
		GuiAnimationSelector::cycle_animation_choice(choices, AnimationID(2), 1), AnimationID(3));
	EXPECT_EQ(
		GuiAnimationSelector::cycle_animation_choice(choices, AnimationID(3), 1), AnimationID(1));
	EXPECT_EQ(
		GuiAnimationSelector::cycle_animation_choice(choices, AnimationID(1), -1), AnimationID(3));
	EXPECT_EQ(
		GuiAnimationSelector::cycle_animation_choice(choices, std::nullopt, 1), AnimationID(1));
	EXPECT_EQ(
		GuiAnimationSelector::cycle_animation_choice(choices, std::nullopt, -1), AnimationID(3));
	EXPECT_FALSE(GuiAnimationSelector::cycle_animation_choice({}, std::nullopt, 1));
}

TEST(ApplicationUi, exclusive_window_masks_other_panels_and_preserves_preferences)
{
	ApplicationUiManager manager;
	auto& first = manager.register_window<TestApplicationWindow>({}, GuiPanelInfo{"first", "First"});
	auto& second = manager.register_window<TestApplicationWindow>({}, GuiPanelInfo{"second", "Second"});
	manager.seal();
	manager.set_exclusive_window(&second);
	EXPECT_FALSE(manager.is_active(first));
	EXPECT_TRUE(manager.is_active(second));
	EXPECT_TRUE(first.is_visible());
	EXPECT_TRUE(second.is_visible());
	manager.set_exclusive_window(nullptr);
	EXPECT_TRUE(manager.is_active(first));
	EXPECT_TRUE(manager.is_active(second));
	TestApplicationWindow unregistered({"external", "External"});
	EXPECT_THROW(manager.set_exclusive_window(&unregistered), std::invalid_argument);
}

namespace
{
class CommandPromptFrames : public testing::Test
{
protected:
	void SetUp() override
	{
		ImGui::CreateContext();
		auto& io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.DisplaySize = ImVec2(1000.0f, 700.0f);
		io.DeltaTime = 0.1f;
		unsigned char* pixels;
		int width, height;
		io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);
	}
	void TearDown() override { ImGui::DestroyContext(); }
	void frame(GuiCommandPrompt& prompt)
	{
		ImGui::NewFrame();
		prompt.draw();
		ImGui::Render();
	}
};

class CommandPromptCallbacks : public IWindowCallbacks
{
public:
	UiRendererChannel channel;
	EngineUiManager manager{ channel };
	void key_callback(const KeyInput& input) override { manager.handle_command_input(input); }
	void scroll_callback(double, bool) override {}
	void mouse_button_callback(const MouseInput&, bool) override {}
};
}

TEST_F(CommandPromptFrames, EscapeReleaseAllowsConsoleToReopenThroughWindowCallbacks)
{
	if (!glfwInit()) GTEST_SKIP() << "A display is required for GLFW callback integration";
	App::Window window;
	auto* native_window = window.get_glfw_window();
	ImGui_ImplGlfw_InitForVulkan(native_window, true);
	const std::unique_ptr<GLFWwindow, void(*)(GLFWwindow*)> backend(native_window,
		[](GLFWwindow*) { ImGui_ImplGlfw_Shutdown(); });
	CommandPromptCallbacks callbacks;
	window.setup_callbacks(callbacks);
	const auto dispatch = glfwSetKeyCallback(native_window, nullptr);
	glfwSetKeyCallback(native_window, dispatch);
	auto& prompt = callbacks.manager.command_prompt;
	frame(prompt);
	dispatch(native_window, GLFW_KEY_SLASH, 0, GLFW_PRESS, 0);
	frame(prompt);
	frame(prompt);
	frame(prompt);
	ASSERT_TRUE(prompt.is_open());
	dispatch(native_window, GLFW_KEY_ESCAPE, 0, GLFW_PRESS, 0);
	frame(prompt);
	frame(prompt);
	EXPECT_FALSE(prompt.is_open());
	// The game is visible again before Escape is physically released.
	frame(prompt);
	frame(prompt);
	dispatch(native_window, GLFW_KEY_ESCAPE, 0, GLFW_RELEASE, 0);
	for (int index = 0; index < 5; ++index) frame(prompt);
	EXPECT_FALSE(ImGui::IsKeyDown(ImGuiKey_Escape));
	dispatch(native_window, GLFW_KEY_SLASH, 0, GLFW_PRESS, 0);
	for (int index = 0; index < 5; ++index)
	{
		frame(prompt);
		EXPECT_TRUE(prompt.is_open()) << "Reopening must not flicker closed";
	}
	dispatch(native_window, GLFW_KEY_SLASH, 0, GLFW_RELEASE, 0);
	for (int index = 0; index < 3; ++index) frame(prompt);
	dispatch(native_window, GLFW_KEY_SLASH, 0, GLFW_PRESS, 0);
	for (int index = 0; index < 3; ++index) frame(prompt);
	EXPECT_FALSE(prompt.is_open()) << "Slash must also close the focused console";
}

TEST_F(CommandPromptFrames, ConsoleRemainsFixedToBottomHalfWhenViewportResizes)
{
	GuiCommandPrompt prompt;
	prompt.open();
	frame(prompt);
	auto* window = ImGui::FindWindowByName(prompt.get_imgui_name());
	ASSERT_NE(window, nullptr);
	EXPECT_FLOAT_EQ(window->Pos.x, 0.0f);
	EXPECT_FLOAT_EQ(window->Pos.y, 350.0f);
	EXPECT_FLOAT_EQ(window->Size.x, 1000.0f);
	EXPECT_FLOAT_EQ(window->Size.y, 350.0f);
	EXPECT_TRUE(window->Flags & ImGuiWindowFlags_NoTitleBar);
	EXPECT_TRUE(window->Flags & ImGuiWindowFlags_NoMove);
	EXPECT_TRUE(window->Flags & ImGuiWindowFlags_NoResize);
	ImGui::GetIO().DisplaySize = ImVec2(640.0f, 480.0f);
	frame(prompt);
	EXPECT_FLOAT_EQ(window->Pos.x, 0.0f);
	EXPECT_FLOAT_EQ(window->Pos.y, 240.0f);
	EXPECT_FLOAT_EQ(window->Size.x, 640.0f);
	EXPECT_FLOAT_EQ(window->Size.y, 240.0f);
}

TEST_F(CommandPromptFrames, CommandInputStartsAndResetsEmpty)
{
	GuiCommandPrompt prompt;
	prompt.open();
	for (int index = 0; index < 3; ++index) frame(prompt);
	auto* input = ImGui::GetInputTextState(ImGui::GetActiveID());
	ASSERT_NE(input, nullptr);
	EXPECT_EQ(input->TextLen, 0) << "Opening must not insert a selected slash";
	ImGui::GetIO().AddInputCharactersUTF8("help");
	frame(prompt);
	ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, true);
	frame(prompt);
	ImGui::GetIO().AddKeyEvent(ImGuiKey_Enter, false);
	for (int index = 0; index < 3; ++index) frame(prompt);
	EXPECT_EQ(prompt.take_submission(), std::optional<std::string>("help"));
	input = ImGui::GetInputTextState(ImGui::GetActiveID());
	ASSERT_NE(input, nullptr);
	EXPECT_EQ(input->TextLen, 0) << "Submitting must leave a blank input";
}
