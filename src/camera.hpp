#pragma once

#include "objects/object.hpp"
#include "objects/tracker.hpp"
#include "audio_engine/listener.hpp"

#include <glm/mat4x4.hpp>
#include <glm/vec2.hpp>
#include <glm/vec3.hpp>
#include <glm/gtx/quaternion.hpp>

#include <functional>

#include "maths.hpp"

class Keyboard;
class GameEngine;
class ECS;
class TransformationComponent;

class Camera : public Object, public ITrackableObject
{
public:
	using FollowPositionConstraint = std::function<glm::vec3(const glm::vec3&, const glm::vec3&)>;

	void serialize(Serializer& out) const override;
	void deserialize(const Deserializer& in) override;
	Camera(ECS& ecs, Listener&& listener, float aspect_ratio, Object& focus, Object& upvector);
	~Camera();

	glm::mat4 get_projection() const;
	glm::mat4 get_view() const;

	// converts a screen-space axis to a camera space axis
	glm::vec3 sync_to_camera(const glm::vec2& axis);

	// screen to world ray, pretty inefficient function atm,
	// the "screen" is essentially the mouse cursor location
	Maths::Ray get_ray(const glm::vec2& screen) const;

	glm::vec3 get_focus() const;
	glm::vec3 get_position() const;
	glm::vec3 get_desired_position() const;
	glm::vec3 get_scale() const;
	glm::quat get_rotation() const;
	void sync_audio_listener();

	float get_focal_length();
	void zoom_in(float length);
	void set_zoom_limits(float minimum, float maximum);
	glm::vec2 get_zoom_limits() const { return zoom_limits; }

	Object* upvector_obj = nullptr;
	
	enum class Mode
	{
		ORBIT, // similar to CAD
		FPV, // first person view like FPS
	};

	void toggle_mode();
	void set_mode(Mode mode);
	Mode get_mode() const { return mode; }

	// A validated saved view, so loading can check it before changing any state.
	struct SavedView
	{
		glm::vec3 position;
		glm::vec3 focus;
		Mode mode;
		bool perspective;
		glm::vec2 orthographic_horizontal_span;
	};
	static SavedView read_saved_view(const Deserializer& in);
	void restore_view(const SavedView& view);

	void toggle_projection();
	void set_aspect_ratio(float aspect_ratio);

	void set_orthographic_projection(const glm::vec2& horizontal_span);

public: // object
	virtual void update_tracker() override;

	// this needs to be private and be manipulated within camera
	Object* focus_obj = nullptr;

	// sets camera at "from" and the focus at "focus"
	void look_at(const glm::vec3& focus, const glm::vec3& from);
	// does not move camera but rotates it to look at "focus"
	void look_at(const glm::vec3& focus);
	// rotates camera based on screen offset from last screen pos
	void rotate_camera(const glm::vec2& offset, float delta_time);
	// pans both camera and focus in a direction
	void pan(const glm::vec3& relative_axis, const float magnitude);
	void pan(const glm::vec2& axis, const float magnitude);
	void process_keyboard_movement(const Keyboard& keyboard, float delta_secs);
	void follow(Object& target, const glm::vec3& focus_offset, float horizontal_focus_offset = 0.0f);
	void stop_follow();
	void update_follow();
	// Constrains only the rendered camera position while following. Inputs are focus and unconstrained position.
	void set_follow_position_constraint(FollowPositionConstraint constraint);
	void clear_follow_position_constraint();

	void toggle_visibility() override;

protected:
	void set_rotation(const glm::quat& rotation);

private:
	TransformationComponent& transformation();
	const TransformationComponent& transformation() const;
	void set_position(const glm::vec3& position);
	void resolve_follow_position();
	glm::mat4 perspective_matrix;
	glm::mat4 orthographic_matrix;

	Mode mode;
	Listener listener;

	static constexpr float panning_sensitivity = 0.2f;
	bool projection_is_perspective = true;
	glm::vec2 orthographic_horizontal_span;
	glm::vec2 zoom_limits{ 1.0f, 100.0f };
	float aspect_ratio;
	const float fov = Maths::deg2rad(45.0f);
	const float near_clipping = 0.1f;
	const float far_clipping = 250.0f;
	Object* follow_target = nullptr;
	glm::vec3 follow_offset{ 0.0f };
	float follow_horizontal_offset = 0.0f;
	FollowPositionConstraint follow_position_constraint;
	glm::vec3 resolved_follow_position{ 0.0f };
	bool has_resolved_follow_position = false;
	ECS& ecs;

	class CameraTests;
	friend CameraTests;
};
