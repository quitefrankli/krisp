#include "test_helper.hpp"

#include <camera.hpp>
#include <entity_component_system/ecs.hpp>
#include <serialization/serialization_helpers.hpp>
#include <serialization/serializer.hpp>

#include <gtest/gtest.h>
#include <glm/gtx/string_cast.hpp>
#include <fmt/core.h>
#include <limits>
#include <stdexcept>


class CameraTests : public testing::Test
{
public:
	static Object& register_object(ECS& ecs, Object& object)
	{
		ecs.add_object(object);
		return object;
	}

    CameraTests() : camera(
		ecs,
		Listener(),
		1.0f,
		register_object(ecs, focus),
		register_object(ecs, upvector))
    {
		camera.look_at(Maths::zero_vec, {0.0f, 0.0f, -2.0f});
		camera.update_tracker();
    }

	ECS ecs;
	Object focus;
	Object upvector;
	Camera camera;
};

TEST_F(CameraTests, lookat)
{
	glm::vec3 object = { 1.0f, 0.0f, 0.0f };
	camera.look_at(Maths::zero_vec, { 0.0f, 0.0f, -2.0f });
	glm::vec3 apparent_object_location = glm::vec3(camera.get_view() * glm::vec4(object, 1.0f));
	ASSERT_TRUE(glm_equal(apparent_object_location, {1.0f, 0.0f, 2.0f}));

	camera.look_at(object, { 0.0f, 0.0f, -2.0f });
	apparent_object_location = glm::vec3(camera.get_view() * glm::vec4(object, 1.0f));
	ASSERT_TRUE(glm_equal(apparent_object_location, {0.0f, 0.0f, Maths::sqrtf(5.0f)}));

	object = { 1.0f, 1.0f, 0.0f };
	camera.look_at({1.0f, 0.0f, -1.0f}, {-1.0f, 0.0f, 1.0f});
	apparent_object_location = glm::vec3(camera.get_view() * glm::vec4(object, 1.0f));
	ASSERT_TRUE(glm_equal(apparent_object_location, {-Maths::sqrtf(2.0f)/2.0f, 1.0f, 1.5f * Maths::sqrtf(2.0f)}));
}

TEST_F(CameraTests, camera_panning)
{
	// -1.0f, 1.0f == top-left corner
	// 1.0f, -1.0f == bot-right corner
	glm::vec2 start = { 0.0f, 0.0f };
	glm::vec2 end = { 1.0f, 0.0f };
	glm::vec2 delta = end - start;
	
	glm::vec3 object = Maths::zero_vec;
	glm::vec3 object2 = { 1.0f, 1.0f, 1.0f };
	glm::vec3 apparent_object = camera.get_view() * glm::vec4(object, 1.0f);
	ASSERT_TRUE(glm_equal(apparent_object, {0.0f, 0.0f, 2.0f}));

	camera.pan(delta, glm::length(delta));
	camera.update_tracker();
	apparent_object = camera.get_view() * glm::vec4(object, 1.0f);
	// Camera and focus translate together, preserving their relative transform.
	ASSERT_TRUE(glm_equal(apparent_object, {-0.4f, 0.0f, 2.0f}));

	delta = glm::vec2{ 0.0f, 0.5f } - start;
	camera.pan(delta, glm::length(delta));
	camera.update_tracker();
	apparent_object = camera.get_view() * glm::vec4(object, 1.0f);
	ASSERT_TRUE(glm_equal(apparent_object, {-0.4f, -0.2f, 2.0f}));
	apparent_object = camera.get_view() * glm::vec4(object2, 1.0f);
	ASSERT_TRUE(glm_equal(apparent_object, {0.6f, 0.8f, 3.0f}));
}

TEST_F(CameraTests, panning_after_orbit_preserves_view_direction)
{
	camera.rotate_camera({ 0.03f, -0.02f }, 0.1f);
	const glm::vec3 direction_before_pan = glm::normalize(camera.get_focus() - camera.get_position());
	const float focal_length_before_pan = camera.get_focal_length();

	// Match keyboard panning by moving along a camera-relative axis.
	const glm::vec3 keyboard_pan = camera.get_rotation() * Maths::right_vec;
	camera.pan(keyboard_pan, 0.5f);

	const glm::vec3 direction_after_pan = glm::normalize(camera.get_focus() - camera.get_position());
	EXPECT_TRUE(glm_equal(direction_after_pan, direction_before_pan));
	EXPECT_NEAR(camera.get_focal_length(), focal_length_before_pan, 0.001f);
}

