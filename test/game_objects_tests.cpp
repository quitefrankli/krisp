#include "game_objects/player_character.hpp"
#include "game_objects/character.hpp"
#include "test_helper.hpp"
#include "camera.hpp"
#include "entity_component_system/ecs.hpp"
#include "renderable/mesh_factory.hpp"

#include <GLFW/glfw3.h>

#include <gtest/gtest.h>

#include <array>

TEST(player_character_tests, maps_resolved_input_to_all_walking_directions)
{
	using Direction = PlayerLocomotionDirection;
	EXPECT_EQ(PlayerCharacter::locomotion_direction(false, false, false, false), Direction::IDLE);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(true, false, false, false), Direction::FORWARD);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(false, true, false, false), Direction::BACKWARD);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(false, false, true, false), Direction::RIGHT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(false, false, false, true), Direction::LEFT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(true, false, true, false), Direction::FORWARD_RIGHT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(true, false, false, true), Direction::FORWARD_LEFT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(false, true, true, false), Direction::BACKWARD_RIGHT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(false, true, false, true), Direction::BACKWARD_LEFT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(true, true, true, false), Direction::RIGHT);
	EXPECT_EQ(PlayerCharacter::locomotion_direction(true, false, true, true), Direction::FORWARD);
}

TEST(player_character_tests, camera_relative_input_is_normalized)
{
	const glm::vec3 direction = PlayerCharacter::movement_direction(
		true, false, true, false, Maths::forward_vec, Maths::right_vec);
	EXPECT_NEAR(glm::length(direction), 1.0f, 0.0001f);
	EXPECT_NEAR(direction.x, 0.7071067f, 0.0001f);
	EXPECT_NEAR(direction.z, 0.7071067f, 0.0001f);
}

TEST(player_character_tests, opposite_input_cancels_movement)
{
	const glm::vec3 direction = PlayerCharacter::movement_direction(
		true, true, false, false, Maths::forward_vec, Maths::right_vec);
	EXPECT_EQ(direction, Maths::zero_vec);
}

TEST(player_character_tests, input_is_projected_onto_the_horizontal_camera_plane)
{
	const glm::vec3 direction = PlayerCharacter::movement_direction(
		true, false, false, false,
		glm::normalize(glm::vec3(0.0f, 1.0f, 1.0f)), Maths::right_vec);
	EXPECT_TRUE(glm_equal(direction, Maths::forward_vec));
}

TEST(character_tests, looping_animation_is_retained_until_the_clip_changes)
{
	ECS ecs;
	Bone root;
	root.name = "Root";
	root.original_transform = root.relative_transform;
	const SkeletonID skeleton = ecs.skeletons().add_skeleton({ root });
	const auto rig = make_skeletal_rig_signature(ecs.skeletons().get_skeletal_component(skeleton).get_bones());
	const AnimationID idle = ecs.animations().add_skeletal_animation("Idle", { BoneAnimation{} }, rig);
	const AnimationID walk = ecs.animations().add_skeletal_animation("Walk", { BoneAnimation{} }, rig);
	Character character;
	ecs.add_object(character);

	character.play_looping_animation(ecs, skeleton, idle, 0.0f);
	character.play_looping_animation(ecs, skeleton, idle, 0.0f);
	EXPECT_EQ(character.get_active_animation(), idle);
	character.play_looping_animation(ecs, skeleton, walk, 0.0f);
	EXPECT_EQ(character.get_active_animation(), walk);

	ecs.remove_object(character.get_id());
}

