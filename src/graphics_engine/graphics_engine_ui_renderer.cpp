#include "graphics_engine_ui_renderer.hpp"
#include "utility.hpp"
#include <quill/LogMacros.h>
#include "graphics_engine.hpp"
#include "renderers/renderers.hpp"

#include <ImGui/imgui_impl_vulkan.h>
#include <imgui.h>

#include <algorithm>
#include <climits>
#include <cstring>
#include <stdexcept>


UiRenderer::UiRenderer(GraphicsEngine& engine) :
	GraphicsEngineBaseModule(engine)
{
}

UiRenderer::Session::Session(UiRenderer& renderer) : renderer(renderer)
{
	renderer.start();
}

UiRenderer::Session::~Session()
{
	renderer.stop();
}

void UiRenderer::start()
{
	context = ImGui::CreateContext();
	ImGui::SetCurrentContext(context);
	ImGui::GetIO().IniFilename = nullptr;
	initialize_backend();
	refresh_render_slice_image();
}

void UiRenderer::stop()
{
	if (!context)
		return;
	// Runs from a session destructor, so a failure is logged rather than thrown.
	if (const auto result = vkDeviceWaitIdle(get_graphics_engine().get_logical_device()); result != VK_SUCCESS)
		LOG_ERROR(Utility::get_logger(), "UiRenderer: vkDeviceWaitIdle failed with VkResult {}", static_cast<int>(result));
	resolved_lists.clear();
	resolved_draw_data.Clear();
	resolved_frame = nullptr;
	frame.reset();
	release_render_slice_image();
	registry.release_all();
	ImGui_ImplVulkan_Shutdown();
	ImGui::DestroyContext(context);
	context = nullptr;
}