TEST_F(CameraTests, following_can_frame_target_to_the_left_with_a_horizontal_focus_offset)
{
	Object target;
	ecs.add_object(target);
	ecs.transforms().set_position(target.get_id(), { 4.0f, 2.0f, 3.0f });

	camera.follow(target, { 0.0f, 1.0f, 0.0f }, 1.25f);

	EXPECT_TRUE(glm_equal(camera.get_focus(), { 5.25f, 3.0f, 3.0f }));
	const glm::vec3 target_in_camera_space = camera.get_view() * glm::vec4(ecs.transforms().get_position(target.get_id()), 1.0f);
	EXPECT_NEAR(target_in_camera_space.x, -1.25f, 0.001f);
}

TEST_F(CameraTests, horizontal_follow_framing_remains_camera_relative_after_orbiting)
{
	Object target;
	ecs.add_object(target);
	ecs.transforms().set_position(target.get_id(), { 4.0f, 2.0f, 3.0f });
	camera.follow(target, { 0.0f, 1.0f, 0.0f }, 1.25f);

	camera.rotate_camera({ 0.03f, -0.02f }, 0.1f);
	const glm::vec3 camera_right = ecs.transforms().get_rotation(camera.focus_obj->get_id()) * Maths::right_vec;
	camera.update_follow();

	EXPECT_TRUE(glm_equal(camera.get_focus(), ecs.transforms().get_position(target.get_id()) + glm::vec3(0.0f, 1.0f, 0.0f) + camera_right * 1.25f));
	const glm::vec3 target_in_camera_space = camera.get_view() * glm::vec4(ecs.transforms().get_position(target.get_id()), 1.0f);
	EXPECT_NEAR(target_in_camera_space.x, -1.25f, 0.001f);
}

TEST_F(CameraTests, follow_position_constraint_changes_rendered_position_without_changing_desired_zoom)
{
	Object target;
	ecs.add_object(target);
	camera.follow(target, Maths::zero_vec);
	camera.set_follow_position_constraint([](const glm::vec3& focus, const glm::vec3& desired)
	{
		const glm::vec3 offset = desired - focus;
		return focus + glm::normalize(offset) * glm::min(glm::length(offset), 1.0f);
	});

	EXPECT_TRUE(glm_equal(camera.get_position(), { 0.0f, 0.0f, -1.0f }));
	EXPECT_TRUE(glm_equal(camera.get_desired_position(), { 0.0f, 0.0f, -2.0f }));
	EXPECT_NEAR(camera.get_focal_length(), 2.0f, 0.001f);

	camera.zoom_in(1.0f);
	EXPECT_NEAR(camera.get_focal_length(), 1.6f, 0.001f);
	EXPECT_NEAR(glm::distance(camera.get_position(), camera.get_focus()), 1.0f, 0.001f);
	EXPECT_NEAR(glm::distance(camera.get_desired_position(), camera.get_focus()), 1.6f, 0.001f);

	ecs.transforms().set_position(target.get_id(), { 2.0f, 0.0f, 0.0f });
	camera.update_follow();
	EXPECT_NEAR(glm::distance(camera.get_position(), camera.get_focus()), 1.0f, 0.001f);
	EXPECT_NEAR(glm::distance(camera.get_desired_position(), camera.get_focus()), 1.6f, 0.001f);
}

TEST_F(CameraTests, off_axis_follow_position_constraint_preserves_camera_orientation)
{
	Object target;
	ecs.add_object(target);
	camera.follow(target, Maths::zero_vec);
	camera.set_follow_position_constraint([](const glm::vec3&, const glm::vec3& desired)
	{
		return desired + glm::vec3(1.0f, 0.0f, 0.0f);
	});

	EXPECT_TRUE(glm_equal(camera.get_position(), { 1.0f, 0.0f, -2.0f }));
	const auto centre_ray = camera.get_ray({ 0.0f, 0.0f });
	EXPECT_TRUE(glm_equal(centre_ray.origin, camera.get_position()));
	EXPECT_TRUE(glm_equal(centre_ray.direction, Maths::forward_vec));
}

