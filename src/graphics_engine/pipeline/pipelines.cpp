#include "pipelines.hpp"
#include "graphics_engine/graphics_engine.hpp"


std::vector<VkVertexInputBindingDescription> TexturePipeline::get_binding_descriptions() const
{
	VkVertexInputBindingDescription binding_description{};
	binding_description.binding = 0;
	binding_description.stride = sizeof(SDS::TexVertex);
	binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	return { binding_description };
}

std::vector<VkVertexInputAttributeDescription> TexturePipeline::get_attribute_descriptions() const
{
	VkVertexInputAttributeDescription position_attr, texCoord_attr, normal_attr, tangent_attr;
	position_attr.binding = 0;
	position_attr.location = 0; // specify in shader
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = offsetof(SDS::TexVertex, pos);

	texCoord_attr.binding = 0;
	texCoord_attr.location = 2; // specify in shader
	texCoord_attr.format = VK_FORMAT_R32G32_SFLOAT;
	texCoord_attr.offset = offsetof(SDS::TexVertex, texCoord);

	normal_attr.binding = 0;
	normal_attr.location = 3;
	normal_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	normal_attr.offset = offsetof(SDS::TexVertex, normal);

	tangent_attr.binding = 0;
	tangent_attr.location = 4;
	tangent_attr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
	tangent_attr.offset = offsetof(SDS::TexVertex, tangent);

	return {position_attr, texCoord_attr, normal_attr, tangent_attr};
}

std::vector<VkVertexInputAttributeDescription> UnlitTexturePipeline::get_attribute_descriptions() const
{
	const auto attributes = TexturePipeline::get_attribute_descriptions();
	return { attributes[0], attributes[1] };
}

std::vector<VkVertexInputAttributeDescription> UnlitColorPipeline::get_attribute_descriptions() const
{
	const auto attributes = ColorPipeline::get_attribute_descriptions();
	return { attributes[0] };
}

std::vector<VkVertexInputBindingDescription> CubemapPipeline::get_binding_descriptions() const
{
	VkVertexInputBindingDescription binding_description{};
	binding_description.binding = 0;
	binding_description.stride = sizeof(SDS::ColorVertex);
	binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	return { binding_description };
}

std::vector<VkVertexInputAttributeDescription> CubemapPipeline::get_attribute_descriptions() const
{
	VkVertexInputAttributeDescription position_attr;
	position_attr.binding = 0;
	position_attr.location = 0; // specify in shader
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = offsetof(SDS::TexVertex, pos);

	return {position_attr};
}

VkPipelineDepthStencilStateCreateInfo CubemapPipeline::get_depth_stencil_create_info() const
{
	return GraphicsEnginePipeline::get_depth_stencil_create_info();
}

template<Stencileable PrimaryPipelineType>
VkPipelineDepthStencilStateCreateInfo StencilPipeline<PrimaryPipelineType>::get_depth_stencil_create_info() const
{
	VkPipelineDepthStencilStateCreateInfo info = GraphicsEnginePipeline::get_depth_stencil_create_info();
	info.stencilTestEnable = VK_TRUE;
	info.depthWriteEnable = VK_FALSE;
	info.front.compareMask = 0xff;
	info.front.writeMask = 0;
	info.front.reference = 1;
	info.front.compareOp = VK_COMPARE_OP_NOT_EQUAL;
	info.front.passOp = VK_STENCIL_OP_KEEP;
	info.front.failOp = VK_STENCIL_OP_KEEP;
	info.front.depthFailOp = VK_STENCIL_OP_KEEP;
	info.back = info.front;

	return info;
}

template<Stencileable PrimaryPipelineType>
std::string_view StencilPipeline<PrimaryPipelineType>::get_shader_name() const
{
	if (alpha_mode == EAlphaMode::MASK)
	{
		if constexpr (std::is_same_v<PrimaryPipelineType, TexturePipeline>)
			return "stencil_mask";
		if constexpr (std::is_same_v<PrimaryPipelineType, ColorPipeline>)
			return "stencil_color_mask";
	}
	return "stencil";
}

