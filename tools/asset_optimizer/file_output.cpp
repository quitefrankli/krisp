#include "file_output.hpp"
#include "optimizer_error.hpp"

#include <fmt/core.h>

#include <fstream>

namespace AssetOptimizer
{
std::vector<std::byte> read_file(const std::filesystem::path& path)
{
	std::ifstream file(path, std::ios::binary | std::ios::ate);
	if (!file)
		throw OptimizerError(fmt::format("cannot open '{}'", path.string()));
	std::vector<std::byte> bytes(static_cast<size_t>(file.tellg()));
	file.seekg(0);
	if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())))
		throw OptimizerError(fmt::format("cannot read '{}'", path.string()));
	return bytes;
}

void replace_file(const std::filesystem::path& path, const std::span<const std::byte> bytes)
{
	auto temporary = path;
	temporary += ".partial";
	{
		std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
		if (!file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()))
			|| !file.flush())
		{
			std::error_code ignored;
			std::filesystem::remove(temporary, ignored);
			throw OptimizerError(fmt::format("cannot write '{}'", path.string()));
		}
	}
	std::error_code error;
	std::filesystem::rename(temporary, path, error);
	if (error)
	{
		std::filesystem::remove(temporary, error);
		throw OptimizerError(fmt::format("cannot replace '{}'", path.string()));
	}
}
}
