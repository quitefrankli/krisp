#include "window_geometry.hpp"
#include "utility.hpp"

#include <quill/LogMacros.h>
#include <yaml-cpp/yaml.h>

#include <algorithm>
#include <fstream>
#include <system_error>

namespace
{
// A saved window must show at least this much of itself on one work area, roughly
// enough of its title bar to be grabbed, to keep its position.
constexpr int MIN_VISIBLE_WIDTH = 64;
constexpr int MIN_VISIBLE_HEIGHT = 32;

int overlap(int start_a, int length_a, int start_b, int length_b)
{
	return std::max(0, std::min(start_a + length_a, start_b + length_b) - std::max(start_a, start_b));
}

App::WindowGeometry centred_in(const App::WorkArea& area, int width, int height, bool maximized)
{
	width = std::min(width, area.width);
	height = std::min(height, area.height);
	return {area.x + (area.width - width) / 2, area.y + (area.height - height) / 2, width, height, maximized};
}
}

std::optional<App::WindowGeometry> App::load_window_geometry(const std::filesystem::path& path)
{
	if (!std::filesystem::exists(path))
		return std::nullopt;

	try
	{
		const YAML::Node node = YAML::LoadFile(path.string());
		if (!node.IsMap())
			throw YAML::Exception(YAML::Mark::null_mark(), "expected a map");
		WindowGeometry geometry{
			node["x"].as<int>(),
			node["y"].as<int>(),
			node["width"].as<int>(),
			node["height"].as<int>(),
			node["maximized"].as<bool>()};
		if (geometry.width <= 0 || geometry.height <= 0)
			throw YAML::Exception(YAML::Mark::null_mark(), "width and height must be positive");
		return geometry;
	}
	catch (const YAML::Exception& e)
	{
		LOG_WARNING(Utility::get_logger(), "Ignoring invalid window geometry file '{}': {}", path.string(), e.what());
		return std::nullopt;
	}
}

void App::save_window_geometry(const std::filesystem::path& path, const WindowGeometry& geometry)
{
	YAML::Emitter emitter;
	emitter << YAML::BeginMap
		<< YAML::Key << "x" << YAML::Value << geometry.x
		<< YAML::Key << "y" << YAML::Value << geometry.y
		<< YAML::Key << "width" << YAML::Value << geometry.width
		<< YAML::Key << "height" << YAML::Value << geometry.height
		<< YAML::Key << "maximized" << YAML::Value << geometry.maximized
		<< YAML::EndMap;

	// Write beside the target and rename so an interrupted save keeps the previous file.
	std::error_code error;
	std::filesystem::create_directories(path.parent_path(), error);
	auto temporary = path;
	temporary += ".tmp";
	{
		std::ofstream file(temporary, std::ios::trunc);
		file << emitter.c_str() << '\n';
		if (!file)
		{
			LOG_WARNING(Utility::get_logger(), "Failed to write window geometry file '{}'", temporary.string());
			return;
		}
	}
	std::filesystem::rename(temporary, path, error);
	if (error)
		LOG_WARNING(Utility::get_logger(), "Failed to save window geometry file '{}': {}", path.string(), error.message());
}

App::WindowGeometry App::resolve_window_geometry(
	const std::optional<WindowGeometry>& saved,
	int default_width,
	int default_height,
	std::span<const WorkArea> work_areas)
{
	if (work_areas.empty())
		return saved.value_or(WindowGeometry{0, 0, default_width, default_height, false});
	if (!saved)
		return centred_in(work_areas.front(), default_width, default_height, false);

	const WorkArea* best = nullptr;
	long best_overlap = 0;
	for (const auto& area : work_areas)
	{
		const int overlap_width = overlap(saved->x, saved->width, area.x, area.width);
		const int overlap_height = overlap(saved->y, saved->height, area.y, area.height);
		const long area_overlap = static_cast<long>(overlap_width) * overlap_height;
		if (area_overlap > best_overlap
			&& overlap_width >= std::min(MIN_VISIBLE_WIDTH, saved->width)
			&& overlap_height >= std::min(MIN_VISIBLE_HEIGHT, saved->height))
		{
			best = &area;
			best_overlap = area_overlap;
		}
	}
	if (!best)
		return centred_in(work_areas.front(), saved->width, saved->height, saved->maximized);

	WindowGeometry geometry = *saved;
	geometry.width = std::min(geometry.width, best->width);
	geometry.height = std::min(geometry.height, best->height);
	geometry.x = std::clamp(geometry.x, best->x, best->x + best->width - geometry.width);
	geometry.y = std::clamp(geometry.y, best->y, best->y + best->height - geometry.height);
	return geometry;
}
