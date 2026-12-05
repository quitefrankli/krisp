#include "pipeline.hpp"
#include "optimizer_error.hpp"

#include <fmt/core.h>
#include <fmt/format.h>
#include <fmt/ranges.h>

#include <algorithm>
#include <array>

namespace AssetOptimizer
{
namespace
{
AssetKind kind_of_path(const std::filesystem::path& path)
{
	const auto extension = path.extension();
	if (extension == ".gltf" || extension == ".glb")
		return AssetKind::Gltf;
	if (extension == ".png" || extension == ".jpg" || extension == ".jpeg")
		return AssetKind::Image;
	throw OptimizerError(fmt::format("unsupported input type '{}'", extension.string()));
}

Asset load(const std::filesystem::path& path, const AssetKind kind)
{
	if (kind == AssetKind::Gltf)
		return GltfAsset::load(path);
	return ImageAsset::load(path);
}

std::string pass_list()
{
	std::vector<std::string_view> names;
	for (const auto* pass : registered_passes())
		names.push_back(pass->name());
	return fmt::format("{}", fmt::join(names, ", "));
}
}

std::span<const Pass* const> registered_passes()
{
	static const std::array<const Pass*, 2> passes{ &tangent_pass(), &texture_pass() };
	return passes;
}

void validate_pass_names(const std::span<const std::string> names)
{
	for (const auto& name : names)
		if (std::ranges::none_of(registered_passes(), [&name](const Pass* pass) { return pass->name() == name; }))
			throw OptimizerError(fmt::format("unknown pass '{}'; available passes: {}", name, pass_list()));
}

Report optimize(const Options& options)
{
	validate_pass_names(options.only);
	const auto kind = kind_of_path(options.input);
	if (std::filesystem::exists(options.output) && std::filesystem::exists(options.input)
		&& std::filesystem::equivalent(options.input, options.output))
		throw OptimizerError("output must differ from the input");

	Report report;
	report.input = options.input.string();
	report.output = options.output.string();
	auto asset = load(options.input, kind);
	for (const auto* pass : registered_passes())
	{
		const bool selected = options.only.empty()
			|| std::ranges::find(options.only, pass->name()) != options.only.end();
		if (!selected || !pass->applies_to(kind))
			continue;
		report.passes.emplace_back(pass->name());
		pass->run(asset, report);
	}
	report.output_bytes = std::visit([&options](auto& loaded) { return loaded.write(options.output); }, asset);
	return report;
}
}
