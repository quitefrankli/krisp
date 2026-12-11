#include "graphics_engine.hpp"
#include "graphics_engine/vulkan_result.hpp"
#include "dynamic_rendering.hpp"
#include "video_recorder.hpp"

#include "shared_data_structures.hpp"
#include "analytics.hpp"
#include "entity_component_system/mesh_system.hpp"
#include "entity_component_system/material_system.hpp"
#include "constants.hpp"
#include "renderable/material_group.hpp"
#include "renderable/composited_texture_material.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtx/string_cast.hpp>
#include <fmt/core.h>
#include <fmt/color.h>
#include <quill/LogMacros.h>

#include <stdexcept>
#include <array>
#include <thread>
#include <chrono>
#include <vector>
#include <iostream>

GraphicsEngine::GraphicsEngine(App::Window& window_, RuntimeOptions options) :
	runtime_options(std::move(options)),
	window(window_),
	instance(*this),
	validation_layer(*this),
	device(*this),
	texture_mgr(*this),
	rsrc_mgr(*this),
	renderer_mgr(*this),
	swap_chain(*this),
	pipeline_mgr(*this),
	texture_compositor(*this),
	// raytracing_component(*this),
	ui_renderer(*this),
	video_recorder(std::make_unique<VideoRecorder>())
{
	FPS_tracker = std::make_unique<Analytics>("FPS Tracker",
		[this](float fps) {
			set_fps(fps = float(1e6) / fps);
		}, 1, CSTS::TRACKER_LOG_PERIOD_SECONDS);
}

GraphicsEngine::~GraphicsEngine()
{
	fmt::print("GraphicsEngine: cleaning up\n");
	try { get_rsrc_mgr().flush_uploads(); }
	catch (const std::exception& error) { fmt::print("Upload cleanup failed: {}\n", error.what()); }
	if (const auto result = vkDeviceWaitIdle(get_logical_device()); result != VK_SUCCESS)
		fmt::print("GraphicsEngine: vkDeviceWaitIdle failed with VkResult {}\n", static_cast<int>(result));
	try { swap_chain.drain(); }
	catch (const std::exception& error) { fmt::print("Presentation cleanup failed: {}\n", error.what()); }
	renderables.clear();
	loading_renderables.clear();
	loading_frame.reset();
	for (const auto& [id, frame_allocation_count] : graphics_skeleton_frame_counts)
	{
		for (uint32_t frame_index = 0;
			frame_index < frame_allocation_count; ++frame_index)
		{
			get_rsrc_mgr().free_buffer(SkeletonFrameID{id, frame_index});
		}
	}
	graphics_skeleton_frame_counts.clear();
	for (auto& resources : retirement_queue.release_all())
		release_retired_resources(std::move(resources));
}

SubmissionSerial GraphicsEngine::register_graphics_submission()
{
	if (last_submitted_serial == std::numeric_limits<SubmissionSerial>::max())
		throw std::overflow_error("GraphicsEngine: graphics submission serial overflow");
	return ++last_submitted_serial;
}

void GraphicsEngine::complete_graphics_submission(const SubmissionSerial serial)
{
	completed_submission_serial = std::max(completed_submission_serial, serial);
	for (auto& resources : retirement_queue.release_completed(completed_submission_serial))
		release_retired_resources(std::move(resources));
	ui_renderer.release_completed(completed_submission_serial);
}

QueueFamilyIndices GraphicsEngine::findQueueFamilies(VkPhysicalDevice device)
{
	uint32_t family_count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, nullptr);
	std::vector<VkQueueFamilyProperties> families(family_count);
	vkGetPhysicalDeviceQueueFamilyProperties(device, &family_count, families.data());

	return select_queue_families(families, [&](const uint32_t family)
	{
		VkBool32 present_support = VK_FALSE;
		vkGetPhysicalDeviceSurfaceSupportKHR(device, family, get_window_surface(), &present_support);
		return present_support == VK_TRUE;
	});
}

uint32_t GraphicsEngine::get_timestamp_valid_bits()
{
	const auto family = findQueueFamilies(get_physical_device()).graphicsFamily.value();
	uint32_t count = 0;
	vkGetPhysicalDeviceQueueFamilyProperties(get_physical_device(), &count, nullptr);
	std::vector<VkQueueFamilyProperties> properties(count);
	vkGetPhysicalDeviceQueueFamilyProperties(get_physical_device(), &count, properties.data());
	return properties.at(family).timestampValidBits;
}

float GraphicsEngine::get_timestamp_period()
{
	return device.get_physical_device_properties().properties.limits.timestampPeriod;
}

RuntimeGraphicsInfo GraphicsEngine::get_runtime_graphics_info()
{
	RuntimeGraphicsInfo info;
	const auto& properties = device.get_physical_device_properties().properties;
	const auto extent = swap_chain.get_extent();
	info.width = extent.width;
	info.height = extent.height;
	info.requested_width = runtime_options.width.value_or(1400);
	info.requested_height = runtime_options.height.value_or(800);
	info.vendor_id = properties.vendorID;
	info.device_id = properties.deviceID;
	info.device_name = properties.deviceName;
	info.driver_version = properties.driverVersion;
	info.api_version = properties.apiVersion;
	info.validation_enabled = GraphicsEngineValidationLayer::is_enabled();
	info.timestamp_valid_bits = get_timestamp_valid_bits();
	info.timestamp_period_ns = get_timestamp_period();
	info.swapchain_images = swap_chain.get_num_images();
	info.vertex_buffer_bytes = runtime_options.vertex_buffer_bytes.value_or(GraphicsBufferManager::VERTEX_BUFFER_CAPACITY);
	info.index_buffer_bytes = runtime_options.index_buffer_bytes.value_or(GraphicsBufferManager::INDEX_BUFFER_CAPACITY);
	const auto mode = swap_chain.get_present_mode();
	info.presentation_mode = mode == VK_PRESENT_MODE_IMMEDIATE_KHR ? "immediate"
		: mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "fifo";
	info.requested_presentation_mode = runtime_options.presentation == PresentationPreference::Uncapped
		? "immediate" : "mailbox";
	if (info.presentation_mode != info.requested_presentation_mode)
		info.configuration_note = "Requested presentation mode unavailable; using supported fallback";
	if (!info.timestamp_valid_bits || !(info.timestamp_period_ns > 0.0))
		info.gpu_unavailable_reason = "Selected graphics queue has no usable timestamps";
	if (info.width != info.requested_width || info.height != info.requested_height)
		info.configuration_note += "; effective framebuffer extent differs from request";
	return info;
}

