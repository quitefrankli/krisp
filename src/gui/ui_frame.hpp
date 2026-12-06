#pragma once

#include "entity_component_system/material_system.hpp"

#include <imgui.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>


// Data exchanged between the UI (game) thread and the UI renderer (graphics
// thread). Everything here is plain CPU data: no graphics-API objects and no
// pointers into either thread's ImGui context.

// Opaque identifier stored in published draw commands. The renderer resolves
// keys to graphics-API texture bindings; the UI never sees those bindings.
using UiTextureKey = ImTextureID;

namespace UiTextureKeys
{
// UI-managed (atlas) textures occupy the upper half of the key space so they
// never collide with renderer-allocated image keys.
constexpr UiTextureKey ATLAS_BIT = UiTextureKey(1) << 63;
constexpr UiTextureKey atlas(const int unique_id) { return ATLAS_BIT | static_cast<std::uint32_t>(unique_id); }
constexpr bool is_atlas(const UiTextureKey key) { return (key & ATLAS_BIT) != 0; }
}

// Immutable full-texture pixel copy of a UI-managed texture.
struct UiTexturePixels
{
	ImTextureFormat format = ImTextureFormat_RGBA32;
	int width = 0;
	int height = 0;
	std::vector<unsigned char> pixels;
};

// One UI-managed texture. version changes exactly when pixels change, so the
// renderer can apply the full current state from any single frame.
struct UiTextureEntry
{
	UiTextureKey key = ImTextureID_Invalid;
	std::uint64_t version = 0;
	std::shared_ptr<const UiTexturePixels> pixels;
};

enum class UiRenderSlice { NONE, SHADOW_MAP };

// Replaceable desired state for renderer-owned images shown in the UI.
struct UiImageRequests
{
	MaterialHandle texture_preview;
	UiRenderSlice render_slice = UiRenderSlice::NONE;
};

struct UiDrawListDeleter
{
	void operator()(ImDrawList* list) const { IM_DELETE(list); }
};
using UiDrawListPtr = std::unique_ptr<ImDrawList, UiDrawListDeleter>;

// A completed, self-contained UI frame. Draw-command texture references hold
// only UiTextureKey values.
struct UiFrame
{
	std::vector<UiDrawListPtr> draw_lists;
	ImVec2 display_pos{};
	ImVec2 display_size{};
	ImVec2 framebuffer_scale{ 1.0f, 1.0f };
	std::vector<UiTextureEntry> textures;
	UiImageRequests image_requests;
	// Newest renderer feedback sequence the UI had applied when building this frame.
	std::uint64_t observed_feedback_sequence = 0;
};
using UiFramePtr = std::shared_ptr<const UiFrame>;

struct UiImage
{
	UiTextureKey key = ImTextureID_Invalid;
	std::uint32_t width = 0;
	std::uint32_t height = 0;
};

struct UiBufferCapacity
{
	std::size_t filled = 0;
	std::size_t total = 0;
	bool operator==(const UiBufferCapacity&) const = default;
};

struct UiTexturePreviewResult
{
	MaterialID material;
	std::optional<UiImage> image;
	std::optional<std::string> error;
};

// Renderer-to-UI values. A newer feedback record replaces older ones entirely.
struct UiRendererFeedback
{
	std::uint64_t sequence = 0;
	std::optional<UiTexturePreviewResult> texture_preview;
	std::optional<UiImage> render_slice;
	std::vector<UiBufferCapacity> buffer_capacities;
};
using UiRendererFeedbackPtr = std::shared_ptr<const UiRendererFeedback>;

// Single-producer latest-wins mailbox. Readers may retain any returned value.
template<typename T> class UiMailbox
{
public:
	void publish(std::shared_ptr<const T> value) { latest.store(std::move(value), std::memory_order_release); }
	std::shared_ptr<const T> load() const { return latest.load(std::memory_order_acquire); }

private:
	std::atomic<std::shared_ptr<const T>> latest;
};

// The only state shared between the UI thread and the UI renderer.
class UiRendererChannel
{
public:
	void publish_frame(UiFramePtr frame) { frames.publish(std::move(frame)); }
	UiFramePtr load_frame() const { return frames.load(); }

	// The renderer assigns increasing sequence numbers; see UiRendererFeedback.
	void publish_feedback(UiRendererFeedbackPtr feedback) { feedback_mailbox.publish(std::move(feedback)); }
	UiRendererFeedbackPtr load_feedback() const { return feedback_mailbox.load(); }

	void set_loading(const bool value) { loading.store(value, std::memory_order_release); }
	bool is_loading() const { return loading.load(std::memory_order_acquire); }

	void request_screenshot() { screenshot_requested.store(true, std::memory_order_release); }
	bool consume_screenshot_request() { return screenshot_requested.exchange(false, std::memory_order_acq_rel); }

	void request_recording_toggle(const std::uint32_t fps)
	{
		if (recording.load(std::memory_order_acquire))
		{
			stop_recording_requested.store(true, std::memory_order_release);
			start_recording_fps.store(0, std::memory_order_release);
		}
		else
		{
			start_recording_fps.store(fps, std::memory_order_release);
			stop_recording_requested.store(false, std::memory_order_release);
		}
	}
	std::optional<std::uint32_t> consume_start_recording_request()
	{
		const auto fps = start_recording_fps.exchange(0, std::memory_order_acq_rel);
		return fps ? std::optional<std::uint32_t>(fps) : std::nullopt;
	}
	bool consume_stop_recording_request() { return stop_recording_requested.exchange(false, std::memory_order_acq_rel); }
	void set_recording(const bool value) { recording.store(value, std::memory_order_release); }
	bool is_recording() const { return recording.load(std::memory_order_acquire); }

private:
	UiMailbox<UiFrame> frames;
	UiMailbox<UiRendererFeedback> feedback_mailbox;
	std::atomic<bool> loading = false;
	std::atomic<bool> screenshot_requested = false;
	std::atomic<std::uint32_t> start_recording_fps = 0;
	std::atomic<bool> stop_recording_requested = false;
	std::atomic<bool> recording = false;
};
