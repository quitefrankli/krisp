#pragma once

#include "ui_frame.hpp"

#include <imgui.h>

#include <cstdint>
#include <vector>


// Honors the UI context's texture requests on the UI thread. The renderer
// receives each texture as a versioned immutable pixel copy in every frame.
class UiTextureTable
{
public:
	// Declares, on the current UI context, the renderer capabilities the UI
	// renderer provides on the graphics thread. 4096 is the minimum
	// maxImageDimension2D every Vulkan device guarantees.
	static constexpr int MAX_TEXTURE_SIZE = 4096;
	static void declare_renderer(ImGuiIO& io, ImGuiPlatformIO& platform_io);
	// Clears the declared renderer before the UI context is destroyed.
	void shutdown(ImGuiIO& io, ImGuiPlatformIO& platform_io);

	// Call after ImGui::Render() and before snapshotting the frame.
	void process_requests(ImGuiPlatformIO& platform_io);
	const std::vector<UiTextureEntry>& get_entries() const { return entries; }

private:
	std::vector<UiTextureEntry> entries;
	std::uint64_t next_version = 1;
};

// Deep-copies a rendered frame so it references no UI-context memory. Texture
// requests must have been processed first. Throws std::logic_error for draw
// callbacks, which cannot run on the renderer.
UiFramePtr snapshot_ui_frame(
	const ImDrawData& draw_data,
	const UiTextureTable& textures,
	UiImageRequests image_requests,
	std::uint64_t observed_feedback_sequence);
