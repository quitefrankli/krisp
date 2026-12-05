#pragma once

// Builds GLB test fixtures from the glTF fixtures in test/data.

#include <resource_paths.hpp>

#include <glm/glm.hpp>
#include <nlohmann/json.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

namespace GltfTestWriter
{
inline std::vector<unsigned char> decode_base64(const std::string_view encoded)
{
	constexpr std::string_view ALPHABET =
		"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::vector<unsigned char> bytes;
	uint32_t value = 0;
	int bits = 0;
	for (const char character : encoded)
	{
		const auto digit = ALPHABET.find(character);
		if (digit == std::string_view::npos)
			break;
		value = (value << 6) | static_cast<uint32_t>(digit);
		bits += 6;
		if (bits >= 8)
		{
			bits -= 8;
			bytes.push_back(static_cast<unsigned char>(value >> bits));
		}
	}
	return bytes;
}

// A glTF document whose buffers are merged into one GLB binary chunk (buffer 0).
struct GlbAsset
{
	nlohmann::json document;
	std::vector<unsigned char> bin;

	size_t append(const void* data, const size_t size)
	{
		bin.resize((bin.size() + 3) & ~size_t(3), 0);
		const size_t offset = bin.size();
		const auto* bytes = static_cast<const unsigned char*>(data);
		bin.insert(bin.end(), bytes, bytes + size);
		return offset;
	}

	// Appends a buffer view holding the bytes and returns its index.
	size_t add_view(const void* data, const size_t size)
	{
		document["bufferViews"].push_back({ { "buffer", 0 },
			{ "byteOffset", append(data, size) }, { "byteLength", size } });
		return document["bufferViews"].size() - 1;
	}

	unsigned char* accessor_data(const size_t accessor_index)
	{
		const auto& accessor = document["accessors"].at(accessor_index);
		const auto& view = document["bufferViews"].at(accessor["bufferView"].get<size_t>());
		return bin.data() + view.value("byteOffset", size_t(0)) + accessor.value("byteOffset", size_t(0));
	}

	// Points an accessor at new, tightly packed values; vec3 values get bounds.
	template <typename T>
	void replace_accessor(const size_t accessor_index, const std::vector<T>& values, const int component_type)
	{
		auto& accessor = document["accessors"].at(accessor_index);
		accessor["bufferView"] = add_view(values.data(), values.size() * sizeof(T));
		accessor["count"] = values.size();
		accessor["componentType"] = component_type;
		accessor.erase("byteOffset");
		accessor.erase("min");
		accessor.erase("max");
		if constexpr (std::is_same_v<T, glm::vec3>)
		{
			glm::vec3 lower = values.front(), upper = values.front();
			for (const auto& value : values)
			{
				lower = glm::min(lower, value);
				upper = glm::max(upper, value);
			}
			accessor["min"] = { lower.x, lower.y, lower.z };
			accessor["max"] = { upper.x, upper.y, upper.z };
		}
	}
};

inline GlbAsset load_glb_template(const std::string_view filename)
{
	const auto template_path = ResourcePaths::get_model(filename);
	GlbAsset asset;
	std::ifstream(template_path) >> asset.document;
	std::vector<size_t> buffer_offsets;
	for (const auto& buffer : asset.document["buffers"])
	{
		const auto uri = buffer.at("uri").get<std::string>();
		std::vector<unsigned char> bytes;
		if (uri.starts_with("data:"))
			bytes = decode_base64(std::string_view(uri).substr(uri.find(',') + 1));
		else
		{
			std::ifstream input(template_path.parent_path() / uri, std::ios::binary);
			bytes.assign(std::istreambuf_iterator<char>(input), {});
		}
		buffer_offsets.push_back(asset.append(bytes.data(), bytes.size()));
	}
	for (auto& view : asset.document["bufferViews"])
	{
		view["byteOffset"] = view.value("byteOffset", size_t(0))
			+ buffer_offsets.at(view["buffer"].get<size_t>());
		view["buffer"] = 0;
	}
	asset.document["buffers"] = nlohmann::json::array({ nlohmann::json::object() });
	return asset;
}

inline void write_glb(const std::filesystem::path& path, GlbAsset asset)
{
	asset.bin.resize((asset.bin.size() + 3) & ~size_t(3), 0);
	asset.document["buffers"][0]["byteLength"] = asset.bin.size();
	std::string json = asset.document.dump();
	json.resize((json.size() + 3) & ~size_t(3), ' ');

	std::ofstream output(path, std::ios::binary);
	const auto write_u32 = [&output](const uint32_t value)
	{
		output.write(reinterpret_cast<const char*>(&value), sizeof(value));
	};
	write_u32(0x46546C67); // "glTF"
	write_u32(2);
	write_u32(static_cast<uint32_t>(12 + 8 + json.size() + 8 + asset.bin.size()));
	write_u32(static_cast<uint32_t>(json.size()));
	write_u32(0x4E4F534A); // "JSON"
	output.write(json.data(), static_cast<std::streamsize>(json.size()));
	write_u32(static_cast<uint32_t>(asset.bin.size()));
	write_u32(0x004E4942); // "BIN\0"
	output.write(reinterpret_cast<const char*>(asset.bin.data()),
		static_cast<std::streamsize>(asset.bin.size()));
}

// A curved 3x3 vertex grid whose U coordinate mirrors at the centre column, so
// tangent handedness flips there and MikkTSpace splits the seam vertices.
struct MirroredGrid
{
	std::vector<glm::vec3> positions;
	std::vector<glm::vec2> texcoords;
	std::vector<uint32_t> indices;
};

inline MirroredGrid mirrored_grid()
{
	MirroredGrid grid;
	for (int y = 0; y < 3; ++y)
		for (int x = 0; x < 3; ++x)
		{
			grid.positions.emplace_back(x, y, 0.3f * static_cast<float>((x - 1) * (x - 1) + x * y));
			grid.texcoords.emplace_back(0.5f * static_cast<float>(std::abs(x - 1)), 0.5f * static_cast<float>(y));
		}
	for (uint32_t y = 0; y < 2; ++y)
		for (uint32_t x = 0; x < 2; ++x)
		{
			const uint32_t corner = y * 3 + x;
			grid.indices.insert(grid.indices.end(), { corner, corner + 1, corner + 4, corner, corner + 4, corner + 3 });
		}
	return grid;
}
}
