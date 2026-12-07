#include "neural_rendering_options.hpp"

#include <stdexcept>

namespace
{
float parse_strength(const std::string& value)
{
	std::size_t parsed = 0;
	float strength = 0.0f;
	try
	{
		strength = std::stof(value, &parsed);
	}
	catch (const std::exception&)
	{
		parsed = 0;
	}
	if (parsed == 0 || parsed != value.size())
		throw std::invalid_argument("Invalid value for --nr-strength: " + value);
	return strength;
}
}

bool parse_neural_rendering_option(const std::string_view key, const std::string& value,
	std::optional<NeuralRenderingOptions>& options)
{
	std::string NeuralRenderingOptions::* path = nullptr;
	if (key == "--nr-backend")
		path = &NeuralRenderingOptions::backend_library;
	else if (key == "--nr-model")
		path = &NeuralRenderingOptions::model_directory;
	else if (key == "--nr-kernels")
		path = &NeuralRenderingOptions::kernel_directory;
	else if (key != "--nr-strength")
		return false;

	if (!options)
		options.emplace();
	if (path)
		(*options).*path = value;
	else
		options->strength = parse_strength(value);
	return true;
}
