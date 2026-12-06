#include <gtest/gtest.h>

#include "gui/ui_frame.hpp"
#include "gui/ui_frame_builder.hpp"

#include <algorithm>
#include <cstring>
#include <thread>


TEST(UiRendererChannel, mailboxes_are_empty_before_first_publication)
{
	UiRendererChannel channel;
	EXPECT_EQ(channel.load_frame(), nullptr);
	EXPECT_EQ(channel.load_feedback(), nullptr);
}

TEST(UiRendererChannel, latest_publication_wins_and_retained_values_are_stable)
{
	UiRendererChannel channel;
	auto first = std::make_shared<UiFrame>();
	first->observed_feedback_sequence = 1;
	channel.publish_frame(first);
	const UiFramePtr retained = channel.load_frame();

	auto second = std::make_shared<UiFrame>();
	second->observed_feedback_sequence = 2;
	channel.publish_frame(second);
	auto third = std::make_shared<UiFrame>();
	third->observed_feedback_sequence = 3;
	channel.publish_frame(third);

	EXPECT_EQ(channel.load_frame()->observed_feedback_sequence, 3u);
	EXPECT_EQ(retained->observed_feedback_sequence, 1u);

	auto feedback = std::make_shared<UiRendererFeedback>();
	feedback->sequence = 7;
	channel.publish_feedback(feedback);
	EXPECT_EQ(channel.load_feedback()->sequence, 7u);
}

TEST(UiRendererChannel, recording_toggle_follows_recording_state)
{
	UiRendererChannel channel;
	channel.request_recording_toggle(30);
	EXPECT_EQ(channel.consume_start_recording_request(), 30u);
	EXPECT_FALSE(channel.consume_start_recording_request());
	EXPECT_FALSE(channel.consume_stop_recording_request());

	channel.set_recording(true);
	channel.request_recording_toggle(30);
	EXPECT_TRUE(channel.consume_stop_recording_request());
	EXPECT_FALSE(channel.consume_start_recording_request());
}

TEST(UiRendererChannel, screenshot_request_is_consumed_once)
{
	UiRendererChannel channel;
	channel.request_screenshot();
	EXPECT_TRUE(channel.consume_screenshot_request());
	EXPECT_FALSE(channel.consume_screenshot_request());
}


namespace
{
struct HeadlessUiContext
{
	HeadlessUiContext() : previous(ImGui::GetCurrentContext()), context(ImGui::CreateContext())
	{
		ImGuiIO& io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.DisplaySize = ImVec2(800.0f, 600.0f);
		io.DeltaTime = 1.0f / 60.0f;
		UiTextureTable::declare_renderer(io, ImGui::GetPlatformIO());
		build(""); // Windows are hidden on their first frame while auto-sizing.
	}
	~HeadlessUiContext() { destroy(); }
	void destroy()
	{
		if (!context)
			return;
		ImGui::SetCurrentContext(context);
		textures.shutdown(ImGui::GetIO(), ImGui::GetPlatformIO());
		ImGui::DestroyContext(context);
		context = nullptr;
		ImGui::SetCurrentContext(previous);
	}
	// Builds one frame whose window shows text at the given font size.
	UiFramePtr build(const char* text, float font_size = 0.0f, UiTextureKey image = ImTextureID_Invalid)
	{
		ImGui::NewFrame();
		ImGui::Begin("panel");
		if (font_size > 0.0f)
			ImGui::PushFont(nullptr, font_size);
		ImGui::TextUnformatted(text);
		if (font_size > 0.0f)
			ImGui::PopFont();
		if (image != ImTextureID_Invalid)
			ImGui::Image(image, ImVec2(16.0f, 16.0f));
		ImGui::End();
		ImGui::Render();
		textures.process_requests(ImGui::GetPlatformIO());
		return snapshot_ui_frame(*ImGui::GetDrawData(), textures, {}, 0);
	}

	ImGuiContext* previous;
	ImGuiContext* context;
	UiTextureTable textures;
};

std::vector<UiTextureKey> texture_keys(const UiFrame& frame)
{
	std::vector<UiTextureKey> keys;
	for (const auto& list : frame.draw_lists)
		for (const ImDrawCmd& command : list->CmdBuffer)
			keys.push_back(command.TexRef._TexID);
	return keys;
}
}

