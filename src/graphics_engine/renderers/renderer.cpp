#include "renderer.hpp"
#include "graphics_engine/graphics_engine.hpp"
#include "graphics_engine/render_draw_list.hpp"
#include "renderable/mesh.hpp"


Renderer::Renderer(GraphicsEngine& engine) :
	GraphicsEngineBaseModule(engine)
{
}

Renderer::~Renderer() = default;

VkExtent2D Renderer::get_extent()
{
	return get_graphics_engine().get_extent();
}

void Renderer::reset_draw_state()
{
	bound_pipeline = VK_NULL_HANDLE;
	bound_index_buffer = VK_NULL_HANDLE;
	bound_mesh.reset();
}

void Renderer::draw_renderable(VkCommandBuffer command_buffer,
							   const GraphicsDrawItem& item,
							   const uint32_t frame_index,
							   const EPipelineModifier pipeline_modifier,
							   const std::optional<EShadingMode> shading_override,
							   const uint32_t light_index)
{
	const RenderableDefinition& renderable = *item.renderable;
	const RenderableMaterialState& material = item.material;
	const ERenderType render_type = renderable.pipeline_render_type;
	const bool shading_affects_pipeline = pipeline_modifier == EPipelineModifier::NONE
		|| pipeline_modifier == EPipelineModifier::POST_STENCIL;
	const auto shading_mode = shading_affects_pipeline
		? shading_override.value_or(renderable.shading_mode) : EShadingMode::LIT;
	const auto* pipeline = get_graphics_engine().get_pipeline_mgr().fetch_pipeline({
		.primary_pipeline_type = render_type,
		.pipeline_modifier = pipeline_modifier,
		.alpha_mode = material.alpha_mode,
		.shading_mode = shading_mode,
		.double_sided = material.double_sided,
	});
	if (!pipeline)
	{
		return;
	}

	if (bound_pipeline != pipeline->graphics_pipeline)
	{
		vkCmdBindPipeline(
			command_buffer,
			VK_PIPELINE_BIND_POINT_GRAPHICS,
			pipeline->graphics_pipeline);
		bound_pipeline = pipeline->graphics_pipeline;
	}

	// binds uniform buffer dset
	const VkDescriptorSet object_dset = item.graphics_renderable->get_frame_dset(frame_index);
	vkCmdBindDescriptorSets(command_buffer,
							VK_PIPELINE_BIND_POINT_GRAPHICS,
							pipeline->pipeline_layout,
							SDS::RASTERIZATION_PER_RENDERABLE_FRAME_SET_OFFSET,	// see SDS for more info
							1,
							&object_dset,
							0,
							nullptr);

	// Meshes share one index buffer, addressed through firstIndex. Vertex layouts of
	// different strides share the vertex buffer, so each mesh binds its own offset.
	const Mesh& mesh = renderable.get_mesh();
	const VkBuffer index_buffer = get_rsrc_mgr().get_index_buffer();
	if (bound_index_buffer != index_buffer)
	{
		vkCmdBindIndexBuffer(command_buffer, index_buffer, 0, VK_INDEX_TYPE_UINT32);
		bound_index_buffer = index_buffer;
	}
	if (bound_mesh != mesh.get_id())
	{
		const VkDeviceSize buffer_offset =
			get_rsrc_mgr().get_vertex_buffer_offset(mesh.get_id());
		const VkBuffer buffer = get_rsrc_mgr().get_vertex_buffer();
		vkCmdBindVertexBuffers(command_buffer, 0, 1, &buffer, &buffer_offset);
		bound_mesh = mesh.get_id();
	}

	// binds renderable specific dsets, i.e. material group
	const VkDescriptorSet renderable_dset = item.graphics_renderable->get_dset();
	vkCmdBindDescriptorSets(command_buffer, 
							VK_PIPELINE_BIND_POINT_GRAPHICS, 					// unlike vertex buffer, descriptor sets are not unique to the graphics pipeline, compute pipeline is also possible
							pipeline->pipeline_layout, 
							SDS::RASTERIZATION_HIGH_FREQ_PER_SHAPE_SET_OFFSET,  // see SDS for more info
							1,
							&renderable_dset,
							0,
							nullptr);

	if (render_type == ERenderType::COLOR
		|| render_type == ERenderType::STANDARD
		|| render_type == ERenderType::SKINNED
		|| render_type == ERenderType::SKINNED_COLOR)
	{
		const SDS::RasterizationPushConstant push_data{
			.material = {
				.alpha_cutoff = material.alpha_cutoff,
				.opacity = renderable.opacity,
				.premultiplied_base_color = material.premultiplied_base_color,
				.alpha_mode = static_cast<int>(material.alpha_mode),
				.double_sided = material.double_sided,
			},
			.light_index = light_index,
		};
		vkCmdPushConstants(command_buffer, pipeline->pipeline_layout,
			VK_SHADER_STAGE_FRAGMENT_BIT | VK_SHADER_STAGE_GEOMETRY_BIT,
			0, sizeof(push_data), &push_data);
	}

	const auto first_index = static_cast<uint32_t>(
		get_rsrc_mgr().get_index_buffer_offset(mesh.get_id()) / sizeof(uint32_t));
	vkCmdDrawIndexed(command_buffer,
					 mesh.get_num_vertex_indices(),
					 1,		// instance count
					 first_index,
					 0,		// vertex offset: the bound vertex buffer offset already points at the mesh
					 0);	// first instance, used as offset for instance rendering, defines the lower value of gl_InstanceIndex
}