void UiRenderer::initialize_backend()
{
	auto& engine = get_graphics_engine();
	ImGui_ImplVulkan_InitInfo init_info{};
	init_info.ApiVersion = VK_API_VERSION_1_4;
	init_info.Instance = engine.get_instance();
	init_info.PhysicalDevice = engine.get_physical_device();
	init_info.Device = engine.get_logical_device();
	init_info.QueueFamily = engine.findQueueFamilies(engine.get_physical_device()).graphicsFamily.value();
	init_info.Queue = engine.get_graphics_queue();
	// Keep UI descriptors isolated from the engine's combined-image-sampler
	// pool: the backend uses separate sampled-image and sampler descriptor types.
	init_info.DescriptorPool = VK_NULL_HANDLE;
	init_info.DescriptorPoolSize = 64;
	init_info.MinImageCount = std::max(2u, engine.get_num_swapchain_images());
	init_info.ImageCount = init_info.MinImageCount;
	// UI uses a dedicated single-sample pipeline over the presentation image.
	const VkFormat presentation_format = engine.get_swap_chain().get_image_format();
	VkPipelineRenderingCreateInfo rendering_info{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	rendering_info.colorAttachmentCount = 1;
	rendering_info.pColorAttachmentFormats = &presentation_format;
	init_info.UseDynamicRendering = true;
	init_info.PipelineInfoMain.PipelineRenderingCreateInfo = rendering_info;
	init_info.PipelineInfoMain.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
	ImGui_ImplVulkan_Init(&init_info);
}

void UiRenderer::update()
{
	if (!context)
		return;
	if (const UiFramePtr latest = get_graphics_engine().get_ui_channel().load_frame(); latest && latest != frame)
	{
		frame = latest;
		registry.accept(*frame, get_graphics_engine().get_last_submitted_serial());
	}
	if (auto feedback = registry.take_feedback())
		get_graphics_engine().get_ui_channel().publish_feedback(std::move(feedback));
}

void UiRenderer::resolve_frame()
{
	resolved_lists.clear();
	resolved_draw_data.Clear();
	resolved_frame = frame.get();
	resolved_generation = registry.get_generation();
	resolved_draw_data.Valid = true;
	resolved_draw_data.DisplayPos = frame->display_pos;
	resolved_draw_data.DisplaySize = frame->display_size;
	resolved_draw_data.FramebufferScale = frame->framebuffer_scale;
	resolved_draw_data.OwnerViewport = ImGui::GetMainViewport();
	resolved_draw_data.Textures = nullptr;
	for (const auto& source : frame->draw_lists)
	{
		UiDrawListPtr list(source->CloneOutput());
		// Keys without a live binding (e.g. a render slice replaced while the
		// device was idle) are skipped. Commands carry absolute buffer offsets,
		// so dropping one preserves the others and their order.
		ImVector<ImDrawCmd> commands;
		commands.reserve(list->CmdBuffer.Size);
		for (ImDrawCmd command : list->CmdBuffer)
		{
			const UiRendererTexture texture = registry.resolve(command.TexRef._TexID);
			if (texture == 0)
				continue;
			command.TexRef = ImTextureRef(static_cast<ImTextureID>(texture));
			commands.push_back(command);
		}
		list->CmdBuffer.swap(commands);
		resolved_draw_data.TotalVtxCount += list->VtxBuffer.Size;
		resolved_draw_data.TotalIdxCount += list->IdxBuffer.Size;
		resolved_draw_data.CmdLists.push_back(list.get());
		resolved_lists.push_back(std::move(list));
	}
}

void UiRenderer::record(VkCommandBuffer command_buffer)
{
	if (!context || !frame)
		return;
	if (resolved_frame != frame.get() || resolved_generation != registry.get_generation())
		resolve_frame();
	ImGui_ImplVulkan_RenderDrawData(&resolved_draw_data, command_buffer);
}

void UiRenderer::set_buffer_capacities(std::vector<UiBufferCapacity> capacities)
{
	registry.set_buffer_capacities(std::move(capacities));
}

void UiRenderer::release_completed(const SubmissionSerial completed)
{
	if (context)
		registry.release_completed(completed);
}

void UiRenderer::release_per_frame_resources(const bool image_count_changed)
{
	if (context && image_count_changed)
		release_render_slice_image();
}

void UiRenderer::rebuild_per_frame_resources(const bool image_count_changed)
{
	if (!context || !image_count_changed)
		return;
	const uint32_t image_count = get_graphics_engine().get_num_swapchain_images();
	if (image_count > 0)
		ImGui_ImplVulkan_SetImageCount(std::max(2u, image_count));
	refresh_render_slice_image();
}

void UiRenderer::refresh_render_slice_image()
{
	auto& engine = get_graphics_engine();
	if (engine.get_num_swapchain_images() == 0)
		return;
	auto& quad_renderer = engine.get_renderer_mgr().get_renderer(ERendererType::QUAD);
	render_slice_descriptor = ImGui_ImplVulkan_AddTexture(
		engine.get_texture_mgr().fetch_sampler(PbrMaterial::TextureSampler::clamp_to_edge()),
		quad_renderer.get_output_image_view(0),
		VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
	registry.set_render_slice_image(Image{
		reinterpret_cast<UiRendererTexture>(render_slice_descriptor),
		quad_renderer.get_extent().width, quad_renderer.get_extent().height });
}

void UiRenderer::release_render_slice_image()
{
	if (render_slice_descriptor == VK_NULL_HANDLE)
		return;
	// Called with the device idle; frames still naming the old key skip it.
	registry.set_render_slice_image(std::nullopt);
	ImGui_ImplVulkan_RemoveTexture(render_slice_descriptor);
	render_slice_descriptor = VK_NULL_HANDLE;
}

UiRendererTexture UiRenderer::create_texture(const UiTexturePixels& pixels)
{
	auto mirror = std::make_unique<ImTextureData>();
	mirror->Create(pixels.format, pixels.width, pixels.height);
	std::memcpy(mirror->GetPixels(), pixels.pixels.data(), pixels.pixels.size());
	mirror->Status = ImTextureStatus_WantCreate;
	ImGui_ImplVulkan_UpdateTexture(mirror.get());
	const auto texture = static_cast<UiRendererTexture>(mirror->GetTexID());
	mirrors.emplace(texture, std::move(mirror));
	return texture;
}

UiRendererBackend::Image UiRenderer::create_material_image(const MaterialHandle& material)
{
	auto& engine = get_graphics_engine();
	auto references = engine.acquire_material(material);
	try
	{
		const GraphicsEngineTexture& texture = engine.get_texture_mgr().fetch_texture(material);
		const VkDescriptorSet descriptor = ImGui_ImplVulkan_AddTexture(
			engine.get_texture_mgr().fetch_sampler(PbrMaterial::TextureSampler::clamp_to_edge()),
			texture.get_texture_image_view(),
			VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
		const auto key = reinterpret_cast<UiRendererTexture>(descriptor);
		material_images.emplace(key, std::move(references));
		return { key, texture.get_width(), texture.get_height() };
	}
	catch (...)
	{
		engine.release_materials(references);
		throw;
	}
}

void UiRenderer::select_render_slice(const UiRenderSlice slice)
{
	get_graphics_engine().get_renderer_mgr().pipe_output_to_quad_renderer(
		slice == UiRenderSlice::SHADOW_MAP ? ERendererType::SHADOW_MAP : ERendererType::NONE);
}

void UiRenderer::destroy_texture(const UiRendererTexture texture)
{
	if (const auto mirror = mirrors.find(texture); mirror != mirrors.end())
	{
		// The registry only retires textures no submitted work references.
		mirror->second->Status = ImTextureStatus_WantDestroy;
		mirror->second->UnusedFrames = INT_MAX;
		ImGui_ImplVulkan_UpdateTexture(mirror->second.get());
		mirrors.erase(mirror);
		return;
	}
	ImGui_ImplVulkan_RemoveTexture(reinterpret_cast<VkDescriptorSet>(texture));
	if (const auto image = material_images.find(texture); image != material_images.end())
	{
		get_graphics_engine().release_materials(image->second);
		material_images.erase(image);
	}
}
