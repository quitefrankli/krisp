#pragma once

#include "gui/ui_frame.hpp"
#include "submission_retirement_queue.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>


// Renderer-side texture binding, as the graphics backend identifies it (for
// Vulkan, a descriptor set handle). 0 means none.
using UiRendererTexture = std::uint64_t;

// Graphics-API operations the UI renderer needs. Implemented with Vulkan by
// UiRenderer and by fakes in tests. Graphics thread only.
class UiRendererBackend
{
public:
	struct Image
	{
		UiRendererTexture texture = 0;
		std::uint32_t width = 0;
		std::uint32_t height = 0;
	};

	virtual ~UiRendererBackend() = default;
	virtual UiRendererTexture create_texture(const UiTexturePixels& pixels) = 0;
	// Throws when the material's texture cannot be shown.
	virtual Image create_material_image(const MaterialHandle& material) = 0;
	// Routes the requested intermediate render output into the slice image.
	virtual void select_render_slice(UiRenderSlice slice) = 0;
	// Called only once no submitted GPU work can reference the texture.
	virtual void destroy_texture(UiRendererTexture texture) = 0;
};

// Reconciles published UI frames with renderer-owned textures: mirrors the
// UI's texture table, realises requested images, resolves draw-command keys,
// and retires bindings only when no pending, consumed or in-flight frame can
// still reference them. Graphics thread only.
class UiTextureRegistry
{
public:
	explicit UiTextureRegistry(UiRendererBackend& backend) : backend(backend) {}
	UiTextureRegistry(const UiTextureRegistry&) = delete;
	UiTextureRegistry& operator=(const UiTextureRegistry&) = delete;

	// newest_submission is the newest submission that may reference bindings
	// accepted from earlier frames.
	void accept(const UiFrame& frame, SubmissionSerial newest_submission);
	void set_buffer_capacities(std::vector<UiBufferCapacity> capacities);
	// Replaces the slice image binding while the device is idle; the old key
	// stops resolving immediately. The caller owns the binding's lifetime.
	void set_render_slice_image(std::optional<UiRendererBackend::Image> image);

	// Returns 0 for keys with no live binding; such draws must be skipped.
	UiRendererTexture resolve(UiTextureKey key) const;
	// Increments whenever resolve() results may have changed.
	std::uint64_t get_generation() const { return generation; }

	// Returns the next feedback record when anything changed since the last call.
	UiRendererFeedbackPtr take_feedback();

	void release_completed(SubmissionSerial completed);
	// The caller guarantees that no submitted work can reference any binding.
	void release_all();

private:
	struct AtlasTexture
	{
		std::uint64_t version = 0;
		UiRendererTexture texture = 0;
	};
	struct Retired
	{
		std::vector<UiRendererTexture> textures;
		std::vector<MaterialHandle> owners;
	};
	struct PendingImage
	{
		std::uint64_t replaced_in_sequence = 0;
		UiTextureKey key = ImTextureID_Invalid;
		UiRendererTexture texture = 0;
		MaterialHandle owner;
	};

	void accept_textures(const UiFrame& frame, Retired& retired);
	void accept_texture_preview(const UiFrame& frame);
	void accept_render_slice(const UiFrame& frame);
	void retire_observed_images(const UiFrame& frame, Retired& retired);
	void destroy(Retired retired);

	UiRendererBackend& backend;
	std::unordered_map<UiTextureKey, AtlasTexture> atlas;
	std::unordered_map<UiTextureKey, UiRendererTexture> images;
	MaterialHandle preview_owner;
	std::optional<UiTextureKey> preview_key;
	UiRenderSlice render_slice = UiRenderSlice::NONE;
	std::optional<UiRendererBackend::Image> render_slice_image;
	std::optional<UiTextureKey> render_slice_key;
	std::vector<PendingImage> pending_images;
	SubmissionRetirementQueue<Retired> retirements;
	UiRendererFeedback feedback;
	bool feedback_changed = false;
	std::uint64_t generation = 0;
	UiTextureKey next_image_key = 1;
};
