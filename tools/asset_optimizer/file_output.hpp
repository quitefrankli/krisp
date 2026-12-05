#pragma once

#include <cstddef>
#include <filesystem>
#include <span>
#include <vector>

namespace AssetOptimizer
{
std::vector<std::byte> read_file(const std::filesystem::path& path);

// Writes to a temporary sibling, then renames it over the target, so a failed
// write never leaves a partial file at the target.
void replace_file(const std::filesystem::path& path, std::span<const std::byte> bytes);
}