void GraphicsEngine::run() {
	try {
		const UiRenderer::Session ui_session(ui_renderer);
		Analytics analytics(
			"GraphicsEngine: avg loop processing period (excluding sleep)",
			CSTS::TRACKER_LOG_PERIOD_SECONDS);
		FPS_tracker->start();
		Utility::LoopSleeper loop_sleeper(std::chrono::milliseconds(17));
		std::optional<RuntimePacer> pacer;
		if (runtime_options.render_hz && *runtime_options.render_hz > 0.0)
			pacer.emplace(*runtime_options.render_hz);
		const auto pace = [&] {
			if (pacer)
			{
				const auto pacing = pacer->wait();
				if (runtime_options.observation)
				{
					runtime_options.observation->record_graphics(RuntimeSample{
						.kind = RuntimeSampleKind::GraphicsSleep,
						.begin_ns = pacing.begin_ns, .end_ns = pacing.end_ns });
					runtime_options.observation->record_graphics(RuntimeSample{
						.kind = RuntimeSampleKind::GraphicsDeadline,
						.begin_ns = pacing.deadline_ns, .end_ns = pacing.end_ns,
						.missed_slots = pacing.missed_slots });
				}
			}
			else if (!runtime_options.render_hz) loop_sleeper();
		};
		auto presentation_generation = window.get_presentation_state().generation;
		bool recovery_required = false;
		while (!should_shutdown.load(std::memory_order_acquire))
		{
			// for FPS
			FPS_tracker->stop();
			FPS_tracker->start();

			analytics.start();
			const auto work_start = runtime_options.observation ? runtime_now_ns() : 0;

			accept_latest_render_frame();
			if (!accepted_render_frame)
			{
				analytics.stop();
				pace();
				continue;
			}

			const auto presentation = window.get_presentation_state();
			if (presentation.iconified || presentation.framebuffer_width <= 0 || presentation.framebuffer_height <= 0)
			{
				get_recording_session().set_suspended(true);
				swap_chain.drain();
				if (auto* capture = get_frame_capture_session())
					capture->set_suspended(true);
				analytics.stop();
				window.wait_for_presentation_change(presentation.generation, should_shutdown);
				if (pacer) pacer->reset(runtime_now_ns());
				continue;
			}
			get_recording_session().set_suspended(false);
			if (auto* capture = get_frame_capture_session()) capture->set_suspended(false);
			if (recovery_required || presentation.generation != presentation_generation)
			{
				if (recovery_required || active_extent.width != static_cast<uint32_t>(presentation.framebuffer_width)
					|| active_extent.height != static_cast<uint32_t>(presentation.framebuffer_height))
					recreate_swap_chain();
				presentation_generation = presentation.generation;
				recovery_required = false;
			}
			ui_renderer.update();

			// raytracing_component.process();
			const auto outcome = swap_chain.draw();
			recovery_required = outcome.recreate;
			if (!outcome.presented) { analytics.stop(); pace(); continue; }
			presented_frame_number.store(accepted_render_frame->frame_number, std::memory_order_release);
			has_presented.store(true, std::memory_order_release);

			analytics.stop();
			if (runtime_options.observation)
				runtime_options.observation->record_graphics(RuntimeSample{
					.kind = RuntimeSampleKind::Graphics,
					.begin_ns = work_start, .end_ns = runtime_now_ns(),
					.frame_number = accepted_render_frame->frame_number,
					.tick_index = accepted_render_frame->simulation_tick,
					.publication_ns = accepted_render_frame->publication_ns });

			pace();

		}
    } catch (const std::exception& e) {
		fmt::print(fg(fmt::color::red), "GraphicsEngine Exception Thrown!: {}\n", e.what());
		if (auto* capture = get_frame_capture_session())
			capture->fail_all(e.what());
        throw;
	} catch (...) {
		fmt::print(fg(fmt::color::red), "GraphicsEngine Exception Thrown!: UNKNOWN\n");
		if (auto* capture = get_frame_capture_session())
			capture->fail_all("graphics submission failed with an unknown error");
        throw;
	}
}

