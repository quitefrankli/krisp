#include <gtest/gtest.h>

#include <imgui.h>

#include <thread>


// The UI and renderer threads each own an ImGui context. ImGui's current
// context pointer must therefore be per-thread.
TEST(ImGuiContext, current_context_is_per_thread)
{
	ImGuiContext* const previous = ImGui::GetCurrentContext();
	ImGuiContext* const ui_context = ImGui::CreateContext();
	ASSERT_EQ(ImGui::GetCurrentContext(), ui_context);

	ImGuiContext* seen_on_start = ui_context;
	ImGuiContext* renderer_context = nullptr;
	ImGuiContext* seen_after_create = nullptr;
	std::thread renderer([&] {
		seen_on_start = ImGui::GetCurrentContext();
		renderer_context = ImGui::CreateContext();
		seen_after_create = ImGui::GetCurrentContext();
		ImGui::DestroyContext(renderer_context);
	});
	renderer.join();

	EXPECT_EQ(seen_on_start, nullptr);
	EXPECT_EQ(seen_after_create, renderer_context);
	EXPECT_NE(renderer_context, ui_context);
	EXPECT_EQ(ImGui::GetCurrentContext(), ui_context);

	ImGui::DestroyContext(ui_context);
	ImGui::SetCurrentContext(previous);
}
