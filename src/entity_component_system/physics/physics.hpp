#pragma once

#include "entity_component_system/common.hpp"
#include "entity_component_system/mesh_system.hpp"
#include "identifications.hpp"
#include "maths.hpp"

#include <glm/gtc/quaternion.hpp>
#include <glm/vec3.hpp>

#include <memory>
#include <optional>
#include <span>
#include <variant>
#include <vector>

class ECS;
class TransformationSystem;
class Serializer;
class Deserializer;
class SceneResourceWriter;
class SceneResourceReader;

// Determines whether simulation can move a body.
enum class PhysicsMotionType { Static, Kinematic, Dynamic };
// Continuous motion uses swept collision detection to reduce tunnelling.
enum class PhysicsMotionQuality { Discrete, Continuous };
// Sensors report contacts without producing a collision response.
enum class PhysicsParticipation { Solid, Sensor, QueryOnly };
// Transient bodies are excluded from scene serialization.
enum class PhysicsPersistence { Persistent, Transient };

// Shape dimensions are expressed in local-space engine units.
struct BoxPhysicsShape { glm::vec3 half_extents{0.5f}; };
struct SpherePhysicsShape { float radius = 0.5f; };
struct CapsulePhysicsShape { float radius = 0.5f; float height = 2.0f; };
// Indexed local-space triangles for immovable environment geometry.
struct TriangleMeshPhysicsShape
{
	std::vector<glm::vec3> vertices;
	std::vector<uint32_t> indices;
};
// The triangles of render meshes, in their local space, for static bodies such as
// pickable scene geometry. Saved scenes reference the meshes rather than copying them.
// Degenerate triangles are skipped.
struct MeshPhysicsShape { std::vector<MeshHandle> meshes; };
using PhysicsShape = std::variant<BoxPhysicsShape, SpherePhysicsShape, CapsulePhysicsShape, TriangleMeshPhysicsShape,
	MeshPhysicsShape>;

// Configuration for a virtual capsule character. Entity transforms represent
// the character's feet; the capsule is raised by half its total height.
struct CharacterControllerDefinition
{
	float radius = 0.35f;
	float height = 1.9f;
	float max_slope_angle = 0.78539816339f;
	float step_height = 0.3f;
	float ground_snap_distance = 0.1f;
};

// Complete configuration used when creating a rigid body.
struct RigidBodyDefinition
{
	PhysicsShape shape = BoxPhysicsShape{};
	PhysicsMotionType motion = PhysicsMotionType::Static;
	PhysicsMotionQuality quality = PhysicsMotionQuality::Discrete;
	PhysicsParticipation participation = PhysicsParticipation::Solid;
	PhysicsPersistence persistence = PhysicsPersistence::Persistent;
	float mass = 1.0f;             // Used only by dynamic bodies.
	float friction = 0.5f;         // Tangential contact resistance.
	float restitution = 0.0f;      // Bounciness, normally in the range [0, 1].
	float linear_damping = 0.05f;  // Velocity decay applied over time.
	float angular_damping = 0.05f; // Angular velocity decay applied over time.
	float gravity_factor = 1.0f;   // Multiplier for the world's gravity.
	bool enabled = true;
	// Translates the collision shape relative to the entity origin, in local units.
	glm::vec3 shape_offset{0.0f};
};

// Contact events are published after each physics update and remain valid until
// the next call to process(). Each touching entity pair gets one Begin and one
// End, however many sub-shapes (triangles, compound children) touch. A body that
// falls asleep ends its contacts; they begin again when it wakes.
enum class PhysicsContactType { Begin, End };
struct PhysicsContactEvent { PhysicsContactType type; EntityID first; EntityID second; };
struct PhysicsDebugTriangle { glm::vec3 vertices[3]; };
struct SphereSweepHit
{
	EntityID entity;
	float fraction;
	glm::vec3 position; // Sphere center at impact.
	glm::vec3 normal;   // Points from the hit surface toward the sphere.
	bool initial_overlap;
};
struct PhysicsDebugBody
{
	EntityID entity;
	uint32_t body_id;
	glm::vec3 position;
	glm::quat rotation;
};

// Owns the Jolt simulation and synchronizes rigid bodies with ECS transforms.
class PhysicsSystem
{
public:
	// Bodies follow the transforms of the entities they belong to.
	explicit PhysicsSystem(TransformationSystem& transforms);
	~PhysicsSystem();
	PhysicsSystem(PhysicsSystem&&) noexcept;
	PhysicsSystem& operator=(PhysicsSystem&&) noexcept;
	PhysicsSystem(const PhysicsSystem&) = delete;
	PhysicsSystem& operator=(const PhysicsSystem&) = delete;

