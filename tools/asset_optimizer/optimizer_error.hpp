#pragma once

#include <stdexcept>

namespace AssetOptimizer
{
struct OptimizerError : std::runtime_error
{
	using std::runtime_error::runtime_error;
};
}
