#include "neural_rendering_backend.h"

#include <volk.h>

#include "kernels.h"
#include "nr_graph.h"
#include "nr_model.h"
#include "reference.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <mutex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

std::mutex g_deviceMutex;
VkDevice g_activeDevice = VK_NULL_HANDLE;

void setError(char* output, size_t capacity, const char* message) noexcept {
	if (output == nullptr || capacity == 0) return;
	std::snprintf(output, capacity, "%s", message ? message : "unknown backend error");
}

void setError(char* output, size_t capacity, const std::exception& error) noexcept {
	setError(output, capacity, error.what());
}

std::string resultName(VkResult result) {
	return "Vulkan call failed with VkResult " + std::to_string(static_cast<int>(result));
}

void vkCheck(VkResult result, const char* expression) {
	if (result != VK_SUCCESS) throw std::runtime_error(std::string(expression) + ": " + resultName(result));
}

#define NR_VK_CHECK(expression) vkCheck((expression), #expression)

#define NR_CORE_FEATURES(X) \
	X(robustBufferAccess) X(fullDrawIndexUint32) X(imageCubeArray) X(independentBlend) \
	X(geometryShader) X(tessellationShader) X(sampleRateShading) X(dualSrcBlend) X(logicOp) \
	X(multiDrawIndirect) X(drawIndirectFirstInstance) X(depthClamp) X(depthBiasClamp) X(fillModeNonSolid) \
	X(depthBounds) X(wideLines) X(largePoints) X(alphaToOne) X(multiViewport) \
	X(samplerAnisotropy) X(textureCompressionETC2) X(textureCompressionASTC_LDR) X(textureCompressionBC) \
	X(occlusionQueryPrecise) X(pipelineStatisticsQuery) X(vertexPipelineStoresAndAtomics) \
	X(fragmentStoresAndAtomics) X(shaderTessellationAndGeometryPointSize) X(shaderImageGatherExtended) \
	X(shaderStorageImageExtendedFormats) X(shaderStorageImageMultisample) X(shaderStorageImageReadWithoutFormat) \
	X(shaderStorageImageWriteWithoutFormat) X(shaderUniformBufferArrayDynamicIndexing) \
	X(shaderSampledImageArrayDynamicIndexing) X(shaderStorageBufferArrayDynamicIndexing) \
	X(shaderStorageImageArrayDynamicIndexing) X(shaderClipDistance) X(shaderCullDistance) \
	X(shaderFloat64) X(shaderInt64) X(shaderInt16) X(shaderResourceResidency) X(shaderResourceMinLod) \
	X(sparseBinding) X(sparseResidencyBuffer) X(sparseResidencyImage2D) X(sparseResidencyImage3D) \
	X(sparseResidency2Samples) X(sparseResidency4Samples) X(sparseResidency8Samples) \
	X(sparseResidency16Samples) X(sparseResidencyAliased) X(variableMultisampleRate) X(inheritedQueries)

#define NR_VULKAN13_FEATURES(X) \
	X(robustImageAccess) X(inlineUniformBlock) X(descriptorBindingInlineUniformBlockUpdateAfterBind) \
	X(pipelineCreationCacheControl) X(privateData) X(shaderDemoteToHelperInvocation) \
	X(shaderTerminateInvocation) X(subgroupSizeControl) X(computeFullSubgroups) X(synchronization2) \
	X(textureCompressionASTC_HDR) X(shaderZeroInitializeWorkgroupMemory) X(dynamicRendering) \
	X(shaderIntegerDotProduct) X(maintenance4)

bool hasExtensions(VkPhysicalDevice physical, const std::vector<const char*>& required, std::string& missing) {
	uint32_t count = 0;
	NR_VK_CHECK(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, nullptr));
	std::vector<VkExtensionProperties> available(count);
	NR_VK_CHECK(vkEnumerateDeviceExtensionProperties(physical, nullptr, &count, available.data()));
	for (const char* name : required) {
		const bool found = std::any_of(available.begin(), available.end(), [name](const auto& item) {
			return std::strcmp(item.extensionName, name) == 0;
		});
		if (!found) {
			if (!missing.empty()) missing += ", ";
			missing += name;
		}
	}
	return missing.empty();
}

