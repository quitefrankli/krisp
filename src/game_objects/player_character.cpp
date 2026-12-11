#include "game_objects/player_character.hpp"

#include "camera.hpp"
#include "entity_component_system/ecs.hpp"

#include <GLFW/glfw3.h>
#include <stdexcept>
#include <utility>

namespace
{
struct MovementAxes
{
	int longitudinal;
	int lateral;
};

MovementAxes movement_axes(
	const bool forward, const bool backward, const bool right, const bool left)
{
	return {
		static_cast<int>(forward) - static_cast<int>(backward),
		static_cast<int>(right) - static_cast<int>(left),
	};
}
}

PlayerCharacter::PlayerCharacter(
	PlayerDefinition definition) :
	definition(std::move(definition))
{
}

glm::vec3 PlayerCharacter::movement_direction(
	const bool forward, const bool backward, const bool right, const bool left,
	const glm::vec3& camera_forward, const glm::vec3& camera_right)
{
	const auto [longitudinal, lateral] = movement_axes(forward, backward, right, left);
	glm::vec3 result =
		static_cast<float>(longitudinal) * camera_forward +
		static_cast<float>(lateral) * camera_right;
	result.y = 0.0f;
	return glm::length2(result) <= Maths::ACCEPTABLE_FLOATING_PT_DIFF
		? Maths::zero_vec : glm::normalize(result);
}

PlayerLocomotionDirection PlayerCharacter::locomotion_direction(
	const bool forward, const bool backward, const bool right, const bool left)
{
	const auto [longitudinal, lateral] = movement_axes(forward, backward, right, left);
	if (longitudinal > 0 && lateral > 0) return PlayerLocomotionDirection::FORWARD_RIGHT;
	if (longitudinal > 0 && lateral < 0) return PlayerLocomotionDirection::FORWARD_LEFT;
	if (longitudinal < 0 && lateral > 0) return PlayerLocomotionDirection::BACKWARD_RIGHT;
	if (longitudinal < 0 && lateral < 0) return PlayerLocomotionDirection::BACKWARD_LEFT;
	if (longitudinal > 0) return PlayerLocomotionDirection::FORWARD;
	if (longitudinal < 0) return PlayerLocomotionDirection::BACKWARD;
	if (lateral > 0) return PlayerLocomotionDirection::RIGHT;
	if (lateral < 0) return PlayerLocomotionDirection::LEFT;
	return PlayerLocomotionDirection::IDLE;
}

void PlayerCharacter::configure_locomotion(
	const SkeletonID skeleton,
	PlayerLocomotionAnimations animations)
{
	animation_skeleton = skeleton;
	locomotion_animations = std::move(animations);
	action_animation.reset();
	was_airborne = false;
}

void PlayerCharacter::set_locomotion_enabled(const bool enabled)
{
	locomotion_enabled = enabled;
	jump_requested = false;
	if (!enabled)
	{
		moving = false;
		was_airborne = false;
	}
}

bool PlayerCharacter::play_action_animation(ECS& ecs, const AnimationID animation)
{
	if (!animation_skeleton)
		return false;
	if (!play_one_shot_animation(
		ecs, *animation_skeleton, animation, definition.animation_transition_secs))
		return false;
	action_animation = animation;
	return true;
}

AnimationID PlayerCharacter::animation_for(const PlayerLocomotionDirection direction) const
{
	const auto& animations = *locomotion_animations;
	switch (direction)
	{
		case PlayerLocomotionDirection::IDLE: return animations.idle;
		case PlayerLocomotionDirection::FORWARD: return animations.walk_forward;
		case PlayerLocomotionDirection::BACKWARD: return animations.walk_backward;
		case PlayerLocomotionDirection::LEFT: return animations.walk_left;
		case PlayerLocomotionDirection::RIGHT: return animations.walk_right;
		case PlayerLocomotionDirection::FORWARD_LEFT: return animations.walk_forward_left;
		case PlayerLocomotionDirection::FORWARD_RIGHT: return animations.walk_forward_right;
		case PlayerLocomotionDirection::BACKWARD_LEFT: return animations.walk_backward_left;
		case PlayerLocomotionDirection::BACKWARD_RIGHT: return animations.walk_backward_right;
	}
	throw std::logic_error("Unhandled player locomotion direction");
}