TEST(player_character_tests, player_moves_at_configured_speed_and_changes_state)
{
	ECS ecs;
	PlayerDefinition definition;
	definition.movement_speed = 2.0f;
	PlayerCharacter player(definition);
	ecs.add_object(player);

	Object camera_focus;
	Object camera_upvector;
	ecs.add_object(camera_focus);
	ecs.add_object(camera_upvector);
	Camera camera(ecs, Listener{}, 1.0f, camera_focus, camera_upvector);
	camera.look_at(Maths::forward_vec, glm::vec3(0.0f, 0.0f, -2.0f));
	Keyboard keyboard;
	keyboard.update_key({ GLFW_KEY_W, EKeyModifier::NONE, EInputAction::PRESS });
	player.pre_update(keyboard, camera, ecs, 0.5f);

	EXPECT_TRUE(player.is_moving());
	EXPECT_TRUE(glm_equal(ecs.transforms().get_position(player.get_id()), Maths::forward_vec));
	keyboard.update_key({ GLFW_KEY_W, EKeyModifier::NONE, EInputAction::RELEASE });
	player.pre_update(keyboard, camera, ecs, 0.5f);
	EXPECT_FALSE(player.is_moving());
	EXPECT_TRUE(glm_equal(ecs.transforms().get_position(player.get_id()), Maths::forward_vec));

	ecs.remove_object(player.get_id());
}

TEST(player_character_tests, disabled_locomotion_stops_input_and_reenables_current_input)
{
	ECS ecs;
	PlayerDefinition definition;
	definition.movement_speed = 2.0f;
	PlayerCharacter player(definition);
	ecs.add_object(player);

	Object camera_focus;
	Object camera_upvector;
	ecs.add_object(camera_focus);
	ecs.add_object(camera_upvector);
	Camera camera(ecs, Listener{}, 1.0f, camera_focus, camera_upvector);
	camera.look_at(Maths::right_vec, Maths::zero_vec);
	EXPECT_TRUE(player.is_locomotion_enabled());
	Keyboard keyboard;
	keyboard.update_key({ GLFW_KEY_W, EKeyModifier::NONE, EInputAction::PRESS });
	player.pre_update(keyboard, camera, ecs, 0.5f);
	ASSERT_TRUE(player.is_moving());
	const auto position_before_disable = ecs.transforms().get_position(player.get_id());
	const auto rotation_before_disable = ecs.transforms().get_rotation(player.get_id());

	player.request_jump();
	player.set_locomotion_enabled(false);
	EXPECT_FALSE(player.is_locomotion_enabled());
	EXPECT_FALSE(player.is_moving());
	player.request_jump();
	player.pre_update(keyboard, camera, ecs, 0.5f);

	EXPECT_FALSE(player.is_moving());
	EXPECT_TRUE(glm_equal(ecs.transforms().get_position(player.get_id()), position_before_disable));
	EXPECT_TRUE(glm_equal(ecs.transforms().get_rotation(player.get_id()), rotation_before_disable));

	player.set_locomotion_enabled(true);
	EXPECT_TRUE(player.is_locomotion_enabled());
	player.pre_update(keyboard, camera, ecs, 0.5f);
	EXPECT_TRUE(player.is_moving());
	EXPECT_TRUE(glm_equal(ecs.transforms().get_position(player.get_id()),
		position_before_disable + Maths::right_vec));

	ecs.remove_object(player.get_id());
}