void GraphicsEngine::accept_latest_render_frame()
{
	const auto publication = load_latest_completed_render_frames();
	if (!publication || publication->current == accepted_render_frame)
		return;

	const RenderFramePtr next_frame = publication->current;
	// The mailbox has validated definitions; an unchanged revision keeps their order too.
	const bool same_topology = accepted_render_frame && next_frame->topology_revision
		&& next_frame->topology_revision == accepted_render_frame->topology_revision;
	if (!same_topology)
	{
		for (const auto& state : next_frame->renderables)
			if (!state.definition)
				throw std::runtime_error("GraphicsEngine: renderable definition is empty");
		for (const auto& pose : next_frame->skeletons)
			if (!pose.definition)
				throw std::runtime_error("GraphicsEngine: skeleton definition is empty");
	}
	const auto& observation = runtime_options.observation;
	const auto record_upload = [&](uint64_t begin_ns)
	{
		if (begin_ns)
			observation->record_graphics(RuntimeSample{
				.kind = RuntimeSampleKind::ResourceUpload,
				.begin_ns = begin_ns, .end_ns = runtime_now_ns() });
	};
	if (get_ui_channel().is_loading())
	{
		const auto begin_ns = observation && observation->active() ? runtime_now_ns() : 0;
		const bool prepared = prepare_loading_frame(next_frame);
		record_upload(begin_ns);
		if (!prepared)
			return;
	}
	if (same_topology)
	{
		accepted_render_frame = next_frame;
		return;
	}

	bool topology_changed = !accepted_render_frame
		|| accepted_render_frame->renderables.size() != next_frame->renderables.size()
		|| accepted_render_frame->skeletons.size() != next_frame->skeletons.size();
	if (!topology_changed)
	{
		for (const auto& state : next_frame->renderables)
			if (!renderable_indices.contains(state.definition->id))
			{
				topology_changed = true;
				break;
			}
	}
	if (!topology_changed)
	{
		for (const auto& pose : next_frame->skeletons)
			if (!render_skeleton_indices.contains(pose.definition->id))
			{
				topology_changed = true;
				break;
			}
	}

	accepted_render_frame = next_frame;
	renderable_indices.clear();
	renderable_indices.reserve(accepted_render_frame->renderables.size());
	for (uint32_t index = 0; index < accepted_render_frame->renderables.size(); ++index)
	{
		const auto& state = accepted_render_frame->renderables[index];
		if (!renderable_indices.emplace(state.definition->id, index).second)
			throw std::runtime_error("GraphicsEngine: duplicate renderable ID");
	}

	render_skeleton_indices.clear();
	render_skeleton_indices.reserve(accepted_render_frame->skeletons.size());
	for (uint32_t index = 0; index < accepted_render_frame->skeletons.size(); ++index)
	{
		const auto& pose = accepted_render_frame->skeletons[index];
		if (!render_skeleton_indices.emplace(pose.definition->id, index).second)
			throw std::runtime_error("GraphicsEngine: duplicate skeleton ID");
	}
	for (const auto& state : accepted_render_frame->renderables)
		if (state.definition->skeleton_id
			&& !render_skeleton_indices.contains(*state.definition->skeleton_id))
		{
			throw std::runtime_error("GraphicsEngine: renderable references a missing skeleton");
		}

	if (!topology_changed)
		return;

	const auto begin_ns = observation && observation->active() ? runtime_now_ns() : 0;
	reconcile_topology(*accepted_render_frame);
	record_upload(begin_ns);

}

void GraphicsEngine::reconcile_topology(const RenderFrame& frame)
{
	configure_environment_lighting(frame);
	RetiredGraphicsResources retired;

	std::unordered_set<RenderableID> renderable_ids;
	renderable_ids.reserve(frame.renderables.size());
	for (const auto& state : frame.renderables)
		renderable_ids.insert(state.definition->id);
	std::unordered_set<SkeletonID> skeleton_ids;
	skeleton_ids.reserve(frame.skeletons.size());
	for (const auto& pose : frame.skeletons)
		skeleton_ids.insert(pose.definition->id);

	retired.renderables.reserve(renderables.size());
	for (auto it = renderables.begin(); it != renderables.end();)
	{
		if (renderable_ids.contains(it->first))
		{
			++it;
			continue;
		}
		auto removed = renderables.extract(it++);
		release_renderable_resources(*removed.mapped(), retired);
		retired.renderables.push_back(removed.mapped()->take_graphics_resources());
	}

	retired.skeletons.reserve(graphics_skeleton_frame_counts.size());
	for (auto it = graphics_skeleton_frame_counts.begin();
		it != graphics_skeleton_frame_counts.end();)
	{
		if (skeleton_ids.contains(it->first))
		{
			++it;
			continue;
		}
		auto removed = graphics_skeleton_frame_counts.extract(it++);
		retired.skeletons.push_back(
			GraphicsSkeletonResources{removed.key(), removed.mapped()});
	}
	enqueue_retirement(std::move(retired));

	prepare_skeleton_buffers(frame);

	for (const auto& state : frame.renderables)
	{
		if (renderables.contains(state.definition->id))
			continue;

		auto graphics_renderable =
			std::make_unique<GraphicsRenderable>(*this, state.definition);
		acquire_renderable_resources(*graphics_renderable);
		create_renderable_buffers(*graphics_renderable);
		create_renderable_dsets(*graphics_renderable);
		renderables.emplace(state.definition->id, std::move(graphics_renderable));
	}

	draw_lists.rebuild(renderables);
}

void GraphicsEngine::prepare_skeleton_buffers(const RenderFrame& frame)
{
	for (const auto& pose : frame.skeletons)
	{
		const SkeletonID id = pose.definition->id;
		if (graphics_skeleton_frame_counts.contains(id))
			continue;
		const uint32_t frame_allocation_count = get_num_swapchain_images();
		const size_t size = sizeof(SDS::Bone) * pose.definition->bones.size();
		uint32_t reserved_frame_count = 0;
		try
		{
			for (; reserved_frame_count < frame_allocation_count; ++reserved_frame_count)
			{
				get_rsrc_mgr().reserve_buffer(
					SkeletonFrameID{id, reserved_frame_count}, size);
			}
		}
		catch (...)
		{
			for (uint32_t frame_index = 0;
				frame_index < reserved_frame_count; ++frame_index)
			{
				get_rsrc_mgr().free_buffer(
					SkeletonFrameID{id, frame_index});
			}
			throw;
		}
		graphics_skeleton_frame_counts.emplace(id, frame_allocation_count);
	}

}