bool requirementsSupported(VkPhysicalDevice physical, std::string& reason) {
	vk::DeviceRequirements required;
	vk::DeviceRequirements available;
	vkGetPhysicalDeviceFeatures2(physical, &available.features);
	const auto fail = [&reason](const char* name) {
		reason = std::string("physical device lacks required NR feature: ") + name;
		return false;
	};
#define NR_CHECK_CORE(field) if (required.features.features.field && !available.features.features.field) return fail(#field);
	NR_CORE_FEATURES(NR_CHECK_CORE)
#undef NR_CHECK_CORE
#define NR_CHECK_FEATURE(structure, field) if (required.structure.field && !available.structure.field) return fail(#field)
	NR_CHECK_FEATURE(f11, storageBuffer16BitAccess);
	NR_CHECK_FEATURE(f11, uniformAndStorageBuffer16BitAccess);
	NR_CHECK_FEATURE(f12, storageBuffer8BitAccess);
	NR_CHECK_FEATURE(f12, uniformAndStorageBuffer8BitAccess);
	NR_CHECK_FEATURE(f12, shaderFloat16);
	NR_CHECK_FEATURE(f12, shaderInt8);
	NR_CHECK_FEATURE(f12, vulkanMemoryModel);
	NR_CHECK_FEATURE(f12, vulkanMemoryModelDeviceScope);
	NR_CHECK_FEATURE(f12, hostQueryReset);
	NR_CHECK_FEATURE(f12, bufferDeviceAddress);
	NR_CHECK_FEATURE(f13, subgroupSizeControl);
	NR_CHECK_FEATURE(f13, computeFullSubgroups);
	NR_CHECK_FEATURE(f13, synchronization2);
	NR_CHECK_FEATURE(f13, maintenance4);
	NR_CHECK_FEATURE(coop, cooperativeMatrix);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixWorkgroupScope);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixFlexibleDimensions);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixReductions);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixConversions);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixPerElementOperations);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixTensorAddressing);
	NR_CHECK_FEATURE(coop2, cooperativeMatrixBlockLoads);
	NR_CHECK_FEATURE(fp8, shaderFloat8);
	NR_CHECK_FEATURE(fp8, shaderFloat8CooperativeMatrix);
	NR_CHECK_FEATURE(executable, pipelineExecutableInfo);
	NR_CHECK_FEATURE(clock, shaderSubgroupClock);
	NR_CHECK_FEATURE(clock, shaderDeviceClock);
	NR_CHECK_FEATURE(sm, shaderSMBuiltins);
#undef NR_CHECK_FEATURE
	return true;
}

