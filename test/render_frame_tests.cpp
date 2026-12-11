#include "render_frame.hpp"

#include "renderable/material.hpp"
#include "renderable/mesh_factory.hpp"

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <gtest/gtest.h>

#include <memory>
#include <type_traits>


namespace
{
bool matrices_are_equal(const glm::mat4& lhs, const glm::mat4& rhs)
{
	constexpr float tolerance = 0.00001f;
	for (glm::length_t column = 0; column < 4; ++column)
		for (glm::length_t row = 0; row < 4; ++row)
			if (std::abs(lhs[column][row] - rhs[column][row]) > tolerance)
				return false;
	return true;
}

glm::mat4 translation(const glm::vec3& offset)
{
	return glm::translate(glm::mat4(1.0f), offset);
}
}


TEST(RenderFrame, composes_transform_hierarchies_independent_of_storage_order)
{
	const std::vector<glm::mat4> local_transforms{
		translation({ 3.0f, 0.0f, 0.0f }),
		translation({ 1.0f, 0.0f, 0.0f }),
		translation({ 2.0f, 0.0f, 0.0f }),
		translation({ 0.0f, 4.0f, 0.0f }),
	};
	const std::vector<uint32_t> parents{ 2, RENDER_FRAME_NO_PARENT, 1, RENDER_FRAME_NO_PARENT };

	const auto composed = compose_transform_hierarchy(local_transforms, parents);

	ASSERT_EQ(composed.size(), local_transforms.size());
	EXPECT_TRUE(matrices_are_equal(composed[0], translation({ 6.0f, 0.0f, 0.0f })));
	EXPECT_TRUE(matrices_are_equal(composed[1], translation({ 1.0f, 0.0f, 0.0f })));
	EXPECT_TRUE(matrices_are_equal(composed[2], translation({ 3.0f, 0.0f, 0.0f })));
	EXPECT_TRUE(matrices_are_equal(composed[3], translation({ 0.0f, 4.0f, 0.0f })));
}

TEST(RenderFrame, rejects_invalid_transform_hierarchies)
{
	const std::vector<glm::mat4> transforms(2, glm::mat4(1.0f));

	EXPECT_THROW(
		compose_transform_hierarchy(transforms, std::vector<uint32_t>{ RENDER_FRAME_NO_PARENT }),
		std::invalid_argument);
	EXPECT_THROW(
		compose_transform_hierarchy(transforms, std::vector<uint32_t>{ RENDER_FRAME_NO_PARENT, 2 }),
		std::invalid_argument);
	EXPECT_THROW(
		compose_transform_hierarchy(transforms, std::vector<uint32_t>{ 1, 0 }),
		std::invalid_argument);
}

TEST(RenderFrame, composes_bone_hierarchy_and_inverse_bind_poses)
{
	RenderSkeletonDefinition definition{
		.id = SkeletonID(8),
		.bones = {
			{ .parent_index = RENDER_FRAME_NO_PARENT, .inverse_bind_pose = translation({ -1.0f, 0.0f, 0.0f }) },
			{ .parent_index = 0, .inverse_bind_pose = translation({ 0.0f, 0.0f, 4.0f }) },
		},
	};
	const std::vector<glm::mat4> local_pose{
		translation({ 2.0f, 0.0f, 0.0f }),
		translation({ 0.0f, 3.0f, 0.0f }),
	};

	const auto bones = compose_bone_transforms(local_pose, definition);

	ASSERT_EQ(bones.size(), 2);
	EXPECT_TRUE(matrices_are_equal(bones[0].inverse_transform, definition.bones[0].inverse_bind_pose));
	EXPECT_TRUE(matrices_are_equal(bones[0].final_transform, translation({ 1.0f, 0.0f, 0.0f })));
	EXPECT_TRUE(matrices_are_equal(bones[1].inverse_transform, definition.bones[1].inverse_bind_pose));
	EXPECT_TRUE(matrices_are_equal(bones[1].final_transform, translation({ 2.0f, 3.0f, 4.0f })));
}

TEST(RenderFrame, immutable_definitions_retain_mesh_and_material_assets)
{
	MeshSystem meshes;
	MaterialSystem materials;
	auto mesh = meshes.add(MeshFactory::cube());
	auto material = materials.add(std::make_unique<PbrMaterial>());
	const MeshID mesh_id = mesh->get_id();
	const MaterialID material_id = material->get_id();

		auto definition = std::make_shared<const RenderableDefinition>(RenderableDefinition{
		.pipeline_render_type = ERenderType::SKINNED_COLOR,
		.id = RenderableID(5),
		.object_id = ObjectID(12),
		.skeleton_id = SkeletonID(8),
		.mesh_owner = mesh,
		.material_owners = { material },
	});
	mesh.reset();
	material.reset();

	static_assert(std::is_const_v<std::remove_reference_t<decltype(*definition)>>);
	static_assert(std::is_same_v<
		decltype(definition->get_mesh()), const Mesh&>);
	static_assert(std::is_same_v<
		decltype(definition->get_material(0)), const Material&>);
	EXPECT_EQ(definition->object_id, ObjectID(12));
	EXPECT_EQ(definition->skeleton_id, SkeletonID(8));
	EXPECT_EQ(definition->get_mesh().get_id(), mesh_id);
	EXPECT_EQ(definition->get_material(0).get_id(), material_id);
	EXPECT_TRUE(meshes.contains(mesh_id));
	EXPECT_TRUE(materials.contains(material_id));

	definition.reset();
	EXPECT_FALSE(meshes.contains(mesh_id));
	EXPECT_FALSE(materials.contains(material_id));
}

