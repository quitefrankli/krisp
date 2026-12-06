#include "ui_texture_registry.hpp"

#include <algorithm>
#include <exception>
#include <unordered_set>


void UiTextureRegistry::accept(const UiFrame& frame, const SubmissionSerial newest_submission)
{
	Retired retired;
	accept_textures(frame, retired);
	accept_texture_preview(frame);
	accept_render_slice(frame);
	retire_observed_images(frame, retired);
	if (!retired.textures.empty() || !retired.owners.empty())
		retirements.enqueue(newest_submission, std::move(retired));
}

void UiTextureRegistry::accept_textures(const UiFrame& frame, Retired& retired)
{
	std::unordered_set<UiTextureKey> present;
	for (const UiTextureEntry& entry : frame.textures)
	{
		present.insert(entry.key);
		auto& texture = atlas[entry.key];
		if (texture.texture && texture.version == entry.version)
			continue;
		const UiRendererTexture created = backend.create_texture(*entry.pixels);
		if (texture.texture)
			retired.textures.push_back(texture.texture);
		texture = { entry.version, created };
		++generation;
	}
	for (auto texture = atlas.begin(); texture != atlas.end();)
	{
		if (present.contains(texture->first))
		{
			++texture;
			continue;
		}
		retired.textures.push_back(texture->second.texture);
		texture = atlas.erase(texture);
		++generation;
	}
}

void UiTextureRegistry::accept_texture_preview(const UiFrame& frame)
{
	const MaterialHandle& requested = frame.image_requests.texture_preview;
	const bool unchanged = requested
		? preview_owner && preview_owner->get_id() == requested->get_id()
		: !preview_owner;
	if (unchanged)
		return;

	// The replaced image stays resolvable until a frame built after the UI
	// applied the replacing feedback arrives.
	if (preview_key)
	{
		pending_images.push_back({ feedback.sequence + 1, *preview_key, images.at(*preview_key), std::move(preview_owner) });
		preview_key.reset();
	}
	preview_owner = requested;
	feedback.texture_preview.reset();
	if (requested)
	{
		UiTexturePreviewResult result{ requested->get_id() };
		try
		{
			const auto image = backend.create_material_image(requested);
			const UiTextureKey key = next_image_key++;
			images.emplace(key, image.texture);
			preview_key = key;
			result.image = UiImage{ key, image.width, image.height };
			++generation;
		}
		catch (const std::exception& error)
		{
			result.error = error.what();
		}
		feedback.texture_preview = std::move(result);
	}
	feedback_changed = true;
}

void UiTextureRegistry::accept_render_slice(const UiFrame& frame)
{
	if (frame.image_requests.render_slice == render_slice)
		return;
	render_slice = frame.image_requests.render_slice;
	backend.select_render_slice(render_slice);
	feedback.render_slice.reset();
	if (render_slice != UiRenderSlice::NONE && render_slice_key)
		feedback.render_slice = UiImage{ *render_slice_key, render_slice_image->width, render_slice_image->height };
	feedback_changed = true;
}

void UiTextureRegistry::retire_observed_images(const UiFrame& frame, Retired& retired)
{
	std::erase_if(pending_images, [&](PendingImage& pending)
	{
		if (pending.replaced_in_sequence > frame.observed_feedback_sequence)
			return false;
		images.erase(pending.key);
		retired.textures.push_back(pending.texture);
		retired.owners.push_back(std::move(pending.owner));
		++generation;
		return true;
	});
}

void UiTextureRegistry::set_buffer_capacities(std::vector<UiBufferCapacity> capacities)
{
	if (capacities == feedback.buffer_capacities)
		return;
	feedback.buffer_capacities = std::move(capacities);
	feedback_changed = true;
}

void UiTextureRegistry::set_render_slice_image(std::optional<UiRendererBackend::Image> image)
{
	if (render_slice_key)
		images.erase(*render_slice_key);
	render_slice_key.reset();
	render_slice_image = image;
	if (image)
	{
		render_slice_key = next_image_key++;
		images.emplace(*render_slice_key, image->texture);
	}
	++generation;
	feedback.render_slice.reset();
	if (render_slice != UiRenderSlice::NONE && render_slice_key)
		feedback.render_slice = UiImage{ *render_slice_key, image->width, image->height };
	feedback_changed = true;
}

UiRendererTexture UiTextureRegistry::resolve(const UiTextureKey key) const
{
	if (UiTextureKeys::is_atlas(key))
	{
		const auto found = atlas.find(key);
		return found == atlas.end() ? 0 : found->second.texture;
	}
	const auto found = images.find(key);
	return found == images.end() ? 0 : found->second;
}

UiRendererFeedbackPtr UiTextureRegistry::take_feedback()
{
	if (!feedback_changed)
		return nullptr;
	feedback_changed = false;
	++feedback.sequence;
	return std::make_shared<const UiRendererFeedback>(feedback);
}

void UiTextureRegistry::release_completed(const SubmissionSerial completed)
{
	for (auto& retired : retirements.release_completed(completed))
		destroy(std::move(retired));
}

void UiTextureRegistry::release_all()
{
	for (auto& retired : retirements.release_all())
		destroy(std::move(retired));
	Retired live;
	for (const auto& [_, texture] : atlas)
		live.textures.push_back(texture.texture);
	for (auto& pending : pending_images)
	{
		live.textures.push_back(pending.texture);
		live.owners.push_back(std::move(pending.owner));
	}
	if (preview_key)
		live.textures.push_back(images.at(*preview_key));
	live.owners.push_back(std::move(preview_owner));
	atlas.clear();
	images.clear();
	pending_images.clear();
	preview_key.reset();
	render_slice_key.reset();
	render_slice_image.reset();
	++generation;
	destroy(std::move(live));
}

void UiTextureRegistry::destroy(Retired retired)
{
	for (const UiRendererTexture texture : retired.textures)
		backend.destroy_texture(texture);
}
