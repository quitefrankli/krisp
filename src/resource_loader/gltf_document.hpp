#pragma once

// Internal to the resource loader: the decoded glTF document shared by the
// mesh, material and animation import paths.

#include "resource_loader.hpp"

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <fmt/core.h>

#include <cstddef>
#include <span>
#include <string>
#include <variant>
#include <vector>

struct GltfDocument
{
	// Every buffer and image source is resident: external URIs are replaced
	// by sources::ByteView into external_files while reading the document.
	fastgltf::Asset asset;
	// Contents of external buffer and image files, owned for the asset's views.
	std::vector<std::vector<unsigned char>> external_files;
	// Meshopt-decoded bytes per buffer view; empty for uncompressed views.
	std::vector<std::vector<std::byte>> decoded_views;
	// Original URI per image, empty for embedded images; used as a texture source label.
	std::vector<std::string> image_uris;
};

namespace GltfImport
{
// Bytes of a resident buffer, image or bufferView data source.
inline std::span<const std::byte> source_bytes(const fastgltf::DataSource& source)
{
	return std::visit(fastgltf::visitor{
		[](const auto&) -> std::span<const std::byte>
		{
			throw ResourceLoadError("ResourceLoader: glTF data source is not resident");
		},
		[](const fastgltf::sources::Array& array) -> std::span<const std::byte>
		{
			return { array.bytes.data(), array.bytes.size_bytes() };
		},
		[](const fastgltf::sources::Vector& vector) -> std::span<const std::byte>
		{
			return { vector.bytes.data(), vector.bytes.size() };
		},
		[](const fastgltf::sources::ByteView& view) -> std::span<const std::byte>
		{
			return view.bytes;
		},
	}, source);
}

// Bytes of one buffer view, using the meshopt-decoded copy when the view is compressed.
inline std::span<const std::byte> buffer_view_bytes(const GltfDocument& document, const size_t view_index)
{
	const auto& view = document.asset.bufferViews.at(view_index);
	if (view.meshoptCompression)
		return document.decoded_views.at(view_index);
	const auto buffer = source_bytes(document.asset.buffers.at(view.bufferIndex).data);
	if (view.byteOffset > buffer.size() || view.byteLength > buffer.size() - view.byteOffset)
		throw ResourceLoadError("ResourceLoader: buffer view is outside its buffer");
	return buffer.subspan(view.byteOffset, view.byteLength);
}

// Encoded image file bytes (PNG, JPEG, DDS, ...); not decoded into pixels.
inline std::span<const std::byte> image_bytes(const GltfDocument& document, const size_t image_index)
{
	const auto& image = document.asset.images.at(image_index);
	if (const auto* view = std::get_if<fastgltf::sources::BufferView>(&image.data))
		return buffer_view_bytes(document, view->bufferViewIndex);
	return source_bytes(image.data);
}

// Adapter for fastgltf accessor tools (copyFromAccessor, iterateAccessor, ...).
struct BufferDataAdapter
{
	const GltfDocument& document;

	std::span<const std::byte> operator()(const fastgltf::Asset&, const size_t view_index) const
	{
		return buffer_view_bytes(document, view_index);
	}
};

// Converts an optional glTF index to the -1 sentinel used by provenance records.
inline int index_or_none(const fastgltf::optional<size_t>& index)
{
	return index ? static_cast<int>(*index) : -1;
}

inline std::string error_message(const fastgltf::Error error)
{
	return fmt::format("{} ({})", fastgltf::getErrorMessage(error), fastgltf::getErrorName(error));
}
}