TEST_F(CameraTests, follow_position_constraint_clears_and_survives_stopping_follow)
{
	Object target;
	ecs.add_object(target);
	camera.follow(target, Maths::zero_vec);
	camera.set_follow_position_constraint([](const glm::vec3& focus, const glm::vec3& desired)
	{
		return focus + glm::normalize(desired - focus);
	});
	EXPECT_NEAR(glm::distance(camera.get_position(), camera.get_focus()), 1.0f, 0.001f);

	camera.stop_follow();
	EXPECT_TRUE(glm_equal(camera.get_position(), camera.get_desired_position()));

	camera.follow(target, Maths::zero_vec);
	EXPECT_NEAR(glm::distance(camera.get_position(), camera.get_focus()), 1.0f, 0.001f);

	camera.clear_follow_position_constraint();
	EXPECT_TRUE(glm_equal(camera.get_position(), camera.get_desired_position()));
}

TEST_F(CameraTests, follow_position_constraint_must_return_a_finite_position)
{
	Object target;
	ecs.add_object(target);
	camera.follow(target, Maths::zero_vec);
	EXPECT_THROW(camera.set_follow_position_constraint([](const glm::vec3&, const glm::vec3&)
	{
		return glm::vec3(std::numeric_limits<float>::infinity());
	}), std::invalid_argument);
	EXPECT_TRUE(glm_equal(camera.get_position(), camera.get_desired_position()));
}

TEST_F(CameraTests, camera_serialization_keeps_the_desired_position)
{
	Object target;
	ecs.add_object(target);
	camera.follow(target, Maths::zero_vec);
	camera.set_follow_position_constraint([](const glm::vec3& focus, const glm::vec3& desired)
	{
		return focus + glm::normalize(desired - focus);
	});

	Serializer serializer;
	camera.serialize(serializer);
	const auto saved = Deserializer::parse(serializer.emit());
	EXPECT_TRUE(glm_equal(
		Serialization::read_vec3(saved, "position"),
		camera.get_desired_position()));
	EXPECT_FALSE(glm_equal(
		Serialization::read_vec3(saved, "position"),
		camera.get_position()));
}

TEST_F(CameraTests, zoom_limits_are_configurable_and_enforced)
{
	EXPECT_TRUE(glm_equal(camera.get_zoom_limits(), { 1.0f, 100.0f }));
	camera.set_zoom_limits(0.25f, 6.0f);
	EXPECT_TRUE(glm_equal(camera.get_zoom_limits(), { 0.25f, 6.0f }));

	camera.zoom_in(100.0f);
	EXPECT_NEAR(camera.get_focal_length(), 0.25f, 0.001f);
	camera.zoom_in(-1000.0f);
	EXPECT_NEAR(camera.get_focal_length(), 6.0f, 0.001f);
}

TEST_F(CameraTests, zoom_limits_must_be_finite_positive_and_ordered)
{
	EXPECT_THROW(camera.set_zoom_limits(0.0f, 6.0f), std::invalid_argument);
	EXPECT_THROW(camera.set_zoom_limits(2.0f, 2.0f), std::invalid_argument);
	EXPECT_THROW(camera.set_zoom_limits(6.0f, 2.0f), std::invalid_argument);
	EXPECT_THROW(camera.set_zoom_limits(1.0f, std::numeric_limits<float>::infinity()), std::invalid_argument);
}

TEST_F(CameraTests, camera_ray_cast)
{
	auto ray = camera.get_ray({ 0.0f, 0.0f });
	ASSERT_TRUE(glm_equal(ray.origin, { 0.0f, 0.0f, -2.0f }));
	ASSERT_TRUE(glm_equal(ray.direction, Maths::forward_vec));

	ray = camera.get_ray( { -1.0f, 0.0f });
	ASSERT_TRUE(glm_equal(ray.origin, { 0.0f, 0.0f, -2.0f }));
	ASSERT_TRUE(glm_equal(ray.direction, { -0.382683f, 0.000000f, 0.923880f }));

	ray = camera.get_ray( { 1.0f, 0.0f });
	ASSERT_TRUE(glm_equal(ray.origin, { 0.0f, 0.0f, -2.0f }));
	ASSERT_TRUE(glm_equal(ray.direction, { 0.382683f, 0.000000f, 0.923880f }));

	ray = camera.get_ray( { 0.0f, -1.0f });
	ASSERT_TRUE(glm_equal(ray.origin, { 0.0f, 0.0f, -2.0f }));
	ASSERT_TRUE(glm_equal(ray.direction, { 0.000000f, -0.382683f, 0.923880f }));

	ray = camera.get_ray( { 0.0f, 1.0f });
	ASSERT_TRUE(glm_equal(ray.origin, { 0.0f, 0.0f, -2.0f }));
	ASSERT_TRUE(glm_equal(ray.direction, { 0.000000f, 0.382683f, 0.923880f }));
}

