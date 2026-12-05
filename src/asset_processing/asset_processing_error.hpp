#pragma once

#include <stdexcept>

// Asset processing is shared by the engine loader and offline tools; callers
// add their own context when reporting these errors.
struct AssetProcessingError : std::runtime_error
{
	using std::runtime_error::runtime_error;
};