VkDeviceCreateInfo mergedCreateInfo(VkPhysicalDevice physical, const VkDeviceCreateInfo& source,
									 std::vector<std::string>& extensionStorage,
									 std::vector<const char*>& extensionNames,
									 vk::DeviceRequirements& features) {
	if (source.pEnabledFeatures != nullptr)
		throw std::runtime_error("VkDeviceCreateInfo must use its Features2 pNext chain, not pEnabledFeatures");
	const auto* engineFeatures = static_cast<const VkPhysicalDeviceFeatures2*>(source.pNext);
	if (engineFeatures == nullptr || engineFeatures->sType != VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2)
		throw std::runtime_error("expected engine VkPhysicalDeviceFeatures2 at VkDeviceCreateInfo::pNext");

#define NR_MERGE_CORE(field) features.features.features.field = features.features.features.field || engineFeatures->features.field;
	NR_CORE_FEATURES(NR_MERGE_CORE)
#undef NR_MERGE_CORE

	const VkPhysicalDeviceVulkan13Features* engine13 = nullptr;
	for (auto* node = static_cast<const VkBaseInStructure*>(engineFeatures->pNext); node; node = node->pNext) {
		if (node->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES) {
			engine13 = reinterpret_cast<const VkPhysicalDeviceVulkan13Features*>(node);
			break;
		}
	}
	if (!engine13) throw std::runtime_error("expected engine Vulkan 1.3 feature node in Features2 chain");
#define NR_MERGE_13(field) features.f13.field = features.f13.field || engine13->field;
	NR_VULKAN13_FEATURES(NR_MERGE_13)
#undef NR_MERGE_13

	// Reuse the engine's non-Vulkan-1.3 tail (currently swapchain maintenance1), without
	// modifying the caller's pNext chain or introducing duplicate Vulkan13 feature nodes.
	// DeviceRequirements::features.pNext starts at `sm`; `f11` is its actual tail.
	features.f11.pNext = engine13->pNext;

	std::set<std::string> unique;
	extensionStorage.clear();
	for (uint32_t i = 0; i < source.enabledExtensionCount; ++i) {
		if (source.ppEnabledExtensionNames[i] && unique.insert(source.ppEnabledExtensionNames[i]).second)
			extensionStorage.emplace_back(source.ppEnabledExtensionNames[i]);
	}
	for (const char* name : features.extensions)
		if (unique.insert(name).second) extensionStorage.emplace_back(name);
	extensionNames.reserve(extensionStorage.size());
	for (const auto& name : extensionStorage) extensionNames.push_back(name.c_str());

	std::vector<const char*> required;
	for (const auto& name : extensionStorage) required.push_back(name.c_str());
	std::string missing;
	if (!hasExtensions(physical, required, missing)) throw std::runtime_error("physical device lacks required Vulkan extensions: " + missing);
	if (!requirementsSupported(physical, missing)) throw std::runtime_error(missing);

	VkDeviceCreateInfo result = source;
	result.pNext = &features.features;
	result.enabledExtensionCount = static_cast<uint32_t>(extensionNames.size());
	result.ppEnabledExtensionNames = extensionNames.data();
	return result;
}

struct PushConstants {
	uint32_t fullWidth, fullHeight, validWidth, validHeight;
	float paperWhite, strength;
	uint32_t seed, pad;
};
static_assert(sizeof(PushConstants) == 32);

std::vector<uint32_t> readSpirv(const std::string& path) {
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file) throw std::runtime_error("cannot open shader: " + path);
	const std::streamsize size = file.tellg();
	if (size <= 0 || size % 4 != 0) throw std::runtime_error("invalid SPIR-V file: " + path);
	std::vector<uint32_t> words(static_cast<size_t>(size) / sizeof(uint32_t));
	file.seekg(0);
	if (!file.read(reinterpret_cast<char*>(words.data()), size)) throw std::runtime_error("cannot read shader: " + path);
	return words;
}

VkShaderModule loadModule(VkDevice device, const std::string& path) {
	const auto words = readSpirv(path);
	VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
	info.codeSize = words.size() * sizeof(uint32_t);
	info.pCode = words.data();
	VkShaderModule module = VK_NULL_HANDLE;
	NR_VK_CHECK(vkCreateShaderModule(device, &info, nullptr, &module));
	return module;
}