TEST_F(CameraTests, orbit_rotation_remains_roll_free)
{
	camera.rotate_camera({ 0.03f, -0.02f }, 0.1f);
	camera.rotate_camera({ -0.01f, 0.04f }, 0.1f);

	const glm::vec3 direction = glm::normalize(camera.get_focus() - camera.get_position());
	const glm::vec3 expected_up = glm::normalize(
		Maths::up_vec - glm::dot(Maths::up_vec, direction) * direction);
	const glm::vec3 camera_up = ecs.transforms().get_rotation(camera.focus_obj->get_id()) * Maths::up_vec;

	EXPECT_TRUE(glm_equal(camera_up, expected_up));
	EXPECT_NEAR(glm::dot(ecs.transforms().get_rotation(camera.focus_obj->get_id()) * Maths::right_vec, Maths::up_vec), 0.0f, 0.00001f);
}

TEST_F(CameraTests, pitch_is_clamped_before_world_up_becomes_singular)
{
	camera.rotate_camera({ 0.0f, -10.0f }, 1.0f);

	const glm::vec3 direction = glm::normalize(camera.get_focus() - camera.get_position());
	EXPECT_LT(std::abs(glm::dot(direction, Maths::up_vec)), 1.0f);
	EXPECT_TRUE(std::isfinite(camera.get_view()[0][0]));
}

TEST_F(CameraTests, orthographic_camera_rays_start_on_the_corresponding_near_plane_point)
{
	camera.toggle_projection();

	const auto centre_ray = camera.get_ray({ 0.0f, 0.0f });
	ASSERT_TRUE(glm_equal(centre_ray.origin, { 0.0f, 0.0f, -1.9f }));
	ASSERT_TRUE(glm_equal(centre_ray.direction, Maths::forward_vec));

	const auto right_ray = camera.get_ray({ 1.0f, 0.0f });
	ASSERT_TRUE(glm_equal(right_ray.origin, { 1.0f, 0.0f, -1.9f }));
	ASSERT_TRUE(glm_equal(right_ray.direction, Maths::forward_vec));
}

TEST_F(CameraTests, changing_aspect_ratio_preserves_perspective_vertical_field_of_view_and_picking)
{
	const auto top_ray_before = camera.get_ray({ 0.0f, 1.0f });
	const auto right_ray_before = camera.get_ray({ 1.0f, 0.0f });
	const auto projection_before = camera.get_projection();

	camera.set_aspect_ratio(2.0f);

	const auto projection_after = camera.get_projection();
	EXPECT_NEAR(projection_after[1][1], projection_before[1][1], 0.00001f);
	EXPECT_NEAR(projection_after[0][0], projection_before[0][0] * 0.5f, 0.00001f);
	EXPECT_TRUE(glm_equal(camera.get_ray({ 0.0f, 1.0f }).direction, top_ray_before.direction));
	EXPECT_FALSE(glm_equal(camera.get_ray({ 1.0f, 0.0f }).direction, right_ray_before.direction));
}

TEST_F(CameraTests, changing_aspect_ratio_preserves_zoomed_orthographic_vertical_span_and_picking)
{
	camera.toggle_projection();
	camera.zoom_in(1.0f);
	const auto top_ray_before = camera.get_ray({ 0.0f, 1.0f });
	const auto right_ray_before = camera.get_ray({ 1.0f, 0.0f });
	const auto projection_before = camera.get_projection();

	camera.set_aspect_ratio(2.0f);

	const auto projection_after = camera.get_projection();
	EXPECT_NEAR(projection_after[1][1], projection_before[1][1], 0.00001f);
	EXPECT_NEAR(projection_after[0][0], projection_before[0][0] * 0.5f, 0.00001f);
	EXPECT_TRUE(glm_equal(camera.get_ray({ 0.0f, 1.0f }).origin, top_ray_before.origin));
	EXPECT_FALSE(glm_equal(camera.get_ray({ 1.0f, 0.0f }).origin, right_ray_before.origin));
}

TEST_F(CameraTests, aspect_ratio_must_be_finite_and_positive)
{
	const auto projection_before = camera.get_projection();
	for (const float invalid_ratio : {
		0.0f,
		-1.0f,
		std::numeric_limits<float>::infinity(),
		std::numeric_limits<float>::quiet_NaN()})
	{
		EXPECT_THROW(camera.set_aspect_ratio(invalid_ratio), std::invalid_argument);
		EXPECT_TRUE(glm_equal(camera.get_projection(), projection_before));
	}
}
