#include "ui_frame_builder.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>


void UiTextureTable::declare_renderer(ImGuiIO& io, ImGuiPlatformIO& platform_io)
{
	io.BackendRendererName = "krisp_ui_renderer";
	io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures;
	platform_io.Renderer_TextureMaxWidth = MAX_TEXTURE_SIZE;
	platform_io.Renderer_TextureMaxHeight = MAX_TEXTURE_SIZE;
}

void UiTextureTable::shutdown(ImGuiIO& io, ImGuiPlatformIO& platform_io)
{
	for (ImTextureData* texture : platform_io.Textures)
	{
		if (texture->RefCount != 1 || texture->Status == ImTextureStatus_Destroyed)
			continue;
		texture->SetTexID(ImTextureID_Invalid);
		texture->SetStatus(ImTextureStatus_Destroyed);
	}
	entries.clear();
	io.BackendRendererName = nullptr;
	io.BackendFlags &= ~(ImGuiBackendFlags_RendererHasVtxOffset | ImGuiBackendFlags_RendererHasTextures);
}

void UiTextureTable::process_requests(ImGuiPlatformIO& platform_io)
{
	for (ImTextureData* texture : platform_io.Textures)
	{
		const UiTextureKey key = UiTextureKeys::atlas(texture->UniqueID);
		const auto entry = std::ranges::find(entries, key, &UiTextureEntry::key);
		switch (texture->Status)
		{
			case ImTextureStatus_WantCreate:
			case ImTextureStatus_WantUpdates:
			{
				auto pixels = std::make_shared<UiTexturePixels>();
				pixels->format = texture->Format;
				pixels->width = texture->Width;
				pixels->height = texture->Height;
				const auto* source = static_cast<const unsigned char*>(texture->GetPixels());
				pixels->pixels.assign(source, source + texture->GetSizeInBytes());
				UiTextureEntry updated{ key, next_version++, std::move(pixels) };
				if (entry == entries.end())
					entries.push_back(std::move(updated));
				else
					*entry = std::move(updated);
				texture->SetTexID(key);
				texture->SetStatus(ImTextureStatus_OK);
				break;
			}
			case ImTextureStatus_WantDestroy:
				// A texture is marked for destruction only after a frame that no
				// longer uses it, so the newest frame cannot reference it.
				if (entry != entries.end())
					entries.erase(entry);
				texture->SetTexID(ImTextureID_Invalid);
				texture->SetStatus(ImTextureStatus_Destroyed);
				break;
			case ImTextureStatus_OK:
			case ImTextureStatus_Destroyed:
				break;
		}
	}
}

UiFramePtr snapshot_ui_frame(
	const ImDrawData& draw_data,
	const UiTextureTable& textures,
	UiImageRequests image_requests,
	const std::uint64_t observed_feedback_sequence)
{
	auto frame = std::make_shared<UiFrame>();
	frame->display_pos = draw_data.DisplayPos;
	frame->display_size = draw_data.DisplaySize;
	frame->framebuffer_scale = draw_data.FramebufferScale;
	frame->textures = textures.get_entries();
	frame->image_requests = std::move(image_requests);
	frame->observed_feedback_sequence = observed_feedback_sequence;
	frame->draw_lists.reserve(draw_data.CmdLists.Size);
	for (const ImDrawList* source : draw_data.CmdLists)
	{
		UiDrawListPtr list(source->CloneOutput());
		for (ImDrawCmd& command : list->CmdBuffer)
		{
			if (command.UserCallback)
				throw std::logic_error("snapshot_ui_frame: UI draw callbacks cannot run on the UI renderer");
			command.TexRef = ImTextureRef(command.GetTexID());
		}
		frame->draw_lists.push_back(std::move(list));
	}
	return frame;
}