template<Stencileable PrimaryPipelineType>
std::vector<VkVertexInputBindingDescription> StencilPipeline<PrimaryPipelineType>::get_binding_descriptions() const
{
	VkVertexInputBindingDescription binding_description{};
	binding_description.binding = 0;
	binding_description.stride = PrimaryPipelineType::get_vertex_stride();
	binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	return { binding_description };
}

template<Stencileable PrimaryPipelineType>
std::vector<VkVertexInputAttributeDescription> 
StencilPipeline<PrimaryPipelineType>::get_attribute_descriptions() const
{
	VkVertexInputAttributeDescription position_attr{};
	position_attr.binding = 0;
	position_attr.location = 0; // specify in shader
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = PrimaryPipelineType::get_vertex_pos_offset();

	VkVertexInputAttributeDescription normal_attr{};
	normal_attr.binding = 0;
	normal_attr.location = 1;
	normal_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	normal_attr.offset = PrimaryPipelineType::get_vertex_normal_offset();

	std::vector attributes{position_attr, normal_attr};
	if constexpr (std::is_same_v<PrimaryPipelineType, TexturePipeline>)
	{
		if (alpha_mode == EAlphaMode::MASK)
		{
			VkVertexInputAttributeDescription tex_coord_attr{};
			tex_coord_attr.binding = 0;
			tex_coord_attr.location = 2;
			tex_coord_attr.format = VK_FORMAT_R32G32_SFLOAT;
			tex_coord_attr.offset = offsetof(SDS::TexVertex, texCoord);
			attributes.push_back(tex_coord_attr);
		}
	}
	return attributes;
}

std::string_view StencilPipeline<SkinnedPipeline>::get_shader_name() const
{
	return alpha_mode == EAlphaMode::MASK ? "stencil_skinned_mask" : "stencil_skinned";
}

VkPipelineDepthStencilStateCreateInfo StencilPipeline<SkinnedPipeline>::get_depth_stencil_create_info() const
{
	VkPipelineDepthStencilStateCreateInfo info = GraphicsEnginePipeline::get_depth_stencil_create_info();
	info.stencilTestEnable = VK_TRUE;
	info.depthWriteEnable = VK_FALSE;
	info.front.compareMask = 0xff;
	info.front.writeMask = 0;
	info.front.reference = 1;
	info.front.compareOp = VK_COMPARE_OP_NOT_EQUAL;
	info.front.passOp = VK_STENCIL_OP_KEEP;
	info.front.failOp = VK_STENCIL_OP_KEEP;
	info.front.depthFailOp = VK_STENCIL_OP_KEEP;
	info.back = info.front;

	return info;
}

std::vector<VkVertexInputBindingDescription> StencilPipeline<SkinnedPipeline>::get_binding_descriptions() const
{
	return SkinnedPipeline::get_binding_descriptions_();
}

std::vector<VkVertexInputAttributeDescription> StencilPipeline<SkinnedPipeline>::get_attribute_descriptions() const
{
	const auto attributes = SkinnedPipeline::get_attribute_descriptions_();
	if (alpha_mode == EAlphaMode::MASK)
		return { attributes[0], attributes[1], attributes[2], attributes[3], attributes[4] };
	return { attributes[0], attributes[2], attributes[3], attributes[4] };
}

std::string_view StencilPipeline<SkinnedColorPipeline>::get_shader_name() const
{
	return alpha_mode == EAlphaMode::MASK
		? "stencil_skinned_color_mask" : "stencil_skinned";
}

VkPipelineDepthStencilStateCreateInfo
StencilPipeline<SkinnedColorPipeline>::get_depth_stencil_create_info() const
{
	VkPipelineDepthStencilStateCreateInfo info = GraphicsEnginePipeline::get_depth_stencil_create_info();
	info.stencilTestEnable = VK_TRUE;
	info.depthWriteEnable = VK_FALSE;
	info.front.compareMask = 0xff;
	info.front.writeMask = 0;
	info.front.reference = 1;
	info.front.compareOp = VK_COMPARE_OP_NOT_EQUAL;
	info.front.passOp = VK_STENCIL_OP_KEEP;
	info.front.failOp = VK_STENCIL_OP_KEEP;
	info.front.depthFailOp = VK_STENCIL_OP_KEEP;
	info.back = info.front;
	return info;
}

