#include "render_draw_list.hpp"

#include "graphics_renderable.hpp"
#include "renderable/material_group.hpp"

#include <algorithm>
#include <ranges>
#include <tuple>


bool RenderSortKey::operator<(const RenderSortKey& other) const
{
	return std::tie(
		render_type,
		shading_mode,
		alpha_mode,
		double_sided,
		mesh_id,
		material_ids,
		renderable_id)
		< std::tie(
		other.render_type,
		other.shading_mode,
		other.alpha_mode,
		other.double_sided,
		other.mesh_id,
		other.material_ids,
		other.renderable_id);
}

RenderableMaterialState renderable_material_state(const RenderableDefinition& renderable)
{
	const auto* material = renderable.get_pbr_material();
	if (!material)
		return {};
	bool premultiplied_base_color = false;
	if (material->textures.base_color)
	{
		const PbrMatGroup materials(renderable.material_owners);
		const auto* sampled = dynamic_cast<const SampledMaterial*>(
			&materials.texture_owner(*material->textures.base_color)->get());
		premultiplied_base_color = sampled && sampled->is_premultiplied();
	}
	return {
		.alpha_mode = material->properties.alpha_mode,
		.alpha_cutoff = material->properties.alpha_cutoff,
		.double_sided = material->properties.double_sided,
		.premultiplied_base_color = premultiplied_base_color,
	};
}

RenderableDrawClass classify_renderable(const RenderableDefinition& renderable)
{
	const EAlphaMode alpha_mode = renderable_material_state(renderable).alpha_mode;
	if (renderable.render_on_top)
		return alpha_mode == EAlphaMode::BLEND
			? RenderableDrawClass::OVERLAY_BLENDED
			: RenderableDrawClass::OVERLAY_OPAQUE;
	return alpha_mode == EAlphaMode::BLEND
		? RenderableDrawClass::BLENDED
		: RenderableDrawClass::OPAQUE;
}

bool renderable_casts_shadow(const RenderableDefinition& renderable)
{
	return renderable.shading_mode == EShadingMode::LIT
		&& renderable.casts_shadow
		&& renderable_material_state(renderable).alpha_mode != EAlphaMode::BLEND;
}

RenderSortKey make_render_sort_key(
	const RenderableID renderable_id,
	const RenderableDefinition& renderable)
{
	const auto material = renderable_material_state(renderable);
	return {
		.render_type = renderable.pipeline_render_type,
		.shading_mode = renderable.shading_mode,
		.alpha_mode = material.alpha_mode,
		.double_sided = material.double_sided,
		.mesh_id = renderable.get_mesh_id(),
		.material_ids = renderable.get_material_ids(),
		.renderable_id = renderable_id,
	};
}

float renderable_distance_squared(
	const glm::vec3& camera_position,
	const glm::mat4& model_transform)
{
	const glm::vec3 delta = glm::vec3(model_transform[3]) - camera_position;
	return glm::dot(delta, delta);
}

void GraphicsDrawLists::rebuild(
	const std::unordered_map<RenderableID, std::unique_ptr<GraphicsRenderable>>& renderables)
{
	items.clear();
	opaque_items.clear();
	blended_items.clear();
	overlay_opaque_items.clear();
	overlay_blended_items.clear();
	shadow_items.clear();
	items.reserve(renderables.size());

	for (const auto& [id, graphics_renderable] : renderables)
	{
		const auto& definition = graphics_renderable->get_definition();
		items.push_back({
			.graphics_renderable = graphics_renderable.get(),
			.renderable = &definition,
			.material = renderable_material_state(definition),
			.sort_key = make_render_sort_key(id, definition),
		});
	}

	for (const auto& item : items)
	{
		switch (classify_renderable(*item.renderable))
		{
		case RenderableDrawClass::OPAQUE:
			opaque_items.push_back(&item);
			break;
		case RenderableDrawClass::BLENDED:
			blended_items.push_back(&item);
			break;
		case RenderableDrawClass::OVERLAY_OPAQUE:
			overlay_opaque_items.push_back(&item);
			break;
		case RenderableDrawClass::OVERLAY_BLENDED:
			overlay_blended_items.push_back(&item);
			break;
		}
		if (renderable_casts_shadow(*item.renderable))
			shadow_items.push_back(&item);
	}

	const auto state_order = [](const GraphicsDrawItem* lhs, const GraphicsDrawItem* rhs) {
		return lhs->sort_key < rhs->sort_key;
	};
	std::ranges::sort(opaque_items, state_order);
	std::ranges::sort(overlay_opaque_items, state_order);
	std::ranges::sort(shadow_items, state_order);
}