void PlayerCharacter::pre_update(const Keyboard& keyboard, const Camera& camera, ECS& ecs, const float delta_secs)
{
	if (!locomotion_enabled)
	{
		moving = false;
		jump_requested = false;
		if (ecs.physics().has_character_controller(get_id()))
			ecs.physics().set_character_desired_velocity(get_id(), Maths::zero_vec);
		return;
	}

	if (is_noclip_enabled(ecs))
	{
		auto forward = camera.get_focus() - camera.get_desired_position();
		forward = glm::length2(forward) > Maths::ACCEPTABLE_FLOATING_PT_DIFF
			? glm::normalize(forward) : Maths::forward_vec;
		auto right = glm::cross(Maths::up_vec, forward);
		right = glm::length2(right) > Maths::ACCEPTABLE_FLOATING_PT_DIFF
			? glm::normalize(right) : Maths::right_vec;
		const auto [longitudinal, lateral] = movement_axes(keyboard.w_pressed(), keyboard.s_pressed(),
			keyboard.d_pressed(), keyboard.a_pressed());
		auto direction = static_cast<float>(longitudinal) * forward + static_cast<float>(lateral) * right;
		direction.y += static_cast<float>(keyboard.is_pressed(GLFW_KEY_SPACE))
			- static_cast<float>(keyboard.is_pressed(GLFW_KEY_LEFT_CONTROL) || keyboard.is_pressed(GLFW_KEY_RIGHT_CONTROL));
		moving = glm::length2(direction) > Maths::ACCEPTABLE_FLOATING_PT_DIFF;
		if (moving) direction = glm::normalize(direction);
		jump_requested = false;
		was_airborne = false;
		update_movement(ecs, direction * definition.movement_speed, delta_secs);
		return;
	}

	glm::vec3 forward = camera.get_focus() - camera.get_desired_position();
	forward.y = 0.0f;
	if (glm::length2(forward) <= Maths::ACCEPTABLE_FLOATING_PT_DIFF)
		forward = Maths::forward_vec;
	else
		forward = glm::normalize(forward);
	const glm::vec3 right = glm::normalize(glm::cross(Maths::up_vec, forward));
	const bool forward_pressed = keyboard.w_pressed();
	const bool backward_pressed = keyboard.s_pressed();
	const bool right_pressed = keyboard.d_pressed();
	const bool left_pressed = keyboard.a_pressed();
	const glm::vec3 direction = movement_direction(
		forward_pressed, backward_pressed, right_pressed, left_pressed, forward, right);
	moving = glm::length2(direction) > Maths::ACCEPTABLE_FLOATING_PT_DIFF;
	if (moving)
		ecs.transforms().get_transformation(get_id()).set_rotation(Maths::Vec2Rot(forward));
	update_movement(ecs, direction * definition.movement_speed, delta_secs);

	bool launched = false;
	if (delta_secs > 0.0f && jump_requested)
	{
		if (ecs.physics().has_character_controller(get_id())
			&& ecs.physics().is_character_grounded(get_id()))
			launched = ecs.physics().launch_character(get_id(), definition.jump_speed);
		jump_requested = false;
	}

	const bool has_controller = ecs.physics().has_character_controller(get_id());
	const bool grounded = has_controller && ecs.physics().is_character_grounded(get_id());
	const bool airborne = launched || (has_controller && !grounded);
	const bool landed = was_airborne && grounded;
	was_airborne = airborne;

	bool action_playing = false;
	if (animation_skeleton && action_animation)
	{
		const auto playback = ecs.animations().get_animation_playback(*animation_skeleton);
		action_playing = playback && playback->animation_id == *action_animation;
		if (action_playing && locomotion_animations && playback
			&& !playback->looping && !playback->paused && playback->speed > 0.0f)
		{
			const auto& animations = *locomotion_animations;
			const bool is_transition_action =
				(animations.jump_start && *action_animation == *animations.jump_start)
				|| (animations.land && *action_animation == *animations.land);
			const float upcoming_elapsed_secs = playback->elapsed_secs
				+ (delta_secs > 0.0f ? delta_secs : 0.0f) * playback->speed;
			if (is_transition_action && upcoming_elapsed_secs > playback->duration_secs)
				action_playing = false;
		}
		if (!action_playing)
			action_animation.reset();
	}

	if (animation_skeleton && locomotion_animations)
	{
		const auto& animations = *locomotion_animations;
		if (launched && animations.jump_start)
			action_playing = play_action_animation(ecs, *animations.jump_start);
		else if (landed && animations.land)
			action_playing = play_action_animation(ecs, *animations.land);
		else if (airborne && animations.fall)
		{
			const glm::vec3 velocity = has_controller
				? ecs.physics().get_character_velocity(get_id()) : Maths::zero_vec;
			const bool descending = velocity.y <= 0.0f;
			const bool takeoff_action_playing = action_playing
				&& animations.jump_start && action_animation == animations.jump_start;
			const bool takeoff_finished = !action_playing;
			const bool takeoff_unavailable = !animations.jump_start;
			if ((!action_playing || takeoff_action_playing)
				&& (takeoff_unavailable || descending || takeoff_finished))
			{
				play_looping_animation(ecs, *animation_skeleton, *animations.fall,
						definition.animation_transition_secs);
				action_animation.reset();
				action_playing = true;
			}
		}
		if (!action_playing && (!airborne || !animations.fall))
			play_looping_animation(ecs, *animation_skeleton,
				animation_for(locomotion_direction(
					forward_pressed, backward_pressed, right_pressed, left_pressed)),
				definition.animation_transition_secs);
	}
}