bool GraphicsEngine::prepare_loading_frame(const RenderFramePtr& frame)
{
	if (!loading_frame)
	{
		loading_frame = frame;
		loading_renderable_index = 0;
		configure_environment_lighting(*frame);
		prepare_skeleton_buffers(*frame);
	}
	if (loading_frame != frame)
		throw std::logic_error("GraphicsEngine: startup frame changed during preparation");

	// Each draw prepares at most eight renderables or four milliseconds of
	// cooperative upload work. A single Vulkan upload cannot be preempted.
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(4);
	size_t prepared = 0;
	while (loading_renderable_index < frame->renderables.size())
	{
		const auto& state = frame->renderables[loading_renderable_index++];
		if (renderables.contains(state.definition->id)) continue;
		auto graphics_renderable = std::make_unique<GraphicsRenderable>(*this, state.definition);
		acquire_renderable_resources(*graphics_renderable);
		create_renderable_buffers(*graphics_renderable);
		create_renderable_dsets(*graphics_renderable);
		loading_renderables.emplace(state.definition->id, std::move(graphics_renderable));
		if (++prepared >= 8 || std::chrono::steady_clock::now() >= deadline) break;
	}
	if (loading_renderable_index < frame->renderables.size()) return false;
	renderables.merge(loading_renderables);
	loading_frame.reset();
	return true;
}

void GraphicsEngine::configure_environment_lighting(const RenderFrame& frame)
{
	const RenderableDefinition* cubemap = nullptr;
	for (const auto& state : frame.renderables)
	{
		if (state.definition->pipeline_render_type != ERenderType::CUBEMAP)
			continue;
		if (cubemap)
			throw std::runtime_error(
				"GraphicsEngine: only one cubemap may provide environment lighting");
		cubemap = state.definition.get();
	}

	std::optional<RenderableID> source;
	if (cubemap)
	{
		if (cubemap->material_owners.size() != 6)
			throw std::runtime_error(
				"GraphicsEngine: environment cubemap must contain exactly six faces");
		source = cubemap->id;
	}
	if (environment_lighting_initialized && source == environment_lighting_source)
		return;

	// Global descriptor sets may still be referenced by submitted command
	// buffers. Environment replacement is rare, so make that update explicitly
	// safe and keep the steady-state path free of synchronization.
	if (environment_lighting_initialized
		&& vkDeviceWaitIdle(get_logical_device()) != VK_SUCCESS)
		throw std::runtime_error("GraphicsEngine: failed to wait before replacing environment lighting");

	const EnvironmentLightingTextures* lighting;
	if (cubemap)
	{
		lighting = &get_texture_mgr().fetch_environment_lighting(
			cubemap->id,
			CubeMapMatGroup(cubemap->material_owners),
			cubemap->environment_lighting_asset);
	}
	else
	{
		lighting = &get_texture_mgr().fetch_neutral_environment_lighting();
	}
	get_rsrc_mgr().bind_environment_lighting(*lighting);
	environment_lighting_source = source;
	environment_lighting_initialized = true;
}

namespace
{
void collect_material_ids(const MaterialHandle& material, std::vector<MaterialID>& ids)
{
	ids.push_back(material->get_id());
	if (const auto* composition = dynamic_cast<const CompositedTextureMaterial*>(&material->get()))
		for (const auto& layer : composition->layers)
			collect_material_ids(layer.source, ids);
}
}

std::vector<MaterialID> GraphicsEngine::acquire_material(const MaterialHandle& material)
{
	std::vector<MaterialID> ids;
	collect_material_ids(material, ids);
	for (const MaterialID id : ids)
		material_references.acquire(id);
	return ids;
}

void GraphicsEngine::release_materials(const std::span<const MaterialID> ids)
{
	RetiredGraphicsResources retired;
	for (const MaterialID id : ids)
		release_material(id, retired);
	enqueue_retirement(std::move(retired));
}

void GraphicsEngine::release_material(const MaterialID id, RetiredGraphicsResources& retired)
{
	if (const auto generation = material_references.release(id))
		retired.materials.push_back({ id, *generation });
}

void GraphicsEngine::acquire_renderable_resources(const GraphicsRenderable& renderable)
{
	const auto& definition = renderable.get_definition();
	mesh_references.acquire(definition.mesh_owner->get_id());
	for (const auto& material : definition.material_owners)
		acquire_material(material);
}

void GraphicsEngine::release_renderable_resources(
	const GraphicsRenderable& renderable, RetiredGraphicsResources& retired)
{
	const auto& definition = renderable.get_definition();
	if (const auto generation = mesh_references.release(definition.mesh_owner->get_id()))
		retired.meshes.push_back({ definition.mesh_owner->get_id(), *generation });
	std::vector<MaterialID> ids;
	for (const auto& material : definition.material_owners)
		collect_material_ids(material, ids);
	for (const MaterialID id : ids)
		release_material(id, retired);
}

void GraphicsEngine::enqueue_retirement(RetiredGraphicsResources resources)
{
	if (resources.empty())
		return;
	retirement_queue.enqueue(last_submitted_serial, std::move(resources));
	for (auto& completed : retirement_queue.release_completed(completed_submission_serial))
		release_retired_resources(std::move(completed));
}

void GraphicsEngine::release_retired_resources(RetiredGraphicsResources resources)
{
	// Retired resources may have been uploaded since the last frame submission.
	get_rsrc_mgr().flush_uploads();
	for (auto& renderable : resources.renderables)
	{
		for (uint32_t frame_index = 0;
			frame_index < renderable.frame_allocation_count; ++frame_index)
		{
			get_rsrc_mgr().free_buffer(
				RenderableFrameID{renderable.id, frame_index});
		}
		if (renderable.dset != VK_NULL_HANDLE)
			get_rsrc_mgr().free_dset(renderable.dset);
		get_rsrc_mgr().free_dsets(renderable.frame_dsets);
	}
	for (const auto& skeleton : resources.skeletons)
	{
		for (uint32_t frame_index = 0;
			frame_index < skeleton.frame_allocation_count; ++frame_index)
		{
			get_rsrc_mgr().free_buffer(
				SkeletonFrameID{skeleton.id, frame_index});
		}
	}
	// A resource reacquired after it was retired keeps its GPU data.
	for (const auto& [id, generation] : resources.materials)
	{
		if (!material_references.take_if_unused(id, generation))
			continue;
		get_rsrc_mgr().free_buffer(id);
		get_texture_mgr().free_texture(id);
		get_texture_compositor().free_texture(id);
	}
	for (const auto& [id, generation] : resources.meshes)
		if (mesh_references.take_if_unused(id, generation))
			get_rsrc_mgr().free_buffer(id);
}

