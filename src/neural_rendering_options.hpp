#pragma once

#include <string>

// Explicit opt-in to an experimental, history-free neural rendering backend.
// Model weights and compiled kernels are supplied by the caller.
struct NeuralRenderingOptions
{
	std::string backend_library;
	std::string model_directory;
	std::string kernel_directory;
	float strength = 1.0f;
};