TEST(RenderFrame, renderable_state_is_already_composed)
{
	auto definition = std::make_shared<const RenderableDefinition>(RenderableDefinition{
		.id = RenderableID(4),
		.object_id = ObjectID(2),
	});
	RenderFrame frame{
		.renderables = {{
			.definition = definition,
			.model_transform = translation({ 3.0f, 2.0f, 1.0f }),
			.visible = false,
		}},
		.lights = {{
			.object_id = ObjectID(3),
			.position = { 4.0f, 5.0f, 6.0f },
			.enabled = false,
			.casts_shadow = false,
		}},
	};

	EXPECT_EQ(frame.renderables[0].definition->id, RenderableID(4));
	EXPECT_TRUE(matrices_are_equal(
		frame.renderables[0].model_transform,
		translation({ 3.0f, 2.0f, 1.0f })));
	EXPECT_FALSE(frame.renderables[0].visible);
	ASSERT_EQ(frame.lights.size(), 1);
	EXPECT_EQ(frame.lights[0].object_id, ObjectID(3));
	EXPECT_EQ(frame.lights[0].position, glm::vec3(4.0f, 5.0f, 6.0f));
	EXPECT_FALSE(frame.lights[0].enabled);
	EXPECT_FALSE(frame.lights[0].casts_shadow);
}

TEST(RenderFrameMailbox, publishes_immutable_latest_completed_frame_pair)
{
	static_assert(std::is_same_v<RenderFramePtr::element_type, const RenderFrame>);
	static_assert(std::is_same_v<CompletedRenderFramesPtr::element_type, const CompletedRenderFrames>);

	RenderFrameMailbox mailbox;
	EXPECT_EQ(mailbox.load_latest(), nullptr);

	const auto first = std::make_shared<const RenderFrame>(RenderFrame{ .frame_number = 1 });
	mailbox.publish_completed(first);
	const auto first_publication = mailbox.load_latest();
	ASSERT_NE(first_publication, nullptr);
	EXPECT_EQ(first_publication->current, first);
	EXPECT_EQ(first_publication->previous, nullptr);

	const auto skipped = std::make_shared<const RenderFrame>(RenderFrame{ .frame_number = 2 });
	const auto latest = std::make_shared<const RenderFrame>(RenderFrame{ .frame_number = 3 });
	mailbox.publish_completed(skipped);
	mailbox.publish_completed(latest);

	const auto latest_publication = mailbox.load_latest();
	ASSERT_NE(latest_publication, nullptr);
	EXPECT_EQ(latest_publication->current, latest);
	EXPECT_EQ(latest_publication->previous, skipped);
	EXPECT_EQ(first_publication->current, first);
	EXPECT_EQ(first_publication->previous, nullptr);
}

TEST(RenderFrameMailbox, rejects_empty_completed_frames)
{
	RenderFrameMailbox mailbox;
	EXPECT_THROW(mailbox.publish_completed(nullptr), std::invalid_argument);
	EXPECT_EQ(mailbox.load_latest(), nullptr);
}

TEST(RenderFrameMailbox, enforces_immutable_renderable_identity)
{
	RenderFrameMailbox mailbox;
	const auto definition = std::make_shared<const RenderableDefinition>(
		RenderableDefinition{ .id = RenderableID(41) });
	mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
		.renderables = {{ .definition = definition }},
	}));
	mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
		.renderables = {{ .definition = definition, .visible = false }},
	}));

	const auto changed_definition = std::make_shared<const RenderableDefinition>(
		RenderableDefinition{ .casts_shadow = false, .id = RenderableID(41) });
	EXPECT_THROW(
		mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
			.renderables = {{ .definition = changed_definition }},
		})),
		std::logic_error);

	mailbox.publish_completed(std::make_shared<const RenderFrame>());
	EXPECT_THROW(
		mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
			.renderables = {{ .definition = definition }},
		})),
		std::logic_error);
}

TEST(RenderFrameMailbox, a_repeated_topology_revision_must_keep_its_topology)
{
	RenderFrameMailbox mailbox;
	const auto definition = std::make_shared<const RenderableDefinition>(
		RenderableDefinition{ .id = RenderableID(43) });
	const auto other = std::make_shared<const RenderableDefinition>(
		RenderableDefinition{ .id = RenderableID(44) });
	mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
		.topology_revision = 1,
		.renderables = {{ .definition = definition }},
	}));
	mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
		.topology_revision = 1,
		.renderables = {{ .definition = definition, .visible = false }},
	}));

	EXPECT_THROW(
		mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
			.topology_revision = 1,
			.renderables = {{ .definition = definition }, { .definition = other }},
		})),
		std::logic_error);
	mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
		.topology_revision = 2,
		.renderables = {{ .definition = definition }, { .definition = other }},
	}));
}

TEST(RenderFrameMailbox, enforces_immutable_skeleton_identity)
{
	RenderFrameMailbox mailbox;
	const auto definition = std::make_shared<const RenderSkeletonDefinition>(
		RenderSkeletonDefinition{ .id = SkeletonID(17) });
	mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
		.skeletons = {{ .definition = definition }},
	}));

	const auto changed_definition = std::make_shared<const RenderSkeletonDefinition>(
		RenderSkeletonDefinition{
			.id = SkeletonID(17),
			.bones = {{ .parent_index = RENDER_FRAME_NO_PARENT }},
		});
	EXPECT_THROW(
		mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
			.skeletons = {{ .definition = changed_definition }},
		})),
		std::logic_error);

	mailbox.publish_completed(std::make_shared<const RenderFrame>());
	EXPECT_THROW(
		mailbox.publish_completed(std::make_shared<const RenderFrame>(RenderFrame{
			.skeletons = {{ .definition = definition }},
		})),
		std::logic_error);
}
