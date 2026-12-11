#pragma once

#include "engine_base.hpp"
#include "constants.hpp"
#include "graphics_engine_validation_layer.hpp"
#include "graphics_engine_swap_chain.hpp"
#include "graphics_engine_instance.hpp"
#include "graphics_engine_device.hpp"
#include "resource_manager/graphics_resource_manager.hpp"
#include "graphics_renderable.hpp"
#include "render_draw_list.hpp"
#include "graphics_engine_texture_manager.hpp"
#include "texture_compositor.hpp"
#include "graphics_engine_ui_renderer.hpp"
#include "pipeline/pipeline_manager.hpp"
#include "renderers/renderer_manager.hpp"
#include "submission_retirement_queue.hpp"
#include "gpu_resource_references.hpp"
// #include "raytracing.hpp" // Ray tracing is unsupported.
#include "vulkan_wrappers.hpp"
#include "window.hpp"
#include "shared_data_structures.hpp"
#include "queues.hpp"

#include <vulkan/vulkan.hpp>

#include <atomic>
#include <vector>
#include <unordered_set>
#include <optional>
#include <span>


class Analytics;
class GraphicsRenderable;
class VideoRecorder;

struct GraphicsSkeletonResources
{
	SkeletonID id;
	uint32_t frame_allocation_count;
};

// A shared resource whose last graphics-side user was released at `generation`.
template<typename ID>
struct RetiredResource
{
	ID id;
	std::uint64_t generation;
};

struct RetiredGraphicsResources
{
	std::vector<GraphicsRenderableResources> renderables;
	std::vector<GraphicsSkeletonResources> skeletons;
	std::vector<RetiredResource<MaterialID>> materials;
	std::vector<RetiredResource<MeshID>> meshes;

	bool empty() const
	{
		return renderables.empty() && skeletons.empty()
			&& materials.empty() && meshes.empty();
	}
};

class GraphicsEngine : public GraphicsEngineBase
{
public:
	GraphicsEngine() = delete;
	explicit GraphicsEngine(App::Window& window, RuntimeOptions options = {});
	const RuntimeOptions& get_runtime_options() const { return runtime_options; }
	RuntimeGraphicsInfo get_runtime_graphics_info() override;
	uint32_t get_timestamp_valid_bits();
	float get_timestamp_period();
	uint64_t next_observation_submission() { return ++observation_submission; }
	virtual ~GraphicsEngine() override;

	void run() final;
	bool has_presented_frame(uint64_t number) const final
	{
		return has_presented.load(std::memory_order_acquire)
			&& presented_frame_number.load(std::memory_order_acquire) >= number;
	}
	void request_shutdown() final
	{
		should_shutdown.store(true, std::memory_order_release);
		window.wake_presentation_waiters();
		get_recording_session().stop();
		if (auto* capture = get_frame_capture_session())
			capture->cancel_all();
	}

public: // getters and setters
	VkExtent2D get_extent();
	void set_extent(VkExtent2D extent) { active_extent = extent; }
	App::Window& get_window();
	std::unordered_map<RenderableID, std::unique_ptr<GraphicsRenderable>>& get_renderables()
	{ 
		return renderables;
	}
	const GraphicsDrawLists& get_draw_lists() const { return draw_lists; }
	GraphicsRenderable& get_renderable(RenderableID id) { return *renderables.at(id); }
	ERenderMode get_render_mode() const { return get_render_frame().view.render_mode; }
	const auto& get_stenciled_object_ids() const
	{
		return get_render_frame().view.stenciled_objects;
	}
	VkDevice& get_logical_device() { return device.get_logical_device(); }
	VmaAllocator get_allocator() const { return device.get_allocator(); }
	VkPhysicalDevice& get_physical_device() { return device.get_physical_device(); }
	VkInstance& get_instance() { return instance.get(); }
	VkQueue& get_present_queue() { return present_queue; }
	VkQueue& get_graphics_queue() { return graphics_queue; }
	VkSurfaceKHR& get_window_surface() { return instance.window_surface; }
	GraphicsEngineSwapChain& get_swap_chain() { return swap_chain; }
	uint32_t get_num_swapchain_images() { return swap_chain.get_num_images(); }
	VkCommandPool& get_command_pool() { return get_rsrc_mgr().get_command_pool(); }
	GraphicsEnginePipelineManager& get_pipeline_mgr() { return pipeline_mgr; }
	GraphicsEngineTextureManager& get_texture_mgr() { return texture_mgr; }
	TextureCompositor& get_texture_compositor() { return texture_compositor; }
	// GraphicsEngineRayTracing& get_raytracing_module() { return raytracing_component; }
	UiRenderer& get_ui_renderer() { return ui_renderer; }
	VideoRecorder& get_video_recorder() { return *video_recorder; }
	RendererManager& get_renderer_mgr() { return renderer_mgr; }
	GraphicsResourceManager& get_rsrc_mgr() { return rsrc_mgr; }
	const GraphicsResourceManager& get_rsrc_mgr() const { return rsrc_mgr; }
	GraphicsEngineDevice& get_device_module() { return device; }
	void set_fps(const float fps) { this->fps.store(fps, std::memory_order_relaxed); }
	float get_fps() const final { return fps.load(std::memory_order_relaxed); }
	static constexpr VkSampleCountFlagBits get_msaa_samples() { return VK_SAMPLE_COUNT_4_BIT; }
	const RenderFrame& get_render_frame() const { return *accepted_render_frame; }
	const RenderableState& get_renderable_state(RenderableID id) const
	{
		return accepted_render_frame->renderables.at(renderable_indices.at(id));
	}
	const RenderSkeletonPose& get_render_skeleton_pose(SkeletonID id) const
	{
		return accepted_render_frame->skeletons.at(render_skeleton_indices.at(id));
	}
	SubmissionSerial register_graphics_submission();
	SubmissionSerial get_last_submitted_serial() const { return last_submitted_serial; }
	void complete_graphics_submission(SubmissionSerial serial);
	// Records a graphics-side user of a material and of any composition layers
	// it samples. Returns the acquired IDs to pass to release_materials().
	std::vector<MaterialID> acquire_material(const MaterialHandle& material);
	// Releases acquired materials; GPU data whose last user this was is freed
	// once every submission that could reference it has completed.
	void release_materials(std::span<const MaterialID> ids);

private:
	std::atomic<bool> should_shutdown = false;
	std::atomic<bool> has_presented = false;
	std::atomic<uint64_t> presented_frame_number = 0;
	RenderFramePtr loading_frame;
	size_t loading_renderable_index = 0;
	std::unordered_map<RenderableID, std::unique_ptr<GraphicsRenderable>> loading_renderables;
	VkQueue graphics_queue;
	VkQueue present_queue;
	std::unordered_map<RenderableID, std::unique_ptr<GraphicsRenderable>> renderables;
	GraphicsDrawLists draw_lists;
	std::unique_ptr<Analytics> FPS_tracker;
	std::optional<VkFormat> depth_format;
	// Written by the graphics thread, read by the game thread.
	std::atomic<float> fps = 0.0f;

// if confused about the different vulkan definitions see here
// https://stackoverflow.com/questions/39557141/what-is-the-difference-between-framebuffer-and-image-in-vulkan

public: // swap chain
	void recreate_swap_chain(); // useful for when size of window is changing
	// Single-time commands flush pending uploads first, then wait for the graphics queue to idle.
	VkCommandBuffer begin_single_time_commands();
	void end_single_time_commands(VkCommandBuffer command_buffer);