void PlayerCharacter::set_noclip_enabled(ECS& ecs, bool enabled)
{
	if (ecs.physics().has_character_controller(get_id())) ecs.physics().set_character_noclip(get_id(), enabled);
	else fallback_noclip = enabled;
	jump_requested = false;
	was_airborne = false;
}

bool PlayerCharacter::is_noclip_enabled(const ECS& ecs) const
{
	return ecs.physics().has_character_controller(get_id()) ? ecs.physics().is_character_noclip(get_id()) : fallback_noclip;
}

void PlayerCharacter::update_movement(
	ECS& ecs, const glm::vec3 desired_velocity, const float delta_secs)
{
	if (ecs.physics().has_character_controller(get_id()))
	{
		ecs.physics().set_character_desired_velocity(get_id(), desired_velocity);
		return;
	}
	if (fallback_noclip)
	{
		ecs.transforms().set_position(get_id(), ecs.transforms().get_position(get_id()) + desired_velocity * delta_secs);
		return;
	}
	resolve_horizontal_movement(ecs, desired_velocity * delta_secs);
	snap_to_ground(ecs);
}

void PlayerCharacter::resolve_horizontal_movement(ECS& ecs, glm::vec3 displacement)
{
	const float distance = glm::length(displacement);
	if (distance <= Maths::ACCEPTABLE_FLOATING_PT_DIFF)
		return;
	const glm::vec3 direction = displacement / distance;
	const glm::vec3 position = ecs.transforms().get_transformation(get_id()).get_position();
	// Three probes approximate the controller capsule's lower, middle, and upper
	// sections. A blocked move is projected along the contact normal for sliding.
	for (const float height : { definition.capsule_radius, definition.capsule_height * 0.5f,
		definition.capsule_height - definition.capsule_radius })
	{
		const glm::vec3 probe_origin = position + Maths::up_vec * height;
		Maths::Ray ray(probe_origin, direction);
		ray.length = distance + definition.capsule_radius;
		const auto hit = ecs.physics().raycast(ray, get_id());
		if (!hit.bCollided || glm::distance(probe_origin, hit.intersection) > ray.length)
			continue;
		glm::vec3 normal = position - hit.intersection;
		normal.y = 0.0f;
		if (glm::length2(normal) <= Maths::ACCEPTABLE_FLOATING_PT_DIFF)
			return;
		normal = glm::normalize(normal);
		displacement -= normal * glm::dot(displacement, normal);
		break;
	}
	ecs.transforms().get_transformation(get_id()).set_position(position + displacement);
}

void PlayerCharacter::snap_to_ground(ECS& ecs)
{
	auto& transform = ecs.transforms().get_transformation(get_id());
	Maths::Ray ray(
		transform.get_position() + Maths::up_vec * definition.ground_snap_distance,
		-Maths::up_vec);
	ray.length = definition.ground_snap_distance + definition.capsule_height;
	const auto hit = ecs.physics().raycast(ray, get_id());
	if (hit.bCollided && glm::distance(ray.origin, hit.intersection) <= ray.length)
	{
		auto position = transform.get_position();
		position.y = hit.intersection.y;
		transform.set_position(position);
	}
}