std::vector<VkVertexInputBindingDescription>
StencilPipeline<SkinnedColorPipeline>::get_binding_descriptions() const
{
	return SkinnedPipeline::get_binding_descriptions_();
}

std::vector<VkVertexInputAttributeDescription>
StencilPipeline<SkinnedColorPipeline>::get_attribute_descriptions() const
{
	const auto attributes = SkinnedPipeline::get_attribute_descriptions_();
	return { attributes[0], attributes[2], attributes[3], attributes[4] };
}

template<Stencileable PrimaryPipelineType>
VkPipelineDepthStencilStateCreateInfo
PostStencilPipeline<PrimaryPipelineType>::get_depth_stencil_create_info() const
{
	VkPipelineDepthStencilStateCreateInfo info = GraphicsEnginePipeline::get_depth_stencil_create_info();
	info.stencilTestEnable = VK_TRUE;
	info.front.compareMask = 0xff;
	info.front.writeMask = 0xff;
	info.front.reference = 1;
	info.front.compareOp = VK_COMPARE_OP_ALWAYS;
	info.front.passOp = VK_STENCIL_OP_REPLACE;
	info.back = info.front;

	return info;
}

template<Wireframeable PrimaryPipelineType>
std::vector<VkVertexInputBindingDescription> WireframePipeline<PrimaryPipelineType>::get_binding_descriptions() const
{
	VkVertexInputBindingDescription binding_description{};
	binding_description.binding = 0;
	binding_description.stride = PrimaryPipelineType::get_vertex_stride();
	binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	return { binding_description };
}

template<Wireframeable PrimaryPipelineType>
std::vector<VkVertexInputAttributeDescription>
WireframePipeline<PrimaryPipelineType>::get_attribute_descriptions() const
{
	VkVertexInputAttributeDescription position_attr;
	position_attr.binding = 0;
	position_attr.location = 0; // specify in shader
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = PrimaryPipelineType::get_vertex_pos_offset();

	return {position_attr};
}

std::vector<VkVertexInputBindingDescription> WireframePipeline<SkinnedPipeline>::get_binding_descriptions() const
{
	return SkinnedPipeline::get_binding_descriptions_();
}

std::vector<VkVertexInputAttributeDescription> WireframePipeline<SkinnedPipeline>::get_attribute_descriptions() const
{
	return SkinnedPipeline::get_skinning_attribute_descriptions_();
}

