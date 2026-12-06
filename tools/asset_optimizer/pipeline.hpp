#pragma once

// Passes transform a loaded asset in place. Each pass declares which asset
// kinds it applies to; the pipeline runs the selected passes in registry order.

#include "gltf_asset.hpp"
#include "image_asset.hpp"
#include "report.hpp"

#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace AssetOptimizer
{
enum class AssetKind
{
	Gltf,
	Image,
};

using Asset = std::variant<GltfAsset, ImageAsset>;

class Pass
{
public:
	virtual ~Pass() = default;
	virtual std::string_view name() const = 0;
	virtual bool applies_to(AssetKind kind) const = 0;
	virtual void run(Asset& asset, Report& report) const = 0;
};

const Pass& tangent_pass();
const Pass& texture_pass();

// Every pass, in the order the pipeline runs them.
std::span<const Pass* const> registered_passes();

struct Options
{
	std::filesystem::path input;
	// Defaults to <input stem>.optimized.<output extension> beside the input.
	std::optional<std::filesystem::path> output;
	// Pass names to run; every applicable pass when empty.
	std::vector<std::string> only;
};

// Rejects unknown pass names before touching the filesystem.
void validate_pass_names(std::span<const std::string> names);

// Loads the input, runs the selected passes and writes the output.
Report optimize(const Options& options);
}