void GraphicsEngine::recreate_swap_chain()
{
	const auto state = window.get_presentation_state();
	if (state.framebuffer_width <= 0 || state.framebuffer_height <= 0) return;
	const auto recreation_begin = runtime_now_ns();
	check_vk(vkDeviceWaitIdle(get_logical_device()), "vkDeviceWaitIdle");
	swap_chain.drain();
	if (auto* capture = get_frame_capture_session())
		capture->fail_all("Presentation resources changed before capture submission");
	const auto old_extent = get_extent();
	const auto old_count = get_num_swapchain_images();
	swap_chain.recreate({static_cast<uint32_t>(state.framebuffer_width),
		static_cast<uint32_t>(state.framebuffer_height)});
	// Surface capabilities may already reflect a newer native size than the
	// event snapshot used above. Finalise recording before drawing that extent.
	const auto actual_extent = get_extent();
	if (actual_extent.width != old_extent.width || actual_extent.height != old_extent.height)
	{
		get_recording_session().stop();
		if (video_recorder->is_recording()) video_recorder->stop();
		get_ui_channel().set_recording(false);
	}
	if (old_count != get_num_swapchain_images()) rebuild_per_image_resources();
	LOG_INFO(Utility::get_logger(), "Presentation recreation: {}x{}, {} images, {} ms",
		actual_extent.width, actual_extent.height, get_num_swapchain_images(),
		static_cast<double>(runtime_now_ns() - recreation_begin) / 1e6);
}

void GraphicsEngine::rebuild_per_image_resources()
{
	complete_graphics_submission(last_submitted_serial);
	for (const auto& [id, count] : graphics_skeleton_frame_counts)
		for (uint32_t i = 0; i < count; ++i)
			get_rsrc_mgr().free_buffer(SkeletonFrameID{id, i});
	graphics_skeleton_frame_counts.clear();
	if (accepted_render_frame) prepare_skeleton_buffers(*accepted_render_frame);
	if (loading_frame && loading_frame != accepted_render_frame) prepare_skeleton_buffers(*loading_frame);
	const auto rebuild = [this](auto& collection)
	{
		for (auto& [id, renderable] : collection)
		{
			auto resources = renderable->take_graphics_resources();
			RetiredGraphicsResources retired;
			retired.renderables.push_back(std::move(resources));
			release_retired_resources(std::move(retired));
			for (uint32_t i = 0; i < get_num_swapchain_images(); ++i)
			{
				get_rsrc_mgr().reserve_buffer(RenderableFrameID{id, i}, sizeof(SDS::ObjectData));
				renderable->record_frame_allocation();
			}
			create_renderable_dsets(*renderable);
		}
	};
	rebuild(renderables);
	rebuild(loading_renderables);
}

VkCommandBuffer GraphicsEngine::begin_single_time_commands()
{
	// Keep submission order: these commands may use what pending uploads write.
	get_rsrc_mgr().flush_uploads();
	VkCommandBuffer commandBuffer = get_rsrc_mgr().create_command_buffer();
    VkCommandBufferBeginInfo beginInfo{};
    beginInfo.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO;
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;

 	// start recording the command buffer
    check_vk(vkBeginCommandBuffer(commandBuffer, &beginInfo), "vkBeginCommandBuffer");

    return commandBuffer;
}

void GraphicsEngine::end_single_time_commands(VkCommandBuffer command_buffer)
{
    check_vk(vkEndCommandBuffer(command_buffer), "vkEndCommandBuffer");

    VkCommandBufferSubmitInfo command_buffer_info{
		VK_STRUCTURE_TYPE_COMMAND_BUFFER_SUBMIT_INFO};
	command_buffer_info.commandBuffer = command_buffer;
	VkSubmitInfo2 submit_info{VK_STRUCTURE_TYPE_SUBMIT_INFO_2};
	submit_info.commandBufferInfoCount = 1;
	submit_info.pCommandBufferInfos = &command_buffer_info;

	// note that unlike draw stage, we don't need to wait for anything here except for the queue to become idle
    check_vk(vkQueueSubmit2(graphics_queue, 1, &submit_info, VK_NULL_HANDLE), "vkQueueSubmit2");
    check_vk(vkQueueWaitIdle(graphics_queue), "vkQueueWaitIdle");

    vkFreeCommandBuffers(get_logical_device(), get_command_pool(), 1, &command_buffer);
}

VkExtent2D GraphicsEngine::get_extent()
{
	return active_extent;
}