TEST(player_character_tests, disabled_locomotion_clears_pending_and_ignores_jump_requests)
{
	ECS ecs;
	Object floor;
	ecs.add_object(floor);
	ecs.physics().add_rigid_body(floor.get_id(), RigidBodyDefinition{
		.shape = TriangleMeshPhysicsShape{
			.vertices = {
				{ -4.0f, 0.0f, -4.0f }, { -4.0f, 0.0f, 4.0f },
				{ 4.0f, 0.0f, 4.0f }, { 4.0f, 0.0f, -4.0f },
			},
			.indices = { 0, 1, 2, 0, 2, 3 },
		},
	});
	PlayerCharacter player(PlayerDefinition{});
	ecs.add_object(player);
	ecs.physics().add_character_controller(player.get_id(), CharacterControllerDefinition{
		.radius = 0.35f,
		.height = 1.9f,
		.max_slope_angle = glm::radians(45.0f),
		.step_height = 0.3f,
		.ground_snap_distance = 0.1f,
	});
	ecs.process(1.0f / 60.0f);
	ASSERT_TRUE(ecs.physics().is_character_grounded(player.get_id()));

	Object camera_focus;
	Object camera_upvector;
	ecs.add_object(camera_focus);
	ecs.add_object(camera_upvector);
	Camera camera(ecs, Listener{}, 1.0f, camera_focus, camera_upvector);
	Keyboard keyboard;
	player.request_jump();
	player.set_locomotion_enabled(false);
	player.pre_update(keyboard, camera, ecs, 1.0f / 60.0f);
	ecs.process(1.0f / 60.0f);
	player.request_jump();
	player.pre_update(keyboard, camera, ecs, 1.0f / 60.0f);
	ecs.process(1.0f / 60.0f);
	EXPECT_TRUE(ecs.physics().is_character_grounded(player.get_id()));
	EXPECT_NEAR(ecs.transforms().get_position(player.get_id()).y, 0.0f, 0.05f);

	player.set_locomotion_enabled(true);
	player.pre_update(keyboard, camera, ecs, 1.0f / 60.0f);
	ecs.process(1.0f / 60.0f);
	EXPECT_TRUE(ecs.physics().is_character_grounded(player.get_id()));
	EXPECT_NEAR(ecs.transforms().get_position(player.get_id()).y, 0.0f, 0.05f);

	ecs.remove_object(player.get_id());
	ecs.remove_object(floor.get_id());
}

TEST(player_character_tests, disabled_locomotion_preserves_actions_and_physics)
{
	ECS ecs;
	PlayerCharacter player(PlayerDefinition{});
	ecs.add_object(player);
	ecs.transforms().set_position(player.get_id(), { 0.0f, 5.0f, 0.0f });
	ecs.physics().add_character_controller(player.get_id());
	Bone root;
	root.name = "Root";
	root.original_transform = root.relative_transform;
	const SkeletonID skeleton = ecs.skeletons().add_skeleton({ root });
	const auto rig = make_skeletal_rig_signature(ecs.skeletons().get_skeletal_component(skeleton).get_bones());
	BoneAnimation action_clip;
	action_clip.animation_start_secs = 0.0f;
	action_clip.animation_end_secs = 1.0f;
	action_clip.translation_track.keys = {
		{ 0.0f, glm::vec3(0.0f) }, { 1.0f, glm::vec3(0.0f) },
	};
	const AnimationID action = ecs.animations().add_skeletal_animation(
		"NeutralAction", { action_clip }, rig);
	player.configure_locomotion(skeleton, PlayerLocomotionAnimations{
		.idle = action,
		.walk_backward = action,
		.walk_backward_left = action,
		.walk_backward_right = action,
		.walk_forward = action,
		.walk_forward_left = action,
		.walk_forward_right = action,
		.walk_left = action,
		.walk_right = action,
	});

	Object camera_focus;
	Object camera_upvector;
	ecs.add_object(camera_focus);
	ecs.add_object(camera_upvector);
	Camera camera(ecs, Listener{}, 1.0f, camera_focus, camera_upvector);
	Keyboard keyboard;
	player.set_locomotion_enabled(false);
	ASSERT_TRUE(player.play_action_animation(ecs, action));
	player.pre_update(keyboard, camera, ecs, 0.1f);
	auto playback = ecs.animations().get_animation_playback(skeleton);
	ASSERT_TRUE(playback);
	EXPECT_EQ(playback->animation_id, action);
	EXPECT_FALSE(playback->looping);

	const float height_before_physics = ecs.transforms().get_position(player.get_id()).y;
	ecs.process(0.1f);
	EXPECT_LT(ecs.transforms().get_position(player.get_id()).y, height_before_physics);
	EXPECT_LT(ecs.physics().get_character_velocity(player.get_id()).y, 0.0f);
	playback = ecs.animations().get_animation_playback(skeleton);
	ASSERT_TRUE(playback);
	EXPECT_EQ(playback->animation_id, action);

	ecs.remove_object(player.get_id());
}

