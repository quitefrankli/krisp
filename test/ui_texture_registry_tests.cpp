#include <gtest/gtest.h>

#include "graphics_engine/ui_texture_registry.hpp"
#include "renderable/material.hpp"

#include <algorithm>
#include <stdexcept>


namespace
{
class FakeUiRendererBackend : public UiRendererBackend
{
public:
	UiRendererTexture create_texture(const UiTexturePixels& pixels) override
	{
		created_textures.push_back(pixels.width);
		return next++;
	}
	Image create_material_image(const MaterialHandle&) override
	{
		if (fail_material_images)
			throw std::runtime_error("unsupported texture");
		return { next++, 64, 32 };
	}
	void select_render_slice(const UiRenderSlice slice) override { selected_slice = slice; }
	void destroy_texture(const UiRendererTexture texture) override { destroyed.push_back(texture); }

	bool is_destroyed(const UiRendererTexture texture) const { return std::ranges::find(destroyed, texture) != destroyed.end(); }

	UiRendererTexture next = 100;
	std::vector<int> created_textures;
	std::vector<UiRendererTexture> destroyed;
	UiRenderSlice selected_slice = UiRenderSlice::NONE;
	bool fail_material_images = false;
};

UiTextureEntry atlas_entry(const int id, const std::uint64_t version, const int width)
{
	auto pixels = std::make_shared<UiTexturePixels>();
	pixels->width = width;
	pixels->height = 1;
	pixels->pixels.resize(width * 4);
	return { UiTextureKeys::atlas(id), version, std::move(pixels) };
}

UiFrame frame_with(std::vector<UiTextureEntry> textures, MaterialHandle preview = {},
	const std::uint64_t observed = 0, const UiRenderSlice slice = UiRenderSlice::NONE)
{
	UiFrame frame;
	frame.textures = std::move(textures);
	frame.image_requests.texture_preview = std::move(preview);
	frame.image_requests.render_slice = slice;
	frame.observed_feedback_sequence = observed;
	return frame;
}

struct UiTextureRegistryTest : testing::Test
{
	~UiTextureRegistryTest() override { registry.release_all(); }
	MaterialHandle material() { return materials.add(std::make_unique<PbrMaterial>()); }

	MaterialSystem materials;
	FakeUiRendererBackend backend;
	UiTextureRegistry registry{ backend };
};
}

TEST_F(UiTextureRegistryTest, skipped_frame_texture_update_is_applied_before_a_dependent_frame)
{
	registry.accept(frame_with({ atlas_entry(1, 1, 8) }), 0);
	const UiRendererTexture first = registry.resolve(UiTextureKeys::atlas(1));
	ASSERT_NE(first, 0u);

	// Version 2 was published in a frame the renderer never consumed; the next
	// consumed frame carries the full table, so the update still arrives.
	registry.accept(frame_with({ atlas_entry(1, 3, 16), atlas_entry(2, 2, 4) }), 5);
	EXPECT_NE(registry.resolve(UiTextureKeys::atlas(1)), first);
	EXPECT_NE(registry.resolve(UiTextureKeys::atlas(2)), 0u);
	EXPECT_EQ(backend.created_textures, (std::vector<int>{ 8, 16, 4 }));

	// The replaced texture may be in work submitted up to serial 5.
	registry.release_completed(4);
	EXPECT_FALSE(backend.is_destroyed(first));
	registry.release_completed(5);
	EXPECT_TRUE(backend.is_destroyed(first));

	// Unchanged versions are not uploaded again; textures absent from the table are retired.
	registry.accept(frame_with({ atlas_entry(1, 3, 16) }), 6);
	EXPECT_EQ(backend.created_textures.size(), 3u);
	EXPECT_EQ(registry.resolve(UiTextureKeys::atlas(2)), 0u);
}

TEST_F(UiTextureRegistryTest, replaced_preview_retires_after_observation_and_completion)
{
	const auto first_material = material();
	registry.accept(frame_with({}, first_material), 0);
	const auto first_feedback = registry.take_feedback();
	ASSERT_TRUE(first_feedback && first_feedback->texture_preview && first_feedback->texture_preview->image);
	const UiTextureKey first_key = first_feedback->texture_preview->image->key;
	const UiRendererTexture first_texture = registry.resolve(first_key);
	EXPECT_EQ(first_feedback->texture_preview->material, first_material->get_id());
	EXPECT_EQ(first_feedback->texture_preview->image->width, 64u);

	const auto second_material = material();
	registry.accept(frame_with({}, second_material, first_feedback->sequence), 3);
	const auto second_feedback = registry.take_feedback();
	ASSERT_TRUE(second_feedback);
	EXPECT_GT(second_feedback->sequence, first_feedback->sequence);
	const UiTextureKey second_key = second_feedback->texture_preview->image->key;
	EXPECT_NE(second_key, first_key);

	// Frames built before the UI saw the replacement may still use the old key.
	registry.accept(frame_with({}, second_material, first_feedback->sequence), 4);
	EXPECT_EQ(registry.resolve(first_key), first_texture);
	registry.release_completed(100);
	EXPECT_FALSE(backend.is_destroyed(first_texture));

	registry.accept(frame_with({}, second_material, second_feedback->sequence), 7);
	EXPECT_EQ(registry.resolve(first_key), 0u);
	registry.release_completed(6);
	EXPECT_FALSE(backend.is_destroyed(first_texture));
	registry.release_completed(7);
	EXPECT_TRUE(backend.is_destroyed(first_texture));
	EXPECT_NE(registry.resolve(second_key), 0u);
}

TEST_F(UiTextureRegistryTest, unknown_keys_do_not_resolve)
{
	EXPECT_EQ(registry.resolve(12345), 0u);
	EXPECT_EQ(registry.resolve(UiTextureKeys::atlas(9)), 0u);
}

TEST_F(UiTextureRegistryTest, failed_preview_reports_an_error)
{
	backend.fail_material_images = true;
	const auto requested = material();
	registry.accept(frame_with({}, requested), 0);
	const auto feedback = registry.take_feedback();
	ASSERT_TRUE(feedback && feedback->texture_preview);
	EXPECT_EQ(feedback->texture_preview->material, requested->get_id());
	EXPECT_FALSE(feedback->texture_preview->image);
	EXPECT_NE(feedback->texture_preview->error->find("unsupported texture"), std::string::npos);
}

TEST_F(UiTextureRegistryTest, feedback_is_published_only_on_change_with_increasing_sequences)
{
	EXPECT_EQ(registry.take_feedback(), nullptr);
	registry.set_buffer_capacities({ { 1, 4 } });
	const auto first = registry.take_feedback();
	ASSERT_TRUE(first);
	registry.set_buffer_capacities({ { 1, 4 } });
	EXPECT_EQ(registry.take_feedback(), nullptr);

	registry.set_render_slice_image(UiRendererBackend::Image{ 7, 128, 128 });
	registry.accept(frame_with({}, {}, 0, UiRenderSlice::SHADOW_MAP), 0);
	EXPECT_EQ(backend.selected_slice, UiRenderSlice::SHADOW_MAP);
	const auto second = registry.take_feedback();
	ASSERT_TRUE(second && second->render_slice);
	EXPECT_GT(second->sequence, first->sequence);
	EXPECT_EQ(registry.resolve(second->render_slice->key), 7u);
	EXPECT_EQ(second->buffer_capacities, (std::vector<UiBufferCapacity>{ { 1, 4 } }));
}