// For ray tracing:
// void RaytracingPipeline::initialise()
// {
// 	const auto shader_path = ResourcePaths::get_shader(get_shader_name()).string();
// 	VkShaderModule raygen_shader = create_shader_module(shader_path + "/raygen_shader.spv");
// 	VkShaderModule rayhit_shader = create_shader_module(shader_path + "/rayhit_shader.spv");
// 	VkShaderModule raymiss_shader = create_shader_module(shader_path + "/raymiss_shader.spv");
//
// 	VkPipelineShaderStageCreateInfo raygen_info{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
// 	raygen_info.stage = VK_SHADER_STAGE_RAYGEN_BIT_KHR;
// 	raygen_info.module = raygen_shader;
// 	raygen_info.pName = "main";
//
// 	VkPipelineShaderStageCreateInfo raymiss_info{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
// 	raymiss_info.stage = VK_SHADER_STAGE_MISS_BIT_KHR;
// 	raymiss_info.module = raymiss_shader;
// 	raymiss_info.pName = "main";
//
// 	VkPipelineShaderStageCreateInfo rayhit_info{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
// 	rayhit_info.stage = VK_SHADER_STAGE_CLOSEST_HIT_BIT_KHR;
// 	rayhit_info.module = rayhit_shader;
// 	rayhit_info.pName = "main";
//
// 	std::vector<VkPipelineShaderStageCreateInfo> shader_stages = {
// 		raygen_info, raymiss_info, rayhit_info
// 	};
//
// 	VkRayTracingShaderGroupCreateInfoKHR rt_shader_group_info{
// 		VK_STRUCTURE_TYPE_RAY_TRACING_SHADER_GROUP_CREATE_INFO_KHR};
// 	rt_shader_group_info.generalShader = VK_SHADER_UNUSED_KHR;
// 	rt_shader_group_info.closestHitShader = VK_SHADER_UNUSED_KHR;
// 	rt_shader_group_info.anyHitShader = VK_SHADER_UNUSED_KHR;
// 	rt_shader_group_info.intersectionShader = VK_SHADER_UNUSED_KHR;
//
// 	rt_shader_group_info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
// 	rt_shader_group_info.generalShader = 0;
// 	shader_groups.push_back(rt_shader_group_info);
// 	rt_shader_group_info.generalShader = VK_SHADER_UNUSED_KHR;
//
// 	rt_shader_group_info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_GENERAL_KHR;
// 	rt_shader_group_info.generalShader = 1;
// 	shader_groups.push_back(rt_shader_group_info);
// 	rt_shader_group_info.generalShader = VK_SHADER_UNUSED_KHR;
//
// 	rt_shader_group_info.type = VK_RAY_TRACING_SHADER_GROUP_TYPE_TRIANGLES_HIT_GROUP_KHR;
// 	rt_shader_group_info.closestHitShader = 2;
// 	shader_groups.push_back(rt_shader_group_info);
//
// 	VkPipelineLayoutCreateInfo pipeline_layout_create_info{
// 		VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
// 	const auto descriptor_set_layouts =
// 		get_rsrc_mgr().get_raytracing_descriptor_set_layouts();
// 	pipeline_layout_create_info.setLayoutCount = descriptor_set_layouts.size();
// 	pipeline_layout_create_info.pSetLayouts = descriptor_set_layouts.data();
//
// 	if (vkCreatePipelineLayout(
// 			get_logical_device(), &pipeline_layout_create_info, nullptr,
// 			&pipeline_layout) != VK_SUCCESS)
// 	{
// 		throw std::runtime_error("failed to create raytracing pipeline layout!");
// 	}
//
// 	VkRayTracingPipelineCreateInfoKHR raytracing_pipeline_create_info{
// 		VK_STRUCTURE_TYPE_RAY_TRACING_PIPELINE_CREATE_INFO_KHR};
// 	raytracing_pipeline_create_info.stageCount = shader_stages.size();
// 	raytracing_pipeline_create_info.pStages = shader_stages.data();
// 	raytracing_pipeline_create_info.groupCount = shader_groups.size();
// 	raytracing_pipeline_create_info.pGroups = shader_groups.data();
// 	raytracing_pipeline_create_info.maxPipelineRayRecursionDepth = 1;
// 	raytracing_pipeline_create_info.layout = pipeline_layout;
//
// 	if (LOAD_VK_FUNCTION(vkCreateRayTracingPipelinesKHR)(
// 			get_logical_device(),
// 			VK_NULL_HANDLE,
// 			VK_NULL_HANDLE,
// 			1,
// 			&raytracing_pipeline_create_info,
// 			nullptr,
// 			&graphics_pipeline) != VK_SUCCESS)
// 	{
// 		throw std::runtime_error("failed to create raytracing pipeline!");
// 	}
//
// 	vkDestroyShaderModule(get_logical_device(), raygen_shader, nullptr);
// 	vkDestroyShaderModule(get_logical_device(), rayhit_shader, nullptr);
// 	vkDestroyShaderModule(get_logical_device(), raymiss_shader, nullptr);
// }

std::vector<VkVertexInputBindingDescription> SkinnedPipeline::get_binding_descriptions_()
{
	VkVertexInputBindingDescription binding_description{};
	binding_description.binding = 0;
	binding_description.stride = sizeof(SDS::SkinnedVertex);
	binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	return { binding_description };
}

