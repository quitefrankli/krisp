#pragma once

#include <optional>
#include <string>
#include <string_view>

// Explicit opt-in to an experimental, history-free neural rendering backend.
// Model weights and compiled kernels are supplied by the caller.
struct NeuralRenderingOptions
{
	std::string backend_library;
	std::string model_directory;
	std::string kernel_directory;
	float strength = 1.0f;
};

// Applies one `--nr-backend`, `--nr-model`, `--nr-kernels` or `--nr-strength`
// command-line option, creating the options on first use. Returns false for any
// other key; throws std::invalid_argument for a malformed strength.
bool parse_neural_rendering_option(std::string_view key, const std::string& value,
	std::optional<NeuralRenderingOptions>& options);
