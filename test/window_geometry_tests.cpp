#include <window_geometry.hpp>

#include <gtest/gtest.h>

#include <array>
#include <filesystem>
#include <fstream>
#include <string_view>

namespace
{
using App::WindowGeometry;
using App::WorkArea;

class WindowGeometryFileTests : public testing::Test
{
protected:
	void SetUp() override
	{
		std::filesystem::remove_all(directory);
	}

	void TearDown() override
	{
		std::filesystem::remove_all(directory);
	}

	void write(std::string_view contents) const
	{
		std::filesystem::create_directories(directory);
		std::ofstream(path) << contents;
	}

	const std::filesystem::path directory = std::filesystem::temp_directory_path() / "krisp_window_geometry_tests";
	const std::filesystem::path path = directory / "window.yaml";
};

constexpr std::array<WorkArea, 2> dual_monitors{{
	{0, 0, 1920, 1040},
	{1920, 0, 2560, 1400},
}};
}

TEST_F(WindowGeometryFileTests, RoundTripsSavedGeometry)
{
	const WindowGeometry geometry{-120, 45, 1600, 900, true};
	App::save_window_geometry(path, geometry);
	EXPECT_EQ(App::load_window_geometry(path), geometry);
}

TEST_F(WindowGeometryFileTests, MissingFileHasNoGeometry)
{
	EXPECT_FALSE(App::load_window_geometry(path).has_value());
}

TEST_F(WindowGeometryFileTests, InvalidFilesHaveNoGeometry)
{
	for (const std::string_view contents : {
		"x: [unterminated",
		"- 1\n- 2\n",
		"x: 1\ny: 2\nwidth: 800\nmaximized: false\n",
		"x: 1\ny: 2\nwidth: wide\nheight: 600\nmaximized: false\n",
		"x: 1\ny: 2\nwidth: 0\nheight: 600\nmaximized: false\n",
	})
	{
		write(contents);
		EXPECT_FALSE(App::load_window_geometry(path).has_value()) << contents;
	}
}

TEST(WindowGeometryResolveTests, CentresDefaultSizeOnPrimaryWithoutSavedGeometry)
{
	EXPECT_EQ(App::resolve_window_geometry(std::nullopt, 1400, 800, dual_monitors),
		(WindowGeometry{260, 120, 1400, 800, false}));
}

TEST(WindowGeometryResolveTests, KeepsVisibleSavedGeometry)
{
	const WindowGeometry saved{100, 80, 1200, 700, true};
	EXPECT_EQ(App::resolve_window_geometry(saved, 1400, 800, dual_monitors), saved);
}

TEST(WindowGeometryResolveTests, MovesPartlyVisibleWindowInsideItsWorkArea)
{
	const WindowGeometry saved{-1000, 100, 1200, 700, false};
	EXPECT_EQ(App::resolve_window_geometry(saved, 1400, 800, dual_monitors),
		(WindowGeometry{0, 100, 1200, 700, false}));
}

TEST(WindowGeometryResolveTests, CentresWindowFromDisconnectedMonitorOnPrimary)
{
	const WindowGeometry saved{5000, 200, 1200, 700, true};
	EXPECT_EQ(App::resolve_window_geometry(saved, 1400, 800, dual_monitors),
		(WindowGeometry{360, 170, 1200, 700, true}));
}

TEST(WindowGeometryResolveTests, CentresWindowShowingTooLittleOfItself)
{
	const WindowGeometry saved{1880, 1020, 1200, 700, false};
	const std::array<WorkArea, 1> primary{dual_monitors[0]};
	EXPECT_EQ(App::resolve_window_geometry(saved, 1400, 800, primary),
		(WindowGeometry{360, 170, 1200, 700, false}));
}

TEST(WindowGeometryResolveTests, FitsOversizedWindowInsideWorkArea)
{
	const WindowGeometry saved{200, 100, 2400, 1300, false};
	EXPECT_EQ(App::resolve_window_geometry(saved, 1400, 800, std::span(dual_monitors).first(1)),
		(WindowGeometry{0, 0, 1920, 1040, false}));
}

TEST(WindowGeometryResolveTests, KeepsWindowOnMonitorShowingMostOfIt)
{
	const WindowGeometry saved{1800, 300, 1600, 900, false};
	EXPECT_EQ(App::resolve_window_geometry(saved, 1400, 800, dual_monitors),
		(WindowGeometry{1920, 300, 1600, 900, false}));
}