std::vector<VkVertexInputAttributeDescription> SkinnedPipeline::get_attribute_descriptions_()
{
	VkVertexInputAttributeDescription position_attr{};
	position_attr.binding = 0;
	position_attr.location = 0;
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = offsetof(SDS::SkinnedVertex, pos);

	VkVertexInputAttributeDescription normal_attr{};
	normal_attr.binding = 0;
	normal_attr.location = 1;
	normal_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	normal_attr.offset = offsetof(SDS::SkinnedVertex, normal);

	VkVertexInputAttributeDescription texCoord_attr{};
	texCoord_attr.binding = 0;
	texCoord_attr.location = 2;
	texCoord_attr.format = VK_FORMAT_R32G32_SFLOAT;
	texCoord_attr.offset = offsetof(SDS::SkinnedVertex, texCoord);

	VkVertexInputAttributeDescription bone_ids_attr{};
	bone_ids_attr.binding = 0;
	bone_ids_attr.location = 3;
	bone_ids_attr.format = VK_FORMAT_R32G32B32A32_SFLOAT; // using float as it's more convenient, we can simply refer to it as a vec4 in glsl
	bone_ids_attr.offset = offsetof(SDS::SkinnedVertex, bone_ids);

	VkVertexInputAttributeDescription bone_weights_attr{};
	bone_weights_attr.binding = 0;
	bone_weights_attr.location = 4;
	bone_weights_attr.format = VK_FORMAT_R32G32B32A32_SFLOAT; // using float as it's more convenient, we can simply refer to it as a vec4 in glsl
	bone_weights_attr.offset = offsetof(SDS::SkinnedVertex, bone_weights);

	VkVertexInputAttributeDescription tangent_attr{};
	tangent_attr.binding = 0;
	tangent_attr.location = 5;
	tangent_attr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
	tangent_attr.offset = offsetof(SDS::SkinnedVertex, tangent);

	return {position_attr, texCoord_attr, normal_attr, bone_ids_attr, bone_weights_attr, tangent_attr};
}

std::vector<VkVertexInputAttributeDescription> SkinnedPipeline::get_skinning_attribute_descriptions_()
{
	const auto attributes = get_attribute_descriptions_();
	return { attributes[0], attributes[3], attributes[4] };
}

std::vector<VkVertexInputAttributeDescription> UnlitSkinnedPipeline::get_attribute_descriptions() const
{
	const auto attributes = SkinnedPipeline::get_attribute_descriptions_();
	return { attributes[0], attributes[1], attributes[3], attributes[4] };
}

std::vector<VkVertexInputAttributeDescription> UnlitSkinnedColorPipeline::get_attribute_descriptions() const
{
	return SkinnedPipeline::get_skinning_attribute_descriptions_();
}

std::vector<VkVertexInputAttributeDescription> SkinnedColorPipeline::get_attribute_descriptions() const
{
	const auto attributes = SkinnedPipeline::get_attribute_descriptions_();
	return { attributes[0], attributes[2], attributes[3], attributes[4] };
}

std::vector<VkVertexInputBindingDescription> SkinnedPipeline::get_binding_descriptions() const
{
	return get_binding_descriptions_();
}

std::vector<VkVertexInputAttributeDescription> SkinnedPipeline::get_attribute_descriptions() const
{	
	return get_attribute_descriptions_();
}

RenderingFormats ShadowMapBasePipeline::get_rendering_formats()
{
	return { .depth = VK_FORMAT_D32_SFLOAT };
}

std::string_view ShadowMapBasePipeline::get_shader_name() const
{
	return "shadow_map";
}

template<ShadowMappable PrimaryPipelineType>
std::string_view ShadowMapPipeline<PrimaryPipelineType>::get_shader_name() const
{
	if (alpha_mode == EAlphaMode::MASK)
	{
		if constexpr (std::is_same_v<PrimaryPipelineType, TexturePipeline>)
			return "shadow_map_mask";
		if constexpr (std::is_same_v<PrimaryPipelineType, ColorPipeline>)
			return "shadow_map_color_mask";
	}
	return "shadow_map";
}