void GraphicsEngine::create_image(uint32_t width,
											   uint32_t height,
											   VkFormat format,
											   VkImageTiling tiling,
											   VkImageUsageFlags usage,
											   VkMemoryPropertyFlags properties,
											   VkImage &image,
											   VmaAllocation &allocation,
											   VkSampleCountFlagBits sample_count_flag,
											   const uint32_t layer_count,
											   const VkImageCreateFlags flags,
											   const uint32_t mip_levels)
{
	VkImageCreateInfo image_info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
	image_info.imageType = VK_IMAGE_TYPE_2D; // 1D for array of data or gradient, 3D for voxels
	image_info.extent.width = static_cast<uint32_t>(width);
	image_info.extent.height = static_cast<uint32_t>(height);
	image_info.extent.depth = 1;
	image_info.mipLevels = mip_levels;
	image_info.arrayLayers = layer_count; // for cube mapping
	image_info.format = format;
	image_info.tiling = tiling;							  // types include:
														  // LINEAR - texels are laid out in row major order
														  // OPTIMAL - texels are laid out in an implementation defined order
	image_info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED; // UNDEFINED = not usable by GPU and first transition will discard texels
														  // PREINITIALIZED = not usable by GPU and first transition will preserve texels
	image_info.usage = usage;
	image_info.sharingMode = VK_SHARING_MODE_EXCLUSIVE; // will only be used by one queue family
	image_info.samples = sample_count_flag;			// for multisampling
	image_info.flags = flags;

	if (image_info.arrayLayers > 1)
	{
		// for the moment the only reason we would want arrayLayers>1 is when we want a cubemap
		assert(image_info.flags & VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT);
	}

	VmaAllocationCreateInfo allocation_info{};
	allocation_info.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
	allocation_info.requiredFlags = properties;
	if (vmaCreateImage(get_allocator(), &image_info, &allocation_info,
			&image, &allocation, nullptr) != VK_SUCCESS)
	{
		throw std::runtime_error("failed to allocate GPU image");
	}
}

VkImageView GraphicsEngine::create_image_view(
	VkImage& image,
	VkFormat format,
	VkImageAspectFlags aspect_flags,
	VkImageViewType view_type,
	const uint32_t layer_count,
	const uint32_t mip_levels)
{
	VkImageViewCreateInfo create_info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
	create_info.image = image;
	create_info.viewType = view_type; // specifies how the image data should be interpreted
												  // i.e. treat images as 1D, 2D, 3D textures and cube maps
	create_info.format = format;
	create_info.subresourceRange.aspectMask = aspect_flags; // describes image purpose and which part should be accessed
	create_info.subresourceRange.baseMipLevel = 0;
	create_info.subresourceRange.levelCount = mip_levels;
	create_info.subresourceRange.baseArrayLayer = 0;
	create_info.subresourceRange.layerCount = layer_count;

	VkImageView image_view;
	if (vkCreateImageView(get_logical_device(), &create_info, nullptr, &image_view) != VK_SUCCESS)
	{
		throw std::runtime_error("failed to create image views!");
	}

	return image_view;
}

void GraphicsEngine::transition_image_layout(
	VkImage image,
	VkImageLayout old_layout,
	VkImageLayout new_layout,
	VkCommandBuffer command_buffer,
	const uint32_t layer_count,
	const uint32_t mip_levels)
{
	// transition types:
	//  * undefined -> transfer destination: transfer writes that don't need to wait on anything
	//  * transfer destination -> shader reading: shader reads should wait on transfer writes
	//		specifically the shader reads in the fragment shader
	const auto check_transition = [old_layout, new_layout](VkImageLayout x, VkImageLayout y) -> bool
	{
		return old_layout == x && new_layout == y;
	};
	VkPipelineStageFlags2 source_stage, destination_stage;
	VkAccessFlags2 source_access, destination_access;
	if (check_transition(VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL))
	{
		source_access = VK_ACCESS_2_NONE;
		destination_access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		source_stage = VK_PIPELINE_STAGE_2_NONE;
		destination_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
	} else if (check_transition(VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL))
	{
		source_access = VK_ACCESS_2_TRANSFER_WRITE_BIT;
		destination_access = VK_ACCESS_2_SHADER_SAMPLED_READ_BIT;
		source_stage = VK_PIPELINE_STAGE_2_COPY_BIT;
		destination_stage = VK_PIPELINE_STAGE_2_FRAGMENT_SHADER_BIT;
	} else
	{
		throw std::runtime_error("unsupported image layout transition!");
	}

	if (command_buffer == nullptr)
		command_buffer = get_rsrc_mgr().upload_commands();

	command_image_barrier(
		command_buffer, image, VK_IMAGE_ASPECT_COLOR_BIT,
		old_layout, new_layout, source_stage, source_access,
		destination_stage, destination_access, layer_count, mip_levels);
}

App::Window& GraphicsEngine::get_window()
{
	return window;
}

void GraphicsEngine::copy_buffer(VkBuffer src_buffer, VkBuffer dest_buffer, size_t size)
{
	// memory transfer operations are executed using command buffers

	VkCommandBuffer command_buffer = begin_single_time_commands();

	// actual copy command
	VkBufferCopy copy_region{};
	copy_region.size = size;
	vkCmdCopyBuffer(command_buffer, src_buffer, dest_buffer, 1, &copy_region);

	end_single_time_commands(command_buffer);
}

VkFormat GraphicsEngine::find_depth_format()
{
	if (!depth_format)
	{
		const auto find_supported_format = [&](
			std::vector<VkFormat> candidates,
			VkImageTiling tiling,
			VkFormatFeatureFlags features)
		{
			for (VkFormat format : candidates)
			{
				VkFormatProperties props;
				vkGetPhysicalDeviceFormatProperties(get_physical_device(), format, &props);
				if (tiling == VK_IMAGE_TILING_LINEAR && (props.linearTilingFeatures & features) == features)
				{
					return format;
				}

				if (tiling == VK_IMAGE_TILING_OPTIMAL && (props.optimalTilingFeatures & features) == features)
				{
					return format;
				}
			}

			throw std::runtime_error("failed to find supported format!");
		};

		depth_format = find_supported_format(
			// As opposed to something like VK_FORMAT_D32_SFLOAT
			// we want the S8_UINT bit for stencil buffer
			{VK_FORMAT_D32_SFLOAT_S8_UINT, VK_FORMAT_D24_UNORM_S8_UINT},
			VK_IMAGE_TILING_OPTIMAL,
			VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT);
	}

	return depth_format.value();
}