VkPipeline createComputePipeline(VkDevice device, VkPipelineLayout layout, VkShaderModule module) {
	VkPipelineShaderStageCreateInfo stage{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
	stage.stage = VK_SHADER_STAGE_COMPUTE_BIT;
	stage.module = module;
	stage.pName = "main";
	VkComputePipelineCreateInfo info{VK_STRUCTURE_TYPE_COMPUTE_PIPELINE_CREATE_INFO};
	info.stage = stage;
	info.layout = layout;
	VkPipeline pipeline = VK_NULL_HANDLE;
	NR_VK_CHECK(vkCreateComputePipelines(device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline));
	return pipeline;
}

struct Pass {
	std::unique_ptr<vk::Context> context;
	std::unique_ptr<nr::Model> model;
	std::unique_ptr<nr::Kernels> kernels;
	std::unique_ptr<nr::Graph> graph;
	nr::Geometry geometry{};
	uint32_t width = 0, height = 0, queueFamily = 0;
	std::vector<VkImageView> sceneViews;
	VkImage outputImage = VK_NULL_HANDLE;
	VkDeviceMemory outputMemory = VK_NULL_HANDLE;
	VkImageView outputImageView = VK_NULL_HANDLE;
	VkSampler sampler = VK_NULL_HANDLE;
	VkDescriptorSetLayout preprocessSetLayout = VK_NULL_HANDLE;
	VkDescriptorSetLayout compositeSetLayout = VK_NULL_HANDLE;
	VkPipelineLayout preprocessLayout = VK_NULL_HANDLE;
	VkPipelineLayout compositeLayout = VK_NULL_HANDLE;
	VkPipeline preprocessPipeline = VK_NULL_HANDLE;
	VkPipeline compositePipeline = VK_NULL_HANDLE;
	VkDescriptorPool descriptorPool = VK_NULL_HANDLE;
	std::vector<VkDescriptorSet> preprocessSets, compositeSets;
	VkCommandPool secondaryPool = VK_NULL_HANDLE;
	VkCommandBuffer graphCommands = VK_NULL_HANDLE;
	nr::Activation inputFeatures{};

	~Pass() { cleanup(); }

	void initialize(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
					uint32_t family, const char* modelDirectory, const char* kernelDirectory,
					uint32_t passWidth, uint32_t passHeight, const VkImageView* views, uint32_t count) {
		if (!modelDirectory || !kernelDirectory || !views || count == 0 || passWidth == 0 || passHeight == 0)
			throw std::runtime_error("create_pass requires model/kernel paths, at least one scene view, and non-zero dimensions");
		if (std::any_of(views, views + count, [](VkImageView view) { return view == VK_NULL_HANDLE; }))
			throw std::runtime_error("create_pass received a null scene image view");
		width = passWidth; height = passHeight; queueFamily = family;
		sceneViews.assign(views, views + count);
		uint32_t familyCount = 0;
		vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, nullptr);
		std::vector<VkQueueFamilyProperties> families(familyCount);
		vkGetPhysicalDeviceQueueFamilyProperties(physical, &familyCount, families.data());
		if (family >= familyCount || !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
			!(families[family].queueFlags & VK_QUEUE_COMPUTE_BIT) || families[family].timestampValidBits == 0)
			throw std::runtime_error("NR queue family must support graphics, compute, and timestamps");
		context = std::make_unique<vk::Context>(instance, physical, device, family, 0);
		geometry = nr::Geometry::fromValid(width, height);
		if (geometry.fullWidth > UINT32_MAX / geometry.fullHeight)
			throw std::runtime_error("NR dimensions overflow the activation row count");

		nr::Kernels::setChainEnabled(false);
		model = std::make_unique<nr::Model>(*context, modelDirectory, true);
		kernels = std::make_unique<nr::Kernels>(*context, kernelDirectory);
		kernels->setSiluTable(ref::siluTable());
		graph = std::make_unique<nr::Graph>(*context, *model, *kernels, geometry, nr::Graph::Options{});
		inputFeatures.format = nr::Format::F32;
		inputFeatures.rows = geometry.fullWidth * geometry.fullHeight;
		inputFeatures.channels = 16;
		inputFeatures.allocRows = nr::alignRows(inputFeatures.rows);
		inputFeatures.label = "engine preprocessed features";
		inputFeatures.buffer = context->createBuffer(
			static_cast<VkDeviceSize>(inputFeatures.allocRows) * inputFeatures.channels * sizeof(float),
			false, inputFeatures.label.c_str());

		createOutputImage(physical, device);
		createAdapterPipelines(device, kernelDirectory);
		createSecondaryGraph(device);
		createDescriptors(device);
	}

	void createOutputImage(VkPhysicalDevice physical, VkDevice device) {
		VkFormatProperties formatProperties{};
		vkGetPhysicalDeviceFormatProperties(physical, VK_FORMAT_R16G16B16A16_SFLOAT, &formatProperties);
		if ((formatProperties.optimalTilingFeatures & VK_FORMAT_FEATURE_STORAGE_IMAGE_BIT) == 0)
			throw std::runtime_error("physical device lacks RGBA16F storage-image support for NR output");
		VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		info.imageType = VK_IMAGE_TYPE_2D;
		info.format = VK_FORMAT_R16G16B16A16_SFLOAT;
		info.extent = {width, height, 1};
		info.mipLevels = 1; info.arrayLayers = 1; info.samples = VK_SAMPLE_COUNT_1_BIT;
		info.tiling = VK_IMAGE_TILING_OPTIMAL;
		info.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
		info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
		NR_VK_CHECK(vkCreateImage(context->device(), &info, nullptr, &outputImage));
		VkMemoryRequirements requirements{};
		vkGetImageMemoryRequirements(context->device(), outputImage, &requirements);
		VkPhysicalDeviceMemoryProperties memoryProperties{};
		vkGetPhysicalDeviceMemoryProperties(physical, &memoryProperties);
		uint32_t type = UINT32_MAX;
		for (uint32_t i = 0; i < memoryProperties.memoryTypeCount; ++i)
			if ((requirements.memoryTypeBits & (1u << i)) &&
				(memoryProperties.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) { type = i; break; }
		if (type == UINT32_MAX) throw std::runtime_error("no device-local memory type for NR output image");
		VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
		allocation.allocationSize = requirements.size;
		allocation.memoryTypeIndex = type;
		NR_VK_CHECK(vkAllocateMemory(context->device(), &allocation, nullptr, &outputMemory));
		NR_VK_CHECK(vkBindImageMemory(context->device(), outputImage, outputMemory, 0));
		VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		view.image = outputImage; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = info.format;
		view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		NR_VK_CHECK(vkCreateImageView(context->device(), &view, nullptr, &outputImageView));
		VkCommandBuffer commands = context->beginCommands();
		VkImageMemoryBarrier initial{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		initial.srcAccessMask = 0; initial.dstAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		initial.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; initial.newLayout = VK_IMAGE_LAYOUT_GENERAL;
		initial.srcQueueFamilyIndex = initial.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		initial.image = outputImage; initial.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
		vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
			0, 0, nullptr, 0, nullptr, 1, &initial);
		context->endAndSubmit(commands, true);
	}

	void createAdapterPipelines(VkDevice device, const char* directory) {
		VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
		samplerInfo.magFilter = VK_FILTER_NEAREST; samplerInfo.minFilter = VK_FILTER_NEAREST;
		samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
		samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
		samplerInfo.maxLod = 0.0f;
		NR_VK_CHECK(vkCreateSampler(device, &samplerInfo, nullptr, &sampler));

		std::array<VkDescriptorSetLayoutBinding, 2> preBindings{};
		preBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		preBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		VkDescriptorSetLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		layoutInfo.bindingCount = static_cast<uint32_t>(preBindings.size()); layoutInfo.pBindings = preBindings.data();
		NR_VK_CHECK(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &preprocessSetLayout));
		std::array<VkDescriptorSetLayoutBinding, 3> postBindings{};
		postBindings[0] = {0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		postBindings[1] = {1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		postBindings[2] = {2, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 1, VK_SHADER_STAGE_COMPUTE_BIT, nullptr};
		layoutInfo.bindingCount = static_cast<uint32_t>(postBindings.size()); layoutInfo.pBindings = postBindings.data();
		NR_VK_CHECK(vkCreateDescriptorSetLayout(device, &layoutInfo, nullptr, &compositeSetLayout));

		VkPushConstantRange push{};
		push.stageFlags = VK_SHADER_STAGE_COMPUTE_BIT; push.size = sizeof(PushConstants);
		VkPipelineLayoutCreateInfo pipelineLayoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
		pipelineLayoutInfo.pushConstantRangeCount = 1; pipelineLayoutInfo.pPushConstantRanges = &push;
		pipelineLayoutInfo.setLayoutCount = 1; pipelineLayoutInfo.pSetLayouts = &preprocessSetLayout;
		NR_VK_CHECK(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &preprocessLayout));
		pipelineLayoutInfo.pSetLayouts = &compositeSetLayout;
		NR_VK_CHECK(vkCreatePipelineLayout(device, &pipelineLayoutInfo, nullptr, &compositeLayout));

		const std::string root(directory);
		VkShaderModule preModule = VK_NULL_HANDLE, compositeModule = VK_NULL_HANDLE;
		try {
			preModule = loadModule(device, root + "/krisp_nr_preprocess.spv");
			compositeModule = loadModule(device, root + "/krisp_nr_composite.spv");
			preprocessPipeline = createComputePipeline(device, preprocessLayout, preModule);
			compositePipeline = createComputePipeline(device, compositeLayout, compositeModule);
		} catch (...) {
			if (preModule) vkDestroyShaderModule(device, preModule, nullptr);
			if (compositeModule) vkDestroyShaderModule(device, compositeModule, nullptr);
			throw;
		}
		vkDestroyShaderModule(device, preModule, nullptr);
		vkDestroyShaderModule(device, compositeModule, nullptr);
	}

	void createSecondaryGraph(VkDevice device) {
		VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
		poolInfo.queueFamilyIndex = queueFamily;
		NR_VK_CHECK(vkCreateCommandPool(device, &poolInfo, nullptr, &secondaryPool));
		VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
		allocate.commandPool = secondaryPool; allocate.level = VK_COMMAND_BUFFER_LEVEL_SECONDARY; allocate.commandBufferCount = 1;
		NR_VK_CHECK(vkAllocateCommandBuffers(device, &allocate, &graphCommands));
		VkCommandBufferInheritanceInfo inheritance{VK_STRUCTURE_TYPE_COMMAND_BUFFER_INHERITANCE_INFO};
		VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
		begin.flags = VK_COMMAND_BUFFER_USAGE_SIMULTANEOUS_USE_BIT;
		begin.pInheritanceInfo = &inheritance;
		NR_VK_CHECK(vkBeginCommandBuffer(graphCommands, &begin));
		graph->record(graphCommands, inputFeatures);
		NR_VK_CHECK(vkEndCommandBuffer(graphCommands));
	}

	void createDescriptors(VkDevice device) {
		const uint32_t count = static_cast<uint32_t>(sceneViews.size());
		std::array<VkDescriptorPoolSize, 3> poolSizes{{
			{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count * 2},
			{VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, count * 2},
			{VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, count}
		}};
		VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
		pool.maxSets = count * 2; pool.poolSizeCount = static_cast<uint32_t>(poolSizes.size()); pool.pPoolSizes = poolSizes.data();
		NR_VK_CHECK(vkCreateDescriptorPool(device, &pool, nullptr, &descriptorPool));
		preprocessSets.resize(count); compositeSets.resize(count);
		std::vector<VkDescriptorSetLayout> layouts(count * 2);
		for (uint32_t i = 0; i < count; ++i) { layouts[i] = preprocessSetLayout; layouts[count + i] = compositeSetLayout; }
		std::vector<VkDescriptorSet> sets(count * 2);
		VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
		allocate.descriptorPool = descriptorPool; allocate.descriptorSetCount = count * 2; allocate.pSetLayouts = layouts.data();
		NR_VK_CHECK(vkAllocateDescriptorSets(device, &allocate, sets.data()));
		std::copy_n(sets.begin(), count, preprocessSets.begin());
		std::copy_n(sets.begin() + count, count, compositeSets.begin());

		const nr::Activation& head = graph->head();
		for (uint32_t i = 0; i < count; ++i) {
			VkDescriptorImageInfo scene{sampler, sceneViews[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
			VkDescriptorImageInfo output{VK_NULL_HANDLE, outputImageView, VK_IMAGE_LAYOUT_GENERAL};
			VkDescriptorBufferInfo features{inputFeatures.buffer.buffer, 0, inputFeatures.buffer.size};
			VkDescriptorBufferInfo headBuffer{head.buffer.buffer, 0, head.buffer.size};
			std::array<VkWriteDescriptorSet, 5> writes{};
			writes[0] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, preprocessSets[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &scene, nullptr, nullptr};
			writes[1] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, preprocessSets[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &features, nullptr};
			writes[2] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, compositeSets[i], 0, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &scene, nullptr, nullptr};
			writes[3] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, compositeSets[i], 1, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, nullptr, &headBuffer, nullptr};
			writes[4] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, compositeSets[i], 2, 0, 1, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, &output, nullptr, nullptr};
			vkUpdateDescriptorSets(device, static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
		}
	}

	int record(VkCommandBuffer commands, uint32_t sceneIndex, float exposure, float strength) {
		if (!commands || sceneIndex >= sceneViews.size()) throw std::runtime_error("invalid NR command buffer or scene index");
		const float boundedStrength = std::isfinite(strength) ? std::clamp(strength, 0.0f, 1.0f) : 0.0f;
		const float paperWhite = std::exp2(-exposure);
		const PushConstants push{geometry.fullWidth, geometry.fullHeight, width, height,
			std::isfinite(paperWhite) ? paperWhite : 1.0f, boundedStrength, 0u, 0u};
		// The graph reuses scratch activations across invocations. Establish a same-queue memory dependency
		// before each invocation so async submissions do not rely on the optional counter-chaining path.
		VkMemoryBarrier reuse{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		reuse.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
		reuse.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT,
			0, 1, &reuse, 0, nullptr, 0, nullptr);

		if (boundedStrength != 0.0f) {
			vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, preprocessPipeline);
			vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, preprocessLayout, 0, 1,
				&preprocessSets[sceneIndex], 0, nullptr);
			vkCmdPushConstants(commands, preprocessLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
			vkCmdDispatch(commands, (geometry.fullWidth + 7) / 8, (geometry.fullHeight + 7) / 8, 1);
			VkMemoryBarrier preBarrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
			preBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			preBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT;
			vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				0, 1, &preBarrier, 0, nullptr, 0, nullptr);
			vkCmdExecuteCommands(commands, 1, &graphCommands);
			VkMemoryBarrier graphBarrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
			graphBarrier.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
			graphBarrier.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
			vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT,
				0, 1, &graphBarrier, 0, nullptr, 0, nullptr);
		}

		vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_COMPUTE, compositePipeline);
		vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_COMPUTE, compositeLayout, 0, 1,
			&compositeSets[sceneIndex], 0, nullptr);
		vkCmdPushConstants(commands, compositeLayout, VK_SHADER_STAGE_COMPUTE_BIT, 0, sizeof(push), &push);
		vkCmdDispatch(commands, (width + 7) / 8, (height + 7) / 8, 1);
		VkMemoryBarrier publish{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
		publish.srcAccessMask = VK_ACCESS_SHADER_WRITE_BIT;
		publish.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
		vkCmdPipelineBarrier(commands, VK_PIPELINE_STAGE_COMPUTE_SHADER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
			0, 1, &publish, 0, nullptr, 0, nullptr);
		return 1;
	}

	void cleanup() noexcept {
		if (!context) return;
		const VkDevice device = context->device();
		if (context->queue()) vkQueueWaitIdle(context->queue());
		if (graphCommands && secondaryPool) vkFreeCommandBuffers(device, secondaryPool, 1, &graphCommands);
		if (secondaryPool) vkDestroyCommandPool(device, secondaryPool, nullptr);
		graph.reset();
		kernels.reset();
		model.reset();
		context->destroyBuffer(inputFeatures.buffer);
		if (descriptorPool) vkDestroyDescriptorPool(device, descriptorPool, nullptr);
		if (compositePipeline) vkDestroyPipeline(device, compositePipeline, nullptr);
		if (preprocessPipeline) vkDestroyPipeline(device, preprocessPipeline, nullptr);
		if (compositeLayout) vkDestroyPipelineLayout(device, compositeLayout, nullptr);
		if (preprocessLayout) vkDestroyPipelineLayout(device, preprocessLayout, nullptr);
		if (compositeSetLayout) vkDestroyDescriptorSetLayout(device, compositeSetLayout, nullptr);
		if (preprocessSetLayout) vkDestroyDescriptorSetLayout(device, preprocessSetLayout, nullptr);
		if (sampler) vkDestroySampler(device, sampler, nullptr);
		if (outputImageView) vkDestroyImageView(device, outputImageView, nullptr);
		if (outputImage) vkDestroyImage(device, outputImage, nullptr);
		if (outputMemory) vkFreeMemory(device, outputMemory, nullptr);
		context.reset();
	}
};