std::string_view ShadowMapPipeline<SkinnedPipeline>::get_shader_name() const
{
	return alpha_mode == EAlphaMode::MASK ? "shadow_map_skinned_mask" : "shadow_map_skinned";
}

std::string_view ShadowMapPipeline<SkinnedColorPipeline>::get_shader_name() const
{
	return alpha_mode == EAlphaMode::MASK
		? "shadow_map_skinned_color_mask" : "shadow_map_skinned";
}

VkExtent2D ShadowMapBasePipeline::get_extent()
{
	return get_graphics_engine().get_renderer_mgr().get_renderer(ERendererType::SHADOW_MAP).get_extent();
}

VkSampleCountFlagBits ShadowMapBasePipeline::get_msaa_sample_count()
{
	return get_graphics_engine().get_renderer_mgr().get_renderer(ERendererType::SHADOW_MAP).get_msaa_sample_count();
}

std::vector<VkDescriptorSetLayout> ShadowMapBasePipeline::get_expected_dset_layouts()
{
	return { 
		get_rsrc_mgr().get_low_freq_dset_layout(),
		get_rsrc_mgr().get_per_renderable_frame_dset_layout(),
		get_rsrc_mgr().get_renderable_dset_layout() 
	};
}

void ShadowMapBasePipeline::mod_rasterization_state_info(
	VkPipelineRasterizationStateCreateInfo& rasterization_state_info) const
{
	rasterization_state_info.depthBiasEnable = VK_TRUE;
	// constant factor that is automatically added to all depth values produced
	rasterization_state_info.depthBiasConstantFactor = 40.0f;
	// factor that is used to compute depth offsets also based on the angle
	rasterization_state_info.depthBiasSlopeFactor = 10.0f;
	rasterization_state_info.depthBiasClamp = 0.0f;
}

template<ShadowMappable PrimaryPipelineType>
std::vector<VkVertexInputBindingDescription> ShadowMapPipeline<PrimaryPipelineType>::get_binding_descriptions() const
{
	VkVertexInputBindingDescription binding_description{};
	binding_description.binding = 0;
	binding_description.stride = PrimaryPipelineType::get_vertex_stride();
	binding_description.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	return { binding_description };
}

template<ShadowMappable PrimaryPipelineType>
std::vector<VkVertexInputAttributeDescription> ShadowMapPipeline<PrimaryPipelineType>::get_attribute_descriptions() const
{
	VkVertexInputAttributeDescription position_attr;
	position_attr.binding = 0;
	position_attr.location = 0; // specify in shader
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = PrimaryPipelineType::get_vertex_pos_offset();

	return {position_attr};
}

template<>
std::vector<VkVertexInputAttributeDescription> ShadowMapPipeline<TexturePipeline>::get_attribute_descriptions() const
{
	VkVertexInputAttributeDescription position_attr{};
	position_attr.binding = 0;
	position_attr.location = 0;
	position_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	position_attr.offset = offsetof(SDS::TexVertex, pos);
	if (alpha_mode != EAlphaMode::MASK)
		return { position_attr };

	VkVertexInputAttributeDescription tex_coord_attr{};
	tex_coord_attr.binding = 0;
	tex_coord_attr.location = 2;
	tex_coord_attr.format = VK_FORMAT_R32G32_SFLOAT;
	tex_coord_attr.offset = offsetof(SDS::TexVertex, texCoord);
	return { position_attr, tex_coord_attr };
}

std::vector<VkVertexInputBindingDescription> ShadowMapPipeline<SkinnedPipeline>::get_binding_descriptions() const
{
	return SkinnedPipeline::get_binding_descriptions_();
}

std::vector<VkVertexInputAttributeDescription> ShadowMapPipeline<SkinnedPipeline>::get_attribute_descriptions() const
{
	const auto attributes = SkinnedPipeline::get_attribute_descriptions_();
	if (alpha_mode == EAlphaMode::MASK)
		return { attributes[0], attributes[1], attributes[3], attributes[4] };
	return { attributes[0], attributes[3], attributes[4] };
}

