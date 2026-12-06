// asset_optimizer INPUT [OUTPUT] [--only PASS[,PASS...]] [--report PATH] [--quiet]
//
// Writes a load-optimised copy of a glTF/GLB model or a PNG/JPEG image. OUTPUT
// defaults to <input stem>.optimized.<ext> beside the input.
// Exit status: 0 success, 1 processing error, 2 usage error.

#include "file_output.hpp"
#include "optimizer_error.hpp"
#include "pipeline.hpp"

#include <fmt/core.h>
#include <fmt/format.h>
#include <fmt/ranges.h>

#include <cstdio>
#include <exception>
#include <optional>
#include <ranges>
#include <span>
#include <string_view>

namespace
{
using namespace AssetOptimizer;

constexpr int EXIT_PROCESSING_ERROR = 1;
constexpr int EXIT_USAGE_ERROR = 2;

struct UsageError : std::runtime_error
{
	using std::runtime_error::runtime_error;
};

struct CommandLine
{
	Options options;
	std::optional<std::filesystem::path> report;
	bool quiet = false;
	bool help = false;
};

std::string usage()
{
	std::vector<std::string_view> names;
	for (const auto* pass : registered_passes())
		names.push_back(pass->name());
	return fmt::format("usage: asset_optimizer INPUT [OUTPUT] [--only PASS[,PASS...]] [--report PATH] [--quiet]\n"
		"\n"
		"Writes a load-optimised copy of a glTF/GLB model or a PNG/JPEG image.\n"
		"\n"
		"  OUTPUT         default: <stem>.optimized.<ext> beside INPUT (.dds for images)\n"
		"  --only PASSES  run only these comma-separated passes (default: all that apply)\n"
		"  --report PATH  also write the report as JSON\n"
		"  --quiet        do not print the report (warnings still go to stderr)\n"
		"  -h, --help     show this help\n"
		"\n"
		"passes: {}\n", fmt::join(names, ", "));
}

CommandLine parse(const std::span<const char* const> arguments)
{
	CommandLine command;
	std::vector<std::filesystem::path> positional;
	for (size_t index = 0; index < arguments.size(); ++index)
	{
		const std::string_view argument = arguments[index];
		const auto value = [&]() -> std::string_view
		{
			if (index + 1 >= arguments.size())
				throw UsageError(fmt::format("{} needs a value", argument));
			return arguments[++index];
		};
		if (argument == "--only")
		{
			for (const auto name : std::views::split(value(), ','))
				command.options.only.emplace_back(name.begin(), name.end());
		}
		else if (argument == "--report")
			command.report = std::filesystem::path(value());
		else if (argument == "--quiet")
			command.quiet = true;
		else if (argument == "-h" || argument == "--help")
			command.help = true;
		else if (argument.starts_with("--"))
			throw UsageError(fmt::format("unknown option {}", argument));
		else
			positional.emplace_back(argument);
	}
	if (command.help)
		return command;
	if (positional.empty() || positional.size() > 2)
		throw UsageError("expected INPUT and optional OUTPUT");
	command.options.input = positional[0];
	if (positional.size() == 2)
		command.options.output = positional[1];
	try
	{
		validate_pass_names(command.options.only);
	}
	catch (const OptimizerError& error)
	{
		throw UsageError(error.what());
	}
	return command;
}
}

int main(const int argc, const char* const* argv)
{
	CommandLine command;
	try
	{
		command = parse(std::span(argv + 1, static_cast<size_t>(argc - 1)));
	}
	catch (const UsageError& error)
	{
		fmt::print(stderr, "asset_optimizer: {}\n{}", error.what(), usage());
		return EXIT_USAGE_ERROR;
	}
	if (command.help)
	{
		fmt::print("{}", usage());
		return 0;
	}

	try
	{
		const auto report = optimize(command.options);
		for (const auto& warning : report.warnings)
			fmt::print(stderr, "asset_optimizer: warning: {}\n", warning);
		if (command.report)
		{
			const auto json = report.to_json();
			replace_file(*command.report, std::as_bytes(std::span(json)));
		}
		if (!command.quiet)
			fmt::print("{}", report.to_text());
		return 0;
	}
	catch (const std::exception& error)
	{
		fmt::print(stderr, "asset_optimizer: {}\n", error.what());
		return EXIT_PROCESSING_ERROR;
	}
}