int createDevice(VkInstance instance, VkPhysicalDevice physical, const VkDeviceCreateInfo* source,
				 VkDevice* device, char* error, size_t errorCapacity) noexcept {
	try {
		if (!source || !device) throw std::runtime_error("create_device received a null argument");
		std::lock_guard<std::mutex> lock(g_deviceMutex);
		if (g_activeDevice != VK_NULL_HANDLE)
			throw std::runtime_error("this experimental NR backend supports one Vulkan device per loaded library");
		if (volkInitialize() != VK_SUCCESS) throw std::runtime_error("Vulkan loader is unavailable");
		volkLoadInstance(instance);
		vk::DeviceRequirements requirements;
		std::vector<std::string> extensionStorage;
		std::vector<const char*> extensionNames;
		VkDeviceCreateInfo info = mergedCreateInfo(physical, *source, extensionStorage, extensionNames, requirements);
		VkDevice result = VK_NULL_HANDLE;
		NR_VK_CHECK(vkCreateDevice(physical, &info, nullptr, &result));
		volkLoadDevice(result);
		g_activeDevice = result;
		*device = result;
		setError(error, errorCapacity, "");
		return 1;
	} catch (const std::exception& e) { setError(error, errorCapacity, e); }
	catch (...) { setError(error, errorCapacity, "unknown create_device failure"); }
	return 0;
}