void GraphicsEngine::create_renderable_buffers(GraphicsRenderable &graphics_renderable)
{
	// vertex buffer doesn't change per frame so unlike uniform buffer it doesn't need to be
	// per frame resource and therefore we only need 1 copy
	auto &rsrc_mgr = get_rsrc_mgr();
	const auto &renderable = graphics_renderable.get_definition();
	// reserve and write to mesh buffer (actually vertex and index buffers)
	const auto &mesh = renderable.get_mesh();
	rsrc_mgr.write_to_buffer(mesh.get_id(), mesh);

	// reserve and write to materials buffer
	switch (renderable.pipeline_render_type)
	{
	case ERenderType::COLOR:
	case ERenderType::STANDARD:
	case ERenderType::SKINNED:
	case ERenderType::SKINNED_COLOR: {
		const PbrMatGroup materials(renderable.material_owners);
		rsrc_mgr.write_to_buffer(
			renderable.material_owners.front()->get_id(), materials.pbr().data);
		break;
	}
	default:
		break;
	}

	// these buffers are dynamic (changing between frames) and therefore requires duplicate buffers per swapchain image
	const uint32_t frame_allocation_count = get_num_swapchain_images();
	for (uint32_t frame_idx = 0; frame_idx < frame_allocation_count; ++frame_idx)
	{
		rsrc_mgr.reserve_buffer(
			RenderableFrameID{graphics_renderable.get_id(), frame_idx},
			sizeof(SDS::ObjectData));
		graphics_renderable.record_frame_allocation();
	}

	// Ray-tracing buffer mapping is unsupported:
	// SDS::BufferMapEntry buffer_map;
	// buffer_map.vertex_offset =
	//     rsrc_mgr.get_vertex_buffer_offset(renderable.get_mesh_id());
	// buffer_map.index_offset =
	//     rsrc_mgr.get_index_buffer_offset(renderable.get_mesh_id());
}