TEST(player_character_tests, configured_locomotion_plays_idle_and_camera_relative_walk_clips)
{
	ECS ecs;
	Bone root;
	root.name = "Root";
	root.original_transform = root.relative_transform;
	const SkeletonID skeleton = ecs.skeletons().add_skeleton({ root });
	const auto rig = make_skeletal_rig_signature(ecs.skeletons().get_skeletal_component(skeleton).get_bones());
	const auto clip = [&ecs, &rig](const char* name)
	{
		return ecs.animations().add_skeletal_animation(name, { BoneAnimation{} }, rig);
	};
	PlayerLocomotionAnimations animations{
		.idle = clip("idle"),
		.walk_backward = clip("walkbackward"),
		.walk_backward_left = clip("walkbackwardleft"),
		.walk_backward_right = clip("walkbackwardright"),
		.walk_forward = clip("walkforward"),
		.walk_forward_left = clip("walkforwardleft"),
		.walk_forward_right = clip("walkforwardright"),
		.walk_left = clip("walkleft"),
		.walk_right = clip("walkright"),
	};
	PlayerCharacter player(PlayerDefinition{});
	ecs.add_object(player);
	player.configure_locomotion(skeleton, animations);

	Object camera_focus;
	Object camera_upvector;
	ecs.add_object(camera_focus);
	ecs.add_object(camera_upvector);
	Camera camera(ecs, Listener{}, 1.0f, camera_focus, camera_upvector);
	camera.look_at(Maths::forward_vec, glm::vec3(0.0f, 0.0f, -2.0f));
	Keyboard keyboard;
	player.pre_update(keyboard, camera, ecs, 0.01f);
	EXPECT_EQ(player.get_active_animation(), animations.idle);

	keyboard.update_key({ GLFW_KEY_W, EKeyModifier::NONE, EInputAction::PRESS });
	keyboard.update_key({ GLFW_KEY_D, EKeyModifier::NONE, EInputAction::PRESS });
	player.pre_update(keyboard, camera, ecs, 0.01f);
	EXPECT_EQ(player.get_active_animation(), animations.walk_forward_right);
	EXPECT_TRUE(glm_equal(ecs.transforms().get_rotation(player.get_id()) * Maths::forward_vec, Maths::forward_vec));

	ecs.remove_object(player.get_id());
}

TEST(player_character_tests, one_shot_action_overrides_then_returns_to_locomotion)
{
	ECS ecs;
	Bone root;
	root.name = "Root";
	root.original_transform = root.relative_transform;
	const SkeletonID skeleton = ecs.skeletons().add_skeleton({ root });
	const auto rig = make_skeletal_rig_signature(
		ecs.skeletons().get_skeletal_component(skeleton).get_bones());
	const auto clip = [&ecs, &rig](const char* name)
	{
		return ecs.animations().add_skeletal_animation(name, { BoneAnimation{} }, rig);
	};
	PlayerLocomotionAnimations animations{
		.idle = clip("idle"),
		.walk_backward = clip("walkbackward"),
		.walk_backward_left = clip("walkbackwardleft"),
		.walk_backward_right = clip("walkbackwardright"),
		.walk_forward = clip("walkforward"),
		.walk_forward_left = clip("walkforwardleft"),
		.walk_forward_right = clip("walkforwardright"),
		.walk_left = clip("walkleft"),
		.walk_right = clip("walkright"),
	};
	const AnimationID attack = clip("attack");
	PlayerCharacter player(PlayerDefinition{});
	ecs.add_object(player);
	player.configure_locomotion(skeleton, animations);
	Object camera_focus;
	Object camera_upvector;
	ecs.add_object(camera_focus);
	ecs.add_object(camera_upvector);
	Camera camera(ecs, Listener{}, 1.0f, camera_focus, camera_upvector);
	camera.look_at(Maths::forward_vec, glm::vec3(0.0f, 0.0f, -2.0f));
	Keyboard keyboard;
	player.pre_update(keyboard, camera, ecs, 0.01f);

	ASSERT_TRUE(player.play_action_animation(ecs, attack));
	player.pre_update(keyboard, camera, ecs, 0.01f);
	ASSERT_TRUE(ecs.animations().get_animation_playback(skeleton));
	EXPECT_EQ(ecs.animations().get_animation_playback(skeleton)->animation_id, attack);
	EXPECT_FALSE(ecs.animations().get_animation_playback(skeleton)->looping);

	ecs.process(0.01f);
	player.pre_update(keyboard, camera, ecs, 0.01f);
	ASSERT_TRUE(ecs.animations().get_animation_playback(skeleton));
	EXPECT_EQ(ecs.animations().get_animation_playback(skeleton)->animation_id, animations.idle);
	EXPECT_TRUE(ecs.animations().get_animation_playback(skeleton)->looping);

	ecs.remove_object(player.get_id());
}