	// Body transforms initially come from the corresponding ECS entity.
	void add_rigid_body(EntityID id, const RigidBodyDefinition& definition);
	void remove_rigid_body(EntityID id);
	bool has_rigid_body(EntityID id) const;
	// Controllers use an upward-Y capsule with the entity transform at its feet.
	// Their kinematic inner body is queryable, but rigid bodies and controllers
	// are mutually exclusive on an entity.
	void add_character_controller(EntityID id, const CharacterControllerDefinition& definition = {});
	void remove_character_controller(EntityID id);
	bool has_character_controller(EntityID id) const;
	// Session-local free movement without gravity or collision response.
	void set_character_noclip(EntityID id, bool enabled);
	bool is_character_noclip(EntityID id) const;
	// Sets world-space locomotion; Y is ignored unless noclip is enabled. World up is +Y.
	void set_character_desired_velocity(EntityID id, glm::vec3 velocity);
	glm::vec3 get_character_velocity(EntityID id) const;
	bool is_character_grounded(EntityID id) const;
	// Launches upward only while supported; returns false in air or after a launch.
	bool launch_character(EntityID id, float upward_speed);
	// Teleports the feet origin and clears movement velocity, desired velocity and launch lock.
	void teleport_character_controller(EntityID id, glm::vec3 position);
	// Disabled bodies remain allocated but do not participate in simulation.
	void set_body_enabled(EntityID id, bool enabled);
	bool is_body_enabled(EntityID id) const;
	// Teleports a body and optionally clears its linear and angular velocity.
	void teleport_body(EntityID id, glm::vec3 position, glm::quat rotation = glm::quat(1, 0, 0, 0), bool reset_velocity = true);
	void set_linear_velocity(EntityID id, glm::vec3 velocity);
	glm::vec3 get_linear_velocity(EntityID id) const;
	void set_angular_velocity(EntityID id, glm::vec3 velocity);
	glm::vec3 get_angular_velocity(EntityID id) const;
	void add_impulse(EntityID id, glm::vec3 impulse);
	bool is_body_active(EntityID id) const;
	// Explicitly activates or sleeps an enabled body.
	void set_body_active(EntityID id, bool active);
	// Overrides Jolt's combined restitution for contacts between this exact pair.
	// The override is removed automatically when either body is destroyed.
	void set_contact_restitution(EntityID first, EntityID second, float restitution);
	void clear_contact_restitution(EntityID first, EntityID second);

	void set_gravity(glm::vec3 gravity);
	glm::vec3 get_gravity() const;
	// Advances the fixed-step simulation and publishes dynamic transforms/events.
	void process(float delta_secs);

	// Returns the closest hit, or a result with bCollided == false.
	DetectedEntityCollision raycast(const Maths::Ray& ray, std::optional<EntityID> ignored = std::nullopt) const;
	// Tests only the candidates' shapes. Rigid bodies are placed at their entities'
	// current positions and rotations, so entities moved this tick pick correctly.
	DetectedEntityCollision raycast(const Maths::Ray& ray, std::span<const EntityID> candidates) const;
	// Sweeps a sphere through the displacement and returns its center at impact
	// with a normal pointing from the surface toward the sphere. The fraction is
	// in [0, 1]; initial overlaps return fraction 0. Sensors and QueryOnly bodies
	// are excluded. Zero displacement checks for an initial overlap.
	std::optional<SphereSweepHit> sphere_sweep(glm::vec3 start, glm::vec3 displacement, float radius,
		std::optional<EntityID> ignored = std::nullopt) const;
	// The span overload ignores every listed entity.
	std::optional<SphereSweepHit> sphere_sweep(glm::vec3 start, glm::vec3 displacement, float radius,
		std::span<const EntityID> ignored) const;
	std::span<const PhysicsContactEvent> get_contact_events() const;
	std::vector<PhysicsDebugBody> get_debug_bodies() const;
	std::vector<PhysicsDebugTriangle> get_debug_shape_triangles(EntityID id) const;

	void serialize(Serializer& out, SceneResourceWriter& resources) const;
	void deserialize(const Deserializer& in, SceneResourceReader& resources);

private:
	friend class ECS;
	void remove_entity(EntityID id) { remove_rigid_body(id); remove_character_controller(id); }

	TransformationSystem* transforms;
	class Impl;
	std::unique_ptr<Impl> impl;
};