void GraphicsEngine::create_renderable_dsets(GraphicsRenderable &graphics_renderable)
{
	const std::vector<VkDescriptorSetLayout> frame_layouts(
		graphics_renderable.get_frame_allocation_count(),
		get_rsrc_mgr().get_per_renderable_frame_dset_layout());
	graphics_renderable.set_frame_dsets(get_rsrc_mgr().reserve_dsets(frame_layouts));
	const auto skeleton_id = graphics_renderable.get_skeleton_id();
	for (uint32_t frame_idx = 0;
		frame_idx < graphics_renderable.get_frame_allocation_count(); ++frame_idx)
	{
		const VkDescriptorSet new_descriptor_set =
			graphics_renderable.get_frame_dset(frame_idx);
		std::vector<VkWriteDescriptorSet> descriptor_writes;

		VkDescriptorBufferInfo buffer_info{};
		const GraphicsBuffer::Slot buffer_slot =
			get_rsrc_mgr().get_buffer_slot(
				RenderableFrameID{graphics_renderable.get_id(), frame_idx});
		buffer_info.buffer = get_rsrc_mgr().get_uniform_buffer();
		buffer_info.offset = buffer_slot.offset;
		buffer_info.range = buffer_slot.size;
		VkWriteDescriptorSet uniform_buffer_dset_write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		uniform_buffer_dset_write.dstSet = new_descriptor_set;
		uniform_buffer_dset_write.dstBinding = SDS::RASTERIZATION_OBJECT_DATA_BINDING;
		uniform_buffer_dset_write.dstArrayElement = 0; // offset
		uniform_buffer_dset_write.descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
		uniform_buffer_dset_write.descriptorCount = 1;
		uniform_buffer_dset_write.pBufferInfo = &buffer_info;
		descriptor_writes.push_back(uniform_buffer_dset_write);

		if (skeleton_id)
		{
			const GraphicsBuffer::Slot bone_slot =
				get_rsrc_mgr().get_buffer_slot(SkeletonFrameID{*skeleton_id, frame_idx});
			VkDescriptorBufferInfo bone_buffer_info{};
			bone_buffer_info.buffer = get_rsrc_mgr().get_bone_buffer();
			bone_buffer_info.offset = bone_slot.offset;
			bone_buffer_info.range = bone_slot.size;
			VkWriteDescriptorSet bone_buffer_dset_write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			bone_buffer_dset_write.dstSet = new_descriptor_set;
			bone_buffer_dset_write.dstBinding = SDS::RASTERIZATION_BONE_DATA_BINDING;
			bone_buffer_dset_write.dstArrayElement = 0;
			bone_buffer_dset_write.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
			bone_buffer_dset_write.descriptorCount = 1;
			bone_buffer_dset_write.pBufferInfo = &bone_buffer_info;
			descriptor_writes.push_back(bone_buffer_dset_write);
		}

		vkUpdateDescriptorSets(get_logical_device(), descriptor_writes.size(), descriptor_writes.data(), 0, nullptr);
	}

	// TODO: we need to cache the dsets for each material/texture
	const RenderableDefinition &renderable = graphics_renderable.get_definition();
	// TODO: we need to split the renderable dset layout to a material only one and a texture only one
	// however this is a lot of work and will involve creating a new pipeline
	VkDescriptorSet new_descriptor_set = get_rsrc_mgr().reserve_dset(get_rsrc_mgr().get_renderable_dset_layout());
	graphics_renderable.set_dset(new_descriptor_set);
	std::vector<VkWriteDescriptorSet> descriptor_writes;

	// TODO: after resolving above todo, need to move this within the below switch statement
	const GraphicsBuffer::Slot mat_slot = [&]() {
		if (renderable.pipeline_render_type != ERenderType::COLOR
			&& renderable.pipeline_render_type != ERenderType::STANDARD
			&& renderable.pipeline_render_type != ERenderType::SKINNED
			&& renderable.pipeline_render_type != ERenderType::SKINNED_COLOR)
		{
			// TODO: this needs to be properly fixed
			GraphicsBuffer::Slot slot;
			slot.offset = 0;
			slot.size = 4; // this is just a dummy value
			return slot;
		}

		const PbrMatGroup materials(renderable.material_owners);
		return get_rsrc_mgr().get_buffer_slot(renderable.material_owners.front()->get_id());
	}();
	VkDescriptorBufferInfo material_buffer_info{};
	material_buffer_info.buffer = get_rsrc_mgr().get_materials_buffer();
	material_buffer_info.offset = mat_slot.offset;
	material_buffer_info.range = mat_slot.size;
	VkWriteDescriptorSet material_buffer_dset{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
	material_buffer_dset.dstSet = new_descriptor_set;
	material_buffer_dset.dstBinding = SDS::RASTERIZATION_MATERIAL_DATA_BINDING;
	material_buffer_dset.dstArrayElement = 0;
	material_buffer_dset.descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
	material_buffer_dset.descriptorCount = 1;
	material_buffer_dset.pBufferInfo = &material_buffer_info;
	descriptor_writes.push_back(material_buffer_dset);

	switch (renderable.pipeline_render_type)
	{
	case ERenderType::COLOR:
	case ERenderType::STANDARD:
	case ERenderType::SKINNED:
	case ERenderType::SKINNED_COLOR: {
		const PbrMatGroup materials(renderable.material_owners);
		const auto image_info = [this, &materials](
			const std::optional<PbrMaterial::TextureBinding>& binding,
			const ETextureSemantic semantic)
		{
			VkDescriptorImageInfo info{};
			info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
			if (!binding)
			{
				const auto& texture = get_texture_mgr().fetch_neutral_texture(semantic);
				info.sampler = get_texture_mgr().fetch_sampler(PbrMaterial::TextureSampler::repeat());
				info.imageView = texture.get_texture_image_view();
				return info;
			}

			const auto& owner = materials.texture_owner(*binding);
			if (dynamic_cast<const CompositedTextureMaterial*>(&owner->get()))
			{
				const auto sample = get_texture_compositor().resolve(owner, binding->sampler);
				info.sampler = sample.sampler;
				info.imageView = sample.image_view;
				return info;
			}

			const auto& texture = get_texture_mgr().fetch_texture(owner);
			info.sampler = get_texture_mgr().fetch_sampler(binding->sampler);
			info.imageView = texture.get_texture_image_view();
			return info;
		};
		const std::array image_infos{
			image_info(materials.pbr().textures.base_color, ETextureSemantic::COLOR),
			image_info(materials.pbr().textures.normal, ETextureSemantic::NORMAL),
			image_info(materials.pbr().textures.metallic_roughness,
				ETextureSemantic::LINEAR),
			image_info(materials.pbr().textures.emissive, ETextureSemantic::COLOR),
			image_info(materials.pbr().textures.occlusion, ETextureSemantic::LINEAR),
		};
		const std::array<uint32_t, 5> bindings{
			SDS::RASTERIZATION_ALBEDO_TEXTURE_DATA_BINDING,
			SDS::RASTERIZATION_NORMAL_TEXTURE_DATA_BINDING,
			SDS::RASTERIZATION_METALLIC_ROUGHNESS_TEXTURE_DATA_BINDING,
			SDS::RASTERIZATION_EMISSIVE_TEXTURE_DATA_BINDING,
			SDS::RASTERIZATION_OCCLUSION_TEXTURE_DATA_BINDING,
		};
		for (size_t index = 0; index < image_infos.size(); ++index)
		{
			VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
			write.dstSet = new_descriptor_set;
			write.dstBinding = bindings[index];
			write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
			write.descriptorCount = 1;
			write.pImageInfo = &image_infos[index];
			descriptor_writes.push_back(write);
		}
		vkUpdateDescriptorSets(get_logical_device(), static_cast<uint32_t>(descriptor_writes.size()),
			descriptor_writes.data(), 0, nullptr);
		break;
	}
	case ERenderType::CUBEMAP: {
		VkDescriptorImageInfo image_info{};
		image_info.imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
		// some useful links when we get up to this part
		// https://gamedev.stackexchange.com/questions/146982/compressed-vs-uncompressed-textures-differences
		// https://stackoverflow.com/questions/27345340/how-do-i-render-multiple-textures-in-modern-opengl
		// for texture seams and more indepth texture atlas
		// https://www.pluralsight.com/blog/film-games/understanding-uvs-love-them-or-hate-them-theyre-essential-to-know
		// descriptor set layout frequency
		// https://stackoverflow.com/questions/50986091/what-is-the-best-way-of-dealing-with-textures-for-a-same-shader-in-vulkan
		const CubeMapMatGroup cube_map_mat_group(renderable.material_owners);
		const GraphicsEngineTexture &texture = get_texture_mgr().fetch_cubemap_texture(cube_map_mat_group);
		image_info.imageView = texture.get_texture_image_view();
		image_info.sampler = get_texture_mgr().fetch_sampler(PbrMaterial::TextureSampler::repeat());

		VkWriteDescriptorSet combined_image_sampler_descriptor_set{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
		combined_image_sampler_descriptor_set.dstSet = new_descriptor_set;
		combined_image_sampler_descriptor_set.dstBinding = SDS::RASTERIZATION_ALBEDO_TEXTURE_DATA_BINDING;
		combined_image_sampler_descriptor_set.dstArrayElement = 0; // offset
		combined_image_sampler_descriptor_set.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
		combined_image_sampler_descriptor_set.descriptorCount = 1;
		combined_image_sampler_descriptor_set.pImageInfo = &image_info;
		descriptor_writes.push_back(combined_image_sampler_descriptor_set);

		vkUpdateDescriptorSets(get_logical_device(), static_cast<uint32_t>(descriptor_writes.size()),
		                       descriptor_writes.data(), 0, nullptr);
		break;
	}
	default:
		vkUpdateDescriptorSets(get_logical_device(), static_cast<uint32_t>(descriptor_writes.size()),
		                       descriptor_writes.data(), 0, nullptr);
	}

}