namespace {
void add_query_box(ECS& ecs, const EntityID id)
{
	ecs.physics().add_rigid_body(id, RigidBodyDefinition{ .participation = PhysicsParticipation::QueryOnly });
}
}

TEST(gameplay_collision_tests, raycast_returns_nearest_hit_and_honours_exclusion)
{
	ECS ecs;
	Object near_object;
	Object far_object;
	ecs.add_object(near_object);
	ecs.add_object(far_object);
	ecs.transforms().set_position(near_object.get_id(), { 0.0f, 0.0f, 2.0f });
	ecs.transforms().set_position(far_object.get_id(), { 0.0f, 0.0f, 5.0f });
	add_query_box(ecs, near_object.get_id());
	add_query_box(ecs, far_object.get_id());

	const Maths::Ray ray(Maths::zero_vec, Maths::forward_vec);
	EXPECT_EQ(ecs.physics().raycast(ray).id, near_object.get_id());
	EXPECT_EQ(ecs.physics().raycast(ray, near_object.get_id()).id, far_object.get_id());

	ecs.remove_object(near_object.get_id());
	ecs.remove_object(far_object.get_id());
}

TEST(gameplay_collision_tests, candidate_raycast_only_considers_supplied_entities)
{
	ECS ecs;
	Object excluded_near;
	Object included_near;
	Object included_far;
	for (Object* object : { &excluded_near, &included_near, &included_far })
	{
		ecs.add_object(*object);
		add_query_box(ecs, object->get_id());
	}
	ecs.transforms().set_position(excluded_near.get_id(), { 0.0f, 0.0f, 1.0f });
	ecs.transforms().set_position(included_near.get_id(), { 0.0f, 0.0f, 3.0f });
	ecs.transforms().set_position(included_far.get_id(), { 0.0f, 0.0f, 6.0f });

	const std::array candidates = { included_far.get_id(), included_near.get_id() };
	const auto hit = ecs.physics().raycast(Maths::Ray(Maths::zero_vec, Maths::forward_vec), candidates);
	ASSERT_TRUE(hit.bCollided);
	EXPECT_EQ(hit.id, included_near.get_id());
}

