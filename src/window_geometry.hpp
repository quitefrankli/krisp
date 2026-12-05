#pragma once

#include <filesystem>
#include <optional>
#include <span>

namespace App {
	// Restored (un-maximised) client-area rectangle in screen coordinates.
	struct WindowGeometry
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;
		bool maximized = false;

		bool operator==(const WindowGeometry&) const = default;
	};

	// A monitor's usable desktop area in screen coordinates.
	struct WorkArea
	{
		int x = 0;
		int y = 0;
		int width = 0;
		int height = 0;
	};

	// Returns empty when the file is missing; logs and returns empty when it is unreadable or invalid.
	std::optional<WindowGeometry> load_window_geometry(const std::filesystem::path& path);

	// Logs instead of throwing on failure, as it runs during shutdown.
	void save_window_geometry(const std::filesystem::path& path, const WindowGeometry& geometry);

	// Chooses the initial geometry: the saved geometry kept on a monitor that shows it, otherwise
	// centred on the primary monitor, with the size reduced to fit the chosen work area.
	// work_areas[0] is the primary monitor.
	WindowGeometry resolve_window_geometry(
		const std::optional<WindowGeometry>& saved,
		int default_width,
		int default_height,
		std::span<const WorkArea> work_areas);
}
