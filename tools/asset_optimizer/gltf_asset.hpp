#pragma once

// An editable glTF document whose buffer views and images are owned, decoded
// byte arrays. Passes read and replace data through this class; writing lays
// out a fresh buffer containing only what the document still references.

#include <fastgltf/core.hpp>
#include <fastgltf/tools.hpp>
#include <fastgltf/glm_element_traits.hpp>
#include <glm/glm.hpp>

#include <cstddef>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace AssetOptimizer
{
struct EncodedImage
{
	std::vector<std::byte> bytes;
	fastgltf::MimeType mime_type = fastgltf::MimeType::None;
	// Source URI or image name, used in reports.
	std::string label;
};

class GltfAsset
{
public:
	static GltfAsset load(const std::filesystem::path& path);

	// Writes .glb (everything embedded) or .gltf (sibling .bin and image files)
	// and returns the number of bytes written. Writing rewrites the document into
	// its output layout, so it is the last operation on an asset.
	size_t write(const std::filesystem::path& path);

	fastgltf::Asset& asset() { return document; }
	const fastgltf::Asset& asset() const { return document; }

	std::span<const std::byte> view_bytes(size_t view) const;
	size_t add_view(std::vector<std::byte> bytes, std::optional<fastgltf::BufferTarget> target = std::nullopt);

	template <typename T>
	std::vector<T> read_accessor(size_t accessor_index) const
	{
		const auto& accessor = checked_accessor(accessor_index);
		std::vector<T> values(accessor.count);
		fastgltf::copyFromAccessor<T>(document, accessor, values.data(), ViewAdapter{ *this });
		return values;
	}

	// Add tightly packed float accessors with min/max bounds.
	size_t add_accessor(std::span<const glm::vec2> values, std::optional<fastgltf::BufferTarget> target);
	size_t add_accessor(std::span<const glm::vec3> values, std::optional<fastgltf::BufferTarget> target);
	size_t add_accessor(std::span<const glm::vec4> values, std::optional<fastgltf::BufferTarget> target);
	size_t add_index_accessor(std::span<const uint32_t> indices);

	// Tightly packed raw elements of an accessor (sparse values applied).
	std::vector<std::byte> dense_elements(size_t accessor_index) const;
	// Adds an accessor like `pattern` (type, component type, normalisation,
	// bounds) holding `count` elements gathered from `pattern_index` by source.
	size_t add_gathered_accessor(size_t pattern_index, std::span<const uint32_t> sources);
	// Indices of a primitive, or 0..count-1 when it has none.
	std::vector<uint32_t> read_indices(const fastgltf::Primitive& primitive, size_t vertex_count) const;

	std::vector<EncodedImage>& images() { return encoded_images; }
	const std::vector<EncodedImage>& images() const { return encoded_images; }

	void add_extension(const std::string& name, bool required);
	void remove_extension(const std::string& name);

private:
	struct ViewAdapter
	{
		const GltfAsset& owner;
		std::span<const std::byte> operator()(const fastgltf::Asset&, size_t view) const
		{
			return owner.view_bytes(view);
		}
	};

	const fastgltf::Accessor& checked_accessor(size_t accessor_index) const;
	void remove_unused_accessors();
	void remove_unused_images();
	template <glm::length_t N>
	size_t add_float_accessor(std::span<const glm::vec<N, float>> values, std::optional<fastgltf::BufferTarget> target);

	fastgltf::Asset document;
	std::vector<std::vector<std::byte>> views;
	std::vector<EncodedImage> encoded_images;
};

}