TEST(UiFrameSnapshot, is_independent_of_later_frames_and_of_its_context)
{
	HeadlessUiContext ui;
	const UiFramePtr first = ui.build("first frame", 0.0f, 42);
	ASSERT_FALSE(first->draw_lists.empty());
	std::vector<ImDrawVert> vertices;
	std::vector<ImDrawIdx> indices;
	for (const auto& list : first->draw_lists)
	{
		EXPECT_EQ(list->_Data, nullptr);
		vertices.insert(vertices.end(), list->VtxBuffer.begin(), list->VtxBuffer.end());
		indices.insert(indices.end(), list->IdxBuffer.begin(), list->IdxBuffer.end());
		for (const ImDrawCmd& command : list->CmdBuffer)
			EXPECT_EQ(command.TexRef._TexData, nullptr);
	}
	const auto keys = texture_keys(*first);
	EXPECT_NE(std::ranges::find(keys, UiTextureKey(42)), keys.end());
	EXPECT_NE(std::ranges::find_if(keys, UiTextureKeys::is_atlas), keys.end());

	ui.build("a different, longer second frame", 30.0f);
	ui.destroy();

	std::vector<ImDrawVert> after_vertices;
	std::vector<ImDrawIdx> after_indices;
	for (const auto& list : first->draw_lists)
	{
		after_vertices.insert(after_vertices.end(), list->VtxBuffer.begin(), list->VtxBuffer.end());
		after_indices.insert(after_indices.end(), list->IdxBuffer.begin(), list->IdxBuffer.end());
	}
	ASSERT_EQ(after_vertices.size(), vertices.size());
	EXPECT_EQ(std::memcmp(after_vertices.data(), vertices.data(), vertices.size() * sizeof(ImDrawVert)), 0);
	EXPECT_EQ(after_indices, indices);
	EXPECT_EQ(texture_keys(*first), keys);
}

TEST(UiFrameSnapshot, can_be_released_on_another_thread)
{
	HeadlessUiContext ui;
	UiFramePtr frame = ui.build("frame");
	std::thread([released = std::move(frame)]() mutable { released.reset(); }).join();
}

TEST(UiFrameSnapshot, rejects_draw_callbacks)
{
	HeadlessUiContext ui;
	ImGui::NewFrame();
	ImGui::Begin("panel");
	ImGui::GetWindowDrawList()->AddCallback([](const ImDrawList*, const ImDrawCmd*) {}, nullptr);
	ImGui::End();
	ImGui::Render();
	ui.textures.process_requests(ImGui::GetPlatformIO());
	EXPECT_THROW(snapshot_ui_frame(*ImGui::GetDrawData(), ui.textures, {}, 0), std::logic_error);
}

TEST(UiTextureTable, versions_change_only_with_pixels_and_unchanged_pixels_are_shared)
{
	HeadlessUiContext ui;
	const UiFramePtr first = ui.build("abc");
	ASSERT_FALSE(first->textures.empty());
	for (const auto& entry : first->textures)
	{
		EXPECT_TRUE(UiTextureKeys::is_atlas(entry.key));
		ASSERT_NE(entry.pixels, nullptr);
		EXPECT_EQ(entry.pixels->pixels.size(),
			static_cast<size_t>(entry.pixels->width * entry.pixels->height
				* (entry.pixels->format == ImTextureFormat_RGBA32 ? 4 : 1)));
	}

	const UiFramePtr unchanged = ui.build("abc");
	ASSERT_EQ(unchanged->textures.size(), first->textures.size());
	for (size_t i = 0; i < first->textures.size(); ++i)
	{
		EXPECT_EQ(unchanged->textures[i].version, first->textures[i].version);
		EXPECT_EQ(unchanged->textures[i].pixels, first->textures[i].pixels);
	}

	// New glyphs at a new size must reach the renderer as a new version.
	const UiFramePtr grown = ui.build("ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789", 96.0f);
	std::uint64_t newest_before = 0;
	for (const auto& entry : first->textures)
		newest_before = std::max(newest_before, entry.version);
	EXPECT_TRUE(std::ranges::any_of(grown->textures,
		[&](const UiTextureEntry& entry) { return entry.version > newest_before; }));
	for (const auto& list : grown->draw_lists)
		for (const ImDrawCmd& command : list->CmdBuffer)
			if (UiTextureKeys::is_atlas(command.TexRef._TexID))
				EXPECT_NE(std::ranges::find(grown->textures, command.TexRef._TexID, &UiTextureEntry::key),
					grown->textures.end());
}

TEST(UiTextureTable, destroyed_textures_leave_the_table)
{
	HeadlessUiContext ui;
	ui.build("abc");
	ImTextureData* texture = ImGui::GetPlatformIO().Textures[0];
	const UiTextureKey key = UiTextureKeys::atlas(texture->UniqueID);
	ASSERT_NE(std::ranges::find(ui.textures.get_entries(), key, &UiTextureEntry::key), ui.textures.get_entries().end());

	texture->SetStatus(ImTextureStatus_WantDestroy);
	ui.textures.process_requests(ImGui::GetPlatformIO());
	EXPECT_EQ(std::ranges::find(ui.textures.get_entries(), key, &UiTextureEntry::key), ui.textures.get_entries().end());
	EXPECT_EQ(texture->TexID, ImTextureID_Invalid);
}