void* createPass(VkInstance instance, VkPhysicalDevice physical, VkDevice device, uint32_t family,
				 const char* modelDirectory, const char* kernelDirectory, uint32_t width, uint32_t height,
				 const VkImageView* sceneViews, uint32_t sceneCount, char* error, size_t errorCapacity) noexcept {
	try {
		{
			std::lock_guard<std::mutex> lock(g_deviceMutex);
			if (device == VK_NULL_HANDLE || device != g_activeDevice)
				throw std::runtime_error("create_pass device must be the device created by this backend instance");
		}
		auto pass = std::make_unique<Pass>();
		pass->initialize(instance, physical, device, family, modelDirectory, kernelDirectory, width, height, sceneViews, sceneCount);
		setError(error, errorCapacity, "");
		return pass.release();
	} catch (const std::exception& e) { setError(error, errorCapacity, e); }
	catch (...) { setError(error, errorCapacity, "unknown create_pass failure"); }
	return nullptr;
}

void destroyPass(void* handle) { delete static_cast<Pass*>(handle); }
VkImageView outputView(void* handle) { return handle ? static_cast<Pass*>(handle)->outputImageView : VK_NULL_HANDLE; }

int recordPass(void* handle, VkCommandBuffer commands, uint32_t sceneIndex, float exposure, float strength,
			   char* error, size_t errorCapacity) noexcept {
	try {
		if (!handle) throw std::runtime_error("record received a null pass");
		static_cast<Pass*>(handle)->record(commands, sceneIndex, exposure, strength);
		setError(error, errorCapacity, "");
		return 1;
	} catch (const std::exception& e) { setError(error, errorCapacity, e); }
	catch (...) { setError(error, errorCapacity, "unknown record failure"); }
	return 0;
}

const KrispNrApi api{
	KRISP_NR_ABI_VERSION,
	createDevice,
	createPass,
	destroyPass,
	outputView,
	recordPass
};

} // namespace

extern "C" __attribute__((visibility("default"))) const KrispNrApi* krisp_nr_get_api(uint32_t abiVersion) {
	return abiVersion == KRISP_NR_ABI_VERSION ? &api : nullptr;
}
