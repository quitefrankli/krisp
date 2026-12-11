#pragma once

#include "graphics_engine_base_module.hpp"
#include "ui_texture_registry.hpp"
#include "gui/ui_frame.hpp"

#include <imgui.h>
#include <vulkan/vulkan.h>

#include <memory>
#include <optional>
#include <unordered_map>
#include <vector>


// Graphics-thread renderer for UI frames published by the UI thread. Owns a
// private ImGui context that hosts only the Vulkan renderer backend; it never
// builds UI and never touches the UI thread's context.
class UiRenderer : public GraphicsEngineBaseModule, private UiRendererBackend
{
public:
	explicit UiRenderer(GraphicsEngine& engine);

	// Creates the renderer context and backend on the calling (graphics)
	// thread and tears them down, with every UI texture, on destruction.
	class Session
	{
	public:
		explicit Session(UiRenderer& renderer);
		~Session();
		Session(const Session&) = delete;
		Session& operator=(const Session&) = delete;

	private:
		UiRenderer& renderer;
	};

	// Accepts the latest published UI frame and publishes renderer feedback.
	void update();
	// Records the accepted UI frame into a command buffer inside a rendering scope.
	void record(VkCommandBuffer command_buffer);
	void set_buffer_capacities(std::vector<UiBufferCapacity> capacities);
	void release_completed(SubmissionSerial completed);
	void release_per_frame_resources(bool image_count_changed);
	void rebuild_per_frame_resources(bool image_count_changed);

private:
	UiRendererTexture create_texture(const UiTexturePixels& pixels) override;
	Image create_material_image(const MaterialHandle& material) override;
	void select_render_slice(UiRenderSlice slice) override;
	void destroy_texture(UiRendererTexture texture) override;

	void start();
	void stop();
	void initialize_backend();
	void refresh_render_slice_image();
	void release_render_slice_image();
	void resolve_frame();

	ImGuiContext* context = nullptr;
	UiTextureRegistry registry{ *this };
	UiFramePtr frame;
	// Copy of the accepted frame with texture keys replaced by bindings.
	std::vector<UiDrawListPtr> resolved_lists;
	ImDrawData resolved_draw_data;
	const UiFrame* resolved_frame = nullptr;
	std::uint64_t resolved_generation = 0;
	std::unordered_map<UiRendererTexture, std::unique_ptr<ImTextureData>> mirrors;
	// Materials each material image keeps in use until it is destroyed.
	std::unordered_map<UiRendererTexture, std::vector<MaterialID>> material_images;
	VkDescriptorSet render_slice_descriptor = VK_NULL_HANDLE;
};