TEST(gameplay_collision_tests, mesh_query_bodies_follow_the_entity_scale)
{
	ECS ecs;
	Object object;
	ecs.add_object(object);
	ecs.renderables().add_renderable(
		Renderable::make_default(ecs, ecs.meshes().add(MeshFactory::cube(MeshFactory::EVertexType::COLOR))),
		object.get_id());
	ecs.transforms().set_position(object.get_id(), { 0.0f, 0.0f, 10.0f });
	ecs.add_mesh_query_body(object.get_id());
	const Maths::Ray ray(Maths::zero_vec, Maths::forward_vec);
	const std::array candidates = { object.get_id() };

	auto hit = ecs.physics().raycast(ray, candidates);
	ASSERT_TRUE(hit.bCollided);
	EXPECT_NEAR(hit.intersection.z, 9.5f, 1e-3f);

	ecs.transforms().set_scale(object.get_id(), glm::vec3(4.0f));
	ecs.process(0.0f);
	hit = ecs.physics().raycast(ray, candidates);
	ASSERT_TRUE(hit.bCollided);
	EXPECT_NEAR(hit.intersection.z, 8.0f, 1e-3f);
	EXPECT_NEAR(ecs.physics().raycast(ray).intersection.z, 8.0f, 1e-3f);
}

TEST(skeletal_component_tests, model_space_transforms_compose_parent_hierarchy)
{
	Bone root;
	root.name = "Root";
	root.relative_transform.set_pos({ 1.0f, 0.0f, 0.0f });
	Bone child;
	child.name = "Child";
	child.parent_node = 0;
	child.relative_transform.set_pos({ 0.0f, 2.0f, 0.0f });
	SkeletalComponent component({ root, child });

	const auto transforms = component.get_model_space_bone_transforms();
	ASSERT_EQ(transforms.size(), 2u);
	EXPECT_TRUE(glm_equal(glm::vec3(transforms[0][3]), glm::vec3(1.0f, 0.0f, 0.0f)));
	EXPECT_TRUE(glm_equal(glm::vec3(transforms[1][3]), glm::vec3(1.0f, 2.0f, 0.0f)));
}

TEST(skeletal_component_tests, bone_attachment_follows_animated_model_space_pose)
{
	ECS ecs;
	Bone root;
	root.name = "Root";
	Bone hand;
	hand.name = "Hand";
	hand.parent_node = 0;
	hand.relative_transform.set_pos({ 0.0f, 2.0f, 0.0f });
	const SkeletonID skeleton = ecs.skeletons().add_skeleton({ root, hand });

	Renderable renderable = Renderable::make_default(ecs);
	renderable.pipeline_render_type = ERenderType::SKINNED_COLOR;
	renderable.local_transform.set_pos({ 0.0f, 0.0f, 3.0f });
	Object character;
	Object prop;
	ecs.add_object(character);
	ecs.add_object(prop);
	ecs.transforms().set_position(character.get_id(), { 4.0f, 0.0f, 0.0f });
	const RenderableID source_renderable = ecs.renderables().add_renderable(
		std::move(renderable), character.get_id(), skeleton);

	Maths::Transform grip;
	grip.set_pos({ 1.0f, 0.0f, 0.0f });
	ASSERT_TRUE(ecs.skeletons().attach_entity_to_bone(
		prop.get_id(), source_renderable, "Hand", grip));
	ecs.process(0.0f);

	EXPECT_TRUE(glm_equal(
		ecs.transforms().get_position(prop.get_id()), glm::vec3(5.0f, 2.0f, 3.0f)));

	ecs.skeletons().get_skeletal_component(skeleton).get_bone_local_transform(1)
		.set_pos({ 0.0f, 4.0f, 0.0f });
	ecs.process(0.0f);
	EXPECT_TRUE(glm_equal(
		ecs.transforms().get_position(prop.get_id()), glm::vec3(5.0f, 4.0f, 3.0f)));

	ASSERT_TRUE(ecs.skeletons().detach_entity_from_bone(prop.get_id()));
	ecs.skeletons().get_skeletal_component(skeleton).get_bone_local_transform(1)
		.set_pos({ 0.0f, 6.0f, 0.0f });
	ecs.process(0.0f);
	EXPECT_TRUE(glm_equal(
		ecs.transforms().get_position(prop.get_id()), glm::vec3(5.0f, 4.0f, 3.0f)));
}