std::vector<VkVertexInputBindingDescription>
ShadowMapPipeline<SkinnedColorPipeline>::get_binding_descriptions() const
{
	return SkinnedPipeline::get_binding_descriptions_();
}

std::vector<VkVertexInputAttributeDescription>
ShadowMapPipeline<SkinnedColorPipeline>::get_attribute_descriptions() const
{
	const auto attributes = SkinnedPipeline::get_attribute_descriptions_();
	return { attributes[0], attributes[3], attributes[4] };
}

RenderingFormats QuadPipeline::get_rendering_formats()
{
	return { .color = VK_FORMAT_B8G8R8A8_SRGB };
}

VkExtent2D QuadPipeline::get_extent()
{
	return get_graphics_engine().get_renderer_mgr().get_renderer(ERendererType::QUAD).get_extent();
}

VkSampleCountFlagBits QuadPipeline::get_msaa_sample_count()
{
	return get_graphics_engine().get_renderer_mgr().get_renderer(ERendererType::QUAD).get_msaa_sample_count();
}

std::vector<VkDescriptorSetLayout> QuadPipeline::get_expected_dset_layouts()
{
	VkDescriptorSetLayoutBinding binding{};
	binding.binding = 0;
	binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	binding.descriptorCount = 1;
	binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	binding.pImmutableSamplers = nullptr; // Optional

	return { get_rsrc_mgr().request_dset_layout({binding}) };
}

std::vector<VkPushConstantRange> QuadPipeline::get_push_constant_ranges() const
{
	VkPushConstantRange push_constant_range{};
	push_constant_range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	push_constant_range.offset = 0;
	push_constant_range.size = sizeof(SDS::QuadRendererPushConstant);

	return { push_constant_range };
}

RenderingFormats PresentationPipeline::get_rendering_formats()
{
	return { .color = VK_FORMAT_B8G8R8A8_SRGB };
}

VkExtent2D PresentationPipeline::get_extent()
{
	return get_graphics_engine().get_renderer_mgr()
		.get_renderer(ERendererType::PRESENTATION).get_extent();
}

std::vector<VkDescriptorSetLayout> PresentationPipeline::get_expected_dset_layouts()
{
	// The rasterizer's single-sample RGBA16F resolve image is the sole input.
	VkDescriptorSetLayoutBinding binding{};
	binding.binding = 0;
	binding.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
	binding.descriptorCount = 1;
	binding.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	return {get_rsrc_mgr().request_dset_layout({binding})};
}

std::vector<VkPushConstantRange> PresentationPipeline::get_push_constant_ranges() const
{
	VkPushConstantRange range{};
	range.stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
	range.size = sizeof(SDS::PresentationPushConstant);
	return {range};
}

VkPipelineDepthStencilStateCreateInfo PresentationPipeline::get_depth_stencil_create_info() const
{
	// The full-screen pass has no depth attachment and must cover every pixel.
	VkPipelineDepthStencilStateCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	info.depthTestEnable = VK_FALSE;
	info.depthWriteEnable = VK_FALSE;
	return info;
}

std::vector<VkVertexInputBindingDescription> ParticlePipeline::get_binding_descriptions() const
{
	// Binding 0: Vertex data (unit quad)
	VkVertexInputBindingDescription vertex_binding{};
	vertex_binding.binding = 0;
	vertex_binding.stride = sizeof(float) * 4; // vec2 pos + vec2 texcoord
	vertex_binding.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

	// Binding 1: Instance data (particle properties)
	VkVertexInputBindingDescription instance_binding{};
	instance_binding.binding = 1;
	instance_binding.stride = sizeof(SDS::ParticleInstanceData);
	instance_binding.inputRate = VK_VERTEX_INPUT_RATE_INSTANCE;

	return { vertex_binding, instance_binding };
}

