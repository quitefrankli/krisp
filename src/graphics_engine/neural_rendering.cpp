#include "neural_rendering.hpp"
#include "neural_rendering_backend.h"

#include <array>
#include <dlfcn.h>
#include <stdexcept>

struct NeuralRendering::Impl
{
	NeuralRenderingOptions options;
	void* library = nullptr;
	const KrispNrApi* api = nullptr;
	void* pass = nullptr;

	// The pass is released with the presentation renderer, before the device
	// it was created on; only the library remains to unload.
	~Impl()
	{
		if (library) dlclose(library);
	}
};

NeuralRendering::NeuralRendering(const std::optional<NeuralRenderingOptions>& options)
{
	if (!options) return;
	auto loaded = std::make_unique<Impl>();
	loaded->options = *options;
	loaded->library = dlopen(options->backend_library.c_str(), RTLD_NOW | RTLD_LOCAL);
	if (!loaded->library)
		throw std::runtime_error(std::string("Cannot load neural rendering backend: ") + dlerror());
	const auto get_api = reinterpret_cast<KrispNrGetApi>(dlsym(loaded->library, "krisp_nr_get_api"));
	if (!get_api)
		throw std::runtime_error("Neural rendering backend does not export krisp_nr_get_api");
	loaded->api = get_api(KRISP_NR_ABI_VERSION);
	if (!loaded->api || loaded->api->abi_version != KRISP_NR_ABI_VERSION
		|| !loaded->api->create_device || !loaded->api->create_pass
		|| !loaded->api->destroy_pass || !loaded->api->output_view || !loaded->api->record)
		throw std::runtime_error("Neural rendering backend has an incompatible interface");
	impl = std::move(loaded);
}

NeuralRendering::~NeuralRendering() = default;

VkDevice NeuralRendering::create_device(VkInstance instance, VkPhysicalDevice physical,
	const VkDeviceCreateInfo& info)
{
	std::array<char, 2048> error{};
	VkDevice device = VK_NULL_HANDLE;
	if (!impl->api->create_device(instance, physical, &info, &device, error.data(), error.size()))
		throw std::runtime_error(std::string("Neural rendering device creation failed: ") + error.data());
	return device;
}

void NeuralRendering::allocate(VkInstance instance, VkPhysicalDevice physical, VkDevice device,
	uint32_t queue_family, VkExtent2D extent, const std::vector<VkImageView>& scene_views)
{
	if (!impl) throw std::logic_error("Neural rendering backend is not loaded");
	if (impl->pass) throw std::logic_error("Neural rendering resources already allocated");
	std::array<char, 2048> error{};
	impl->pass = impl->api->create_pass(instance, physical, device, queue_family,
		impl->options.model_directory.c_str(), impl->options.kernel_directory.c_str(),
		extent.width, extent.height, scene_views.data(), static_cast<uint32_t>(scene_views.size()),
		error.data(), error.size());
	if (!impl->pass)
		throw std::runtime_error(std::string("Neural rendering initialization failed: ") + error.data());
}

void NeuralRendering::release()
{
	if (!impl || !impl->pass) return;
	impl->api->destroy_pass(impl->pass);
	impl->pass = nullptr;
}

bool NeuralRendering::allocated() const
{
	return impl && impl->pass;
}

VkImageView NeuralRendering::output_view() const
{
	if (!allocated()) throw std::logic_error("Neural rendering resources are unavailable");
	return impl->api->output_view(impl->pass);
}

void NeuralRendering::record(VkCommandBuffer commands, uint32_t scene_index, float exposure_ev, bool active)
{
	if (!allocated()) throw std::logic_error("Neural rendering resources are unavailable");
	std::array<char, 2048> error{};
	if (!impl->api->record(impl->pass, commands, scene_index, exposure_ev,
		active ? impl->options.strength : 0.0f, error.data(), error.size()))
		throw std::runtime_error(std::string("Neural rendering command recording failed: ") + error.data());
}