	// Completes the copy before returning.
	void copy_buffer(VkBuffer src_buffer, VkBuffer dest_buffer, size_t size);

	// an image is an actual piece of data memory, similar to a buffer
	void create_image(uint32_t width, 
					  uint32_t height, 
					  VkFormat format,
					  VkImageTiling tiling,
					  VkImageUsageFlags usage,
					  VkMemoryPropertyFlags properties,
					  VkImage& image,
					  VmaAllocation& allocation,
					  VkSampleCountFlagBits num_samples=VkSampleCountFlagBits::VK_SAMPLE_COUNT_1_BIT,
					  const uint32_t layer_count = 1, // for creating a cube map
					  const VkImageCreateFlags flags = 0, // for creating a cube map
					  const uint32_t mip_levels = 1);

	// an image view is just a view of an image, it does not mutate the image
	// i.e. string_view vs string
	VkImageView create_image_view(VkImage& image,
								  VkFormat format,
								  VkImageAspectFlags aspect_flags,
								  VkImageViewType view_type = VkImageViewType::VK_IMAGE_VIEW_TYPE_2D,
								  const uint32_t layer_count = 1,
								  const uint32_t mip_levels = 1); // for cube map

	void transition_image_layout(
		VkImage image, 
		VkImageLayout old_layout, 
		VkImageLayout new_layout, 
		VkCommandBuffer command_buffer = nullptr, // nullptr records into the pending upload batch
		const uint32_t layer_count = 1,
		const uint32_t mip_levels = 1); // for cubemaps
								  
	VkFormat find_depth_format();

public: // other
	QueueFamilyIndices findQueueFamilies(VkPhysicalDevice device);

private: // core components
	RuntimeOptions runtime_options;
	uint64_t observation_submission = 0;
	App::Window& window;
	RenderFramePtr accepted_render_frame;
	std::unordered_map<RenderableID, uint32_t> renderable_indices;
	std::unordered_map<SkeletonID, uint32_t> render_skeleton_indices;
	std::unordered_map<SkeletonID, uint32_t> graphics_skeleton_frame_counts;
	SubmissionRetirementQueue<RetiredGraphicsResources> retirement_queue;
	GpuResourceReferences<MeshID> mesh_references;
	GpuResourceReferences<MaterialID> material_references;
	SubmissionSerial last_submitted_serial = 0;
	SubmissionSerial completed_submission_serial = 0;
	bool environment_lighting_initialized = false;
	std::optional<RenderableID> environment_lighting_source;
	GraphicsEngineInstance instance;
	GraphicsEngineValidationLayer validation_layer;
	GraphicsEngineDevice device;
	VkExtent2D active_extent{};
	GraphicsEngineTextureManager texture_mgr;
	GraphicsResourceManager rsrc_mgr;
	RendererManager renderer_mgr;
	GraphicsEngineSwapChain swap_chain;
	GraphicsEnginePipelineManager pipeline_mgr;
	TextureCompositor texture_compositor;
	// GraphicsEngineRayTracing raytracing_component;
	UiRenderer ui_renderer;
	std::unique_ptr<VideoRecorder> video_recorder;

private:
	void accept_latest_render_frame();
	void configure_environment_lighting(const RenderFrame& frame);
	void reconcile_topology(const RenderFrame& frame);
	void prepare_skeleton_buffers(const RenderFrame& frame);
	bool prepare_loading_frame(const RenderFramePtr& frame);
	void acquire_renderable_resources(const GraphicsRenderable& renderable);
	void release_renderable_resources(
		const GraphicsRenderable& renderable, RetiredGraphicsResources& retired);
	void release_material(MaterialID id, RetiredGraphicsResources& retired);
	void enqueue_retirement(RetiredGraphicsResources resources);
	void release_retired_resources(RetiredGraphicsResources resources);
	void rebuild_per_image_resources();
	void create_renderable_buffers(GraphicsRenderable& renderable);
	void create_renderable_dsets(GraphicsRenderable& renderable);
};