std::vector<VkVertexInputAttributeDescription> ParticlePipeline::get_attribute_descriptions() const
{
	std::vector<VkVertexInputAttributeDescription> attributes;

	// Vertex attributes (binding 0)
	VkVertexInputAttributeDescription local_pos_attr{};
	local_pos_attr.binding = 0;
	local_pos_attr.location = 0;
	local_pos_attr.format = VK_FORMAT_R32G32_SFLOAT;
	local_pos_attr.offset = 0;
	attributes.push_back(local_pos_attr);

	VkVertexInputAttributeDescription tex_coord_attr{};
	tex_coord_attr.binding = 0;
	tex_coord_attr.location = 1;
	tex_coord_attr.format = VK_FORMAT_R32G32_SFLOAT;
	tex_coord_attr.offset = sizeof(float) * 2;
	attributes.push_back(tex_coord_attr);

	// Instance attributes (binding 1)
	VkVertexInputAttributeDescription world_pos_attr{};
	world_pos_attr.binding = 1;
	world_pos_attr.location = 2;
	world_pos_attr.format = VK_FORMAT_R32G32B32_SFLOAT;
	world_pos_attr.offset = offsetof(SDS::ParticleInstanceData, model) + sizeof(glm::vec4) * 3; // Position is in 4th column of mat4
	attributes.push_back(world_pos_attr);

	VkVertexInputAttributeDescription size_attr{};
	size_attr.binding = 1;
	size_attr.location = 3;
	size_attr.format = VK_FORMAT_R32_SFLOAT;
	size_attr.offset = offsetof(SDS::ParticleInstanceData, size);
	attributes.push_back(size_attr);

	VkVertexInputAttributeDescription color_attr{};
	color_attr.binding = 1;
	color_attr.location = 4;
	color_attr.format = VK_FORMAT_R32G32B32A32_SFLOAT;
	color_attr.offset = offsetof(SDS::ParticleInstanceData, color);
	attributes.push_back(color_attr);

	VkVertexInputAttributeDescription rotation_attr{};
	rotation_attr.binding = 1;
	rotation_attr.location = 5;
	rotation_attr.format = VK_FORMAT_R32_SFLOAT;
	rotation_attr.offset = offsetof(SDS::ParticleInstanceData, rotation);
	attributes.push_back(rotation_attr);

	return attributes;
}

VkPipelineDepthStencilStateCreateInfo ParticlePipeline::get_depth_stencil_create_info() const
{
	VkPipelineDepthStencilStateCreateInfo depth_stencil_info = GraphicsEnginePipeline::get_depth_stencil_create_info();
	// Enable depth test but don't write to depth buffer for particles
	// This allows particles to blend properly with each other
	depth_stencil_info.depthWriteEnable = VK_FALSE;
	depth_stencil_info.depthTestEnable = VK_TRUE;
	return depth_stencil_info;
}

void ParticlePipeline::mod_color_blend_attachment(VkPipelineColorBlendAttachmentState& color_blend_attachment) const
{
	// Enable alpha blending for particles
	color_blend_attachment.blendEnable = VK_TRUE;
	color_blend_attachment.srcColorBlendFactor = VK_BLEND_FACTOR_SRC_ALPHA;
	color_blend_attachment.dstColorBlendFactor = VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
	color_blend_attachment.colorBlendOp = VK_BLEND_OP_ADD;
	color_blend_attachment.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
	color_blend_attachment.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
	color_blend_attachment.alphaBlendOp = VK_BLEND_OP_ADD;
}

// The pipeline manager creates these combinations; their template members are
// defined in this file.
template class StencilPipeline<ColorPipeline>;
template class StencilPipeline<TexturePipeline>;
template class PostStencilPipeline<ColorPipeline>;
template class PostStencilPipeline<TexturePipeline>;
template class PostStencilPipeline<SkinnedPipeline>;
template class PostStencilPipeline<SkinnedColorPipeline>;
template class PostStencilPipeline<UnlitColorPipeline>;
template class PostStencilPipeline<UnlitTexturePipeline>;
template class PostStencilPipeline<UnlitSkinnedPipeline>;
template class PostStencilPipeline<UnlitSkinnedColorPipeline>;
template class WireframePipeline<ColorPipeline>;
template class WireframePipeline<TexturePipeline>;
template class ShadowMapPipeline<ColorPipeline>;
template class ShadowMapPipeline<TexturePipeline>;
