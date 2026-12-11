#include "scene_resources.hpp"

#include "entity_component_system/ecs.hpp"
#include "resource_loader/resource_loader.hpp"
#include "resource_loader/asset_registry.hpp"
#include "serialization/resource_provenance.hpp"
#include "serialization/serialization_helpers.hpp"
#include "renderable/composited_texture_material.hpp"

#include <array>
#include <bit>
#include <fstream>
#include <limits>
#include <ranges>

namespace
{
constexpr std::array<std::byte, 8> MESH_MAGIC{std::byte{'K'}, std::byte{'R'}, std::byte{'I'}, std::byte{'S'},
                                              std::byte{'P'}, std::byte{'M'}, std::byte{'0'}, std::byte{'1'}};
constexpr std::uint32_t MESH_VERSION = 1;

// Mesh .dat files use an explicitly versioned, little-endian format rather
// than dumping C++ structs. This keeps the save independent of padding, host
// endianness, and changes to the in-memory vertex types.
enum class MeshLayout : std::uint32_t
{
	Color = 1,
	Textured = 2,
	Skinned = 3
};

bool has_key(const Deserializer &in, const std::string_view key)
{
	const auto keys = in.keys();
	return std::ranges::find(keys, key) != keys.end();
}

std::filesystem::path resource_path(const std::filesystem::path &directory, const std::string &filename,
                                    const std::string &yaml_path)
{
	// Resource names are deliberately restricted to files directly inside the
	// save directory. A crafted scene.yaml must not escape that directory.
	const std::filesystem::path relative(filename);
	if (relative.empty() || relative.is_absolute() || relative.has_parent_path() || relative.filename() != relative ||
	    relative.extension() != ".dat")
	{
		throw SerializationError("Invalid resource path at " + yaml_path);
	}
	return directory / relative;
}

std::string source_key(const ImportedResourceProvenance& source, const std::uint64_t source_id)
{
	std::string key;
	const auto append = [&key](const std::string_view value)
	{
		key += std::to_string(value.size());
		key += ':';
		key += value;
	};
	append(std::to_string(source_id));
	append(source.member);
	key += std::to_string(source.scene);
	if (source.scene < 0 && source.node < 0)
	{
		key += ':';
		key += std::to_string(source.material);
		key += ':';
		key += std::to_string(source.image);
		key += ':';
		key += std::to_string(source.texture_semantic);
		key += ':';
		key += std::to_string(source.skin);
		key += ':';
		key += std::to_string(source.animation);
	}
	return key;
}

std::string texture_source_key(const ImportedResourceProvenance& source, const std::uint64_t source_id)
{
	std::string key = std::to_string(source_id) + ':';
	key += std::to_string(source.member.size());
	key += ':';
	key += source.member;
	key += ":image:";
	key += std::to_string(source.image);
	key += ":semantic:";
	key += std::to_string(source.texture_semantic);
	return key;
}

std::string semantic_name(const ETextureSemantic semantic)
{
	switch (semantic)
	{
	case ETextureSemantic::COLOR:
		return "color";
	case ETextureSemantic::LINEAR:
		return "linear";
	case ETextureSemantic::NORMAL:
		return "normal";
	case ETextureSemantic::COUNT:
		break;
	}
	throw SerializationError("Unsupported texture semantic");
}

ETextureSemantic read_semantic(const Deserializer &in)
{
	const auto value = in.as<std::string>();
	if (value == "color")
		return ETextureSemantic::COLOR;
	if (value == "linear")
		return ETextureSemantic::LINEAR;
	if (value == "normal")
		return ETextureSemantic::NORMAL;
	throw SerializationError("Unsupported texture semantic at " + in.path());
}

std::string format_name(const ETextureFormat format)
{
	switch (format)
	{
	case ETextureFormat::RGBA8:
		return "rgba8";
	case ETextureFormat::BC3:
		return "bc3";
	case ETextureFormat::BC4:
		return "bc4";
	case ETextureFormat::BC5:
		return "bc5";
	}
	throw SerializationError("Unsupported texture format");
}

ETextureFormat read_format(const Deserializer &in)
{
	const auto value = in.as<std::string>();
	if (value == "rgba8")
		return ETextureFormat::RGBA8;
	if (value == "bc3")
		return ETextureFormat::BC3;
	if (value == "bc4")
		return ETextureFormat::BC4;
	if (value == "bc5")
		return ETextureFormat::BC5;
	throw SerializationError("Unsupported texture format at " + in.path());
}

std::string sampler_address_name(const PbrMaterial::TextureSampler::AddressMode mode)
{
	switch (mode)
	{
	case PbrMaterial::TextureSampler::AddressMode::REPEAT:
		return "repeat";
	case PbrMaterial::TextureSampler::AddressMode::CLAMP_TO_EDGE:
		return "clamp_to_edge";
	}
	throw SerializationError("Unsupported texture address mode");
}

std::string sampler_mipmap_name(const PbrMaterial::TextureSampler::MipmapMode mode)
{
	switch (mode)
	{
	case PbrMaterial::TextureSampler::MipmapMode::NONE:
		return "none";
	case PbrMaterial::TextureSampler::MipmapMode::NEAREST:
		return "nearest";
	case PbrMaterial::TextureSampler::MipmapMode::LINEAR:
		return "linear";
	}
	throw SerializationError("Unsupported texture mipmap mode");
}

std::string sampler_filter_name(const PbrMaterial::TextureSampler::FilterMode mode)
{
	switch (mode)
	{
	case PbrMaterial::TextureSampler::FilterMode::NEAREST:
		return "nearest";
	case PbrMaterial::TextureSampler::FilterMode::LINEAR:
		return "linear";
	}
	throw SerializationError("Unsupported texture filter mode");
}

PbrMaterial::TextureSampler::FilterMode read_sampler_filter(
	const Deserializer &in, const std::string_view key)
{
	const auto filter = in.read<std::string>(key);
	if (filter == "nearest")
		return PbrMaterial::TextureSampler::FilterMode::NEAREST;
	if (filter == "linear")
		return PbrMaterial::TextureSampler::FilterMode::LINEAR;
	throw SerializationError("Unsupported texture filter mode at " + in.path());
}

void write_sampler(Serializer out, const PbrMaterial::TextureSampler sampler)
{
	out.write("address_mode", sampler_address_name(sampler.address_mode));
	out.write("mag_filter", sampler_filter_name(sampler.mag_filter));
	out.write("min_filter", sampler_filter_name(sampler.min_filter));
	out.write("mipmap_mode", sampler_mipmap_name(sampler.mipmap_mode));
}

PbrMaterial::TextureSampler read_sampler(const Deserializer &in)
{
	PbrMaterial::TextureSampler sampler;
	const auto address = in.read<std::string>("address_mode");
	if (address == "repeat")
		sampler.address_mode = PbrMaterial::TextureSampler::AddressMode::REPEAT;
	else if (address == "clamp_to_edge")
		sampler.address_mode = PbrMaterial::TextureSampler::AddressMode::CLAMP_TO_EDGE;
	else
		throw SerializationError("Unsupported texture address mode at " + in.path());
	sampler.mag_filter = read_sampler_filter(in, "mag_filter");
	sampler.min_filter = read_sampler_filter(in, "min_filter");

	const auto mipmap = in.read<std::string>("mipmap_mode");
	if (mipmap == "none")
		sampler.mipmap_mode = PbrMaterial::TextureSampler::MipmapMode::NONE;
	else if (mipmap == "nearest")
		sampler.mipmap_mode = PbrMaterial::TextureSampler::MipmapMode::NEAREST;
	else if (mipmap == "linear")
		sampler.mipmap_mode = PbrMaterial::TextureSampler::MipmapMode::LINEAR;
	else
		throw SerializationError("Unsupported texture mipmap mode at " + in.path());
	return sampler;
}

std::string alpha_mode_name(const EAlphaMode mode)
{
	switch (mode)
	{
	case EAlphaMode::OPAQUE:
		return "opaque";
	case EAlphaMode::MASK:
		return "mask";
	case EAlphaMode::BLEND:
		return "blend";
	}
	throw SerializationError("Unsupported PBR alpha mode");
}

EAlphaMode read_alpha_mode(const Deserializer& in)
{
	const auto value = in.as<std::string>();
	if (value == "opaque")
		return EAlphaMode::OPAQUE;
	if (value == "mask")
		return EAlphaMode::MASK;
	if (value == "blend")
		return EAlphaMode::BLEND;
	throw SerializationError("Unsupported PBR alpha mode at " + in.path());
}

void validate_texture(const TextureMaterial &texture, const std::string &path)
{
	if (!texture.width || !texture.height || texture.channels != 4)
		throw SerializationError("Invalid generated texture dimensions at " + path);
	std::size_t mip_total = 0;
	for (const auto size : texture.mip_sizes)
	{
		if (size > std::numeric_limits<std::size_t>::max() - mip_total)
			throw SerializationError("Generated texture mip sizes overflow at " + path);
		mip_total += size;
	}
	if (!texture.mip_sizes.empty() && mip_total != texture.data_len)
		throw SerializationError("Generated texture mip sizes do not match its payload at " + path);
	if (texture.format == ETextureFormat::RGBA8)
	{
		const auto pixels = static_cast<std::size_t>(texture.width) * texture.height;
		if (pixels > std::numeric_limits<std::size_t>::max() / texture.channels ||
		    (texture.mip_sizes.empty() && pixels * texture.channels != texture.data_len))
			throw SerializationError("Invalid RGBA8 texture payload size at " + path);
	}
	else if (texture.mip_sizes.empty())
	{
		throw SerializationError("Block-compressed texture has no mip metadata at " + path);
	}
}

void append_u32(std::vector<std::byte> &bytes, const std::uint32_t value)
{
	for (unsigned shift = 0; shift < 32; shift += 8)
		bytes.push_back(static_cast<std::byte>((value >> shift) & 0xff));
}

void append_u64(std::vector<std::byte> &bytes, const std::uint64_t value)
{
	for (unsigned shift = 0; shift < 64; shift += 8)
		bytes.push_back(static_cast<std::byte>((value >> shift) & 0xff));
}

void append_float(std::vector<std::byte> &bytes, const float value)
{
	append_u32(bytes, std::bit_cast<std::uint32_t>(value));
}

template<glm::length_t Length> void append_vec(std::vector<std::byte> &bytes, const glm::vec<Length, float> &value)
{
	for (glm::length_t index = 0; index < Length; ++index)
		append_float(bytes, value[index]);
}

void write_mesh_file(const std::filesystem::path &path, const Mesh &mesh, MeshLayout layout)
{
	// Header: magic, format version, vertex layout, vertex count, and index
	// count. Vertex attributes and uint32 indices follow in layout order.
	std::vector<std::byte> bytes(MESH_MAGIC.begin(), MESH_MAGIC.end());
	append_u32(bytes, MESH_VERSION);
	append_u32(bytes, static_cast<std::uint32_t>(layout));
	append_u64(bytes, mesh.get_num_unique_vertices());
	append_u64(bytes, mesh.get_num_vertex_indices());
	if (const auto *typed = dynamic_cast<const ColorMesh *>(&mesh))
	{
		for (const auto &vertex : typed->get_vertices())
		{
			append_vec(bytes, vertex.pos);
			append_vec(bytes, vertex.normal);
		}
	}
	else if (const auto *typed = dynamic_cast<const TexMesh *>(&mesh))
	{
		for (const auto &vertex : typed->get_vertices())
		{
			append_vec(bytes, vertex.pos);
			append_vec(bytes, vertex.normal);
			append_vec(bytes, vertex.texCoord);
			append_vec(bytes, vertex.tangent);
		}
	}
	else if (const auto *typed = dynamic_cast<const SkinnedMesh *>(&mesh))
	{
		for (const auto &vertex : typed->get_vertices())
		{
			append_vec(bytes, vertex.bone_ids);
			append_vec(bytes, vertex.bone_weights);
			append_vec(bytes, vertex.pos);
			append_vec(bytes, vertex.normal);
			append_vec(bytes, vertex.texCoord);
			append_vec(bytes, vertex.tangent);
		}
	}
	else
	{
		throw SerializationError("Unsupported generated mesh type");
	}
	for (const auto index : mesh.get_indices())
		append_u32(bytes, index);

	std::ofstream stream(path, std::ios::binary | std::ios::trunc);
	if (!stream || !stream.write(reinterpret_cast<const char *>(bytes.data()), bytes.size()))
		throw SerializationError("Unable to write mesh resource: " + path.string());
}

class BinaryReader
{
public:
	explicit BinaryReader(std::vector<std::byte> bytes) : bytes(std::move(bytes)) {}

	void require_magic()
	{
		if (bytes.size() < MESH_MAGIC.size() || !std::equal(MESH_MAGIC.begin(), MESH_MAGIC.end(), bytes.begin()))
			throw SerializationError("Invalid mesh resource magic");
		offset = MESH_MAGIC.size();
	}

	std::uint32_t u32()
	{
		require(4);
		std::uint32_t value = 0;
		for (unsigned index = 0; index < 4; ++index)
			value |= std::to_integer<std::uint32_t>(bytes[offset++]) << (index * 8);
		return value;
	}

	std::uint64_t u64()
	{
		require(8);
		std::uint64_t value = 0;
		for (unsigned index = 0; index < 8; ++index)
			value |= std::to_integer<std::uint64_t>(bytes[offset++]) << (index * 8);
		return value;
	}

	float floating() { return std::bit_cast<float>(u32()); }

	template<glm::length_t Length> glm::vec<Length, float> vec()
	{
		glm::vec<Length, float> value;
		for (glm::length_t index = 0; index < Length; ++index)
			value[index] = floating();
		return value;
	}

	bool finished() const { return offset == bytes.size(); }
	std::size_t remaining() const { return bytes.size() - offset; }

private:
	void require(const std::size_t count)
	{
		// Check before every scalar read so truncated or malicious files cannot
		// make the decoder read beyond its owned byte buffer.
		if (count > bytes.size() - offset)
			throw SerializationError("Truncated mesh resource");
	}

	std::vector<std::byte> bytes;
	std::size_t offset = 0;
};

std::unique_ptr<Mesh> read_mesh_file(const std::filesystem::path &path)
{
	std::ifstream stream(path, std::ios::binary | std::ios::ate);
	if (!stream)
		throw SerializationError("Unable to open mesh resource: " + path.string());
	const auto length = stream.tellg();
	if (length < 0)
		throw SerializationError("Unable to size mesh resource: " + path.string());
	std::vector<std::byte> bytes(static_cast<std::size_t>(length));
	stream.seekg(0);
	if (!bytes.empty() && !stream.read(reinterpret_cast<char *>(bytes.data()), bytes.size()))
		throw SerializationError("Unable to read mesh resource: " + path.string());
	BinaryReader reader(std::move(bytes));
	reader.require_magic();
	if (reader.u32() != MESH_VERSION)
		throw SerializationError("Unsupported mesh resource version: " + path.string());
	const auto layout = static_cast<MeshLayout>(reader.u32());
	const auto vertex_count_u64 = reader.u64();
	const auto index_count_u64 = reader.u64();
	if (vertex_count_u64 > std::numeric_limits<std::uint32_t>::max() ||
	    index_count_u64 > std::numeric_limits<std::uint32_t>::max())
		throw SerializationError("Mesh resource count is too large: " + path.string());
	const auto vertex_count = static_cast<std::size_t>(vertex_count_u64);
	const auto index_count = static_cast<std::size_t>(index_count_u64);
	std::size_t floats_per_vertex;
	switch (layout)
	{
	case MeshLayout::Color:
		floats_per_vertex = 6;
		break;
	case MeshLayout::Textured:
		floats_per_vertex = 12;
		break;
	case MeshLayout::Skinned:
		floats_per_vertex = 20;
		break;
	default:
		throw SerializationError("Unsupported mesh resource layout: " + path.string());
	}
	if (vertex_count > std::numeric_limits<std::size_t>::max() / floats_per_vertex / sizeof(float) ||
	    index_count > std::numeric_limits<std::size_t>::max() / sizeof(std::uint32_t))
		throw SerializationError("Mesh resource size overflows address space: " + path.string());
	const auto vertex_bytes = vertex_count * floats_per_vertex * sizeof(float);
	const auto index_bytes = index_count * sizeof(std::uint32_t);
	if (vertex_bytes > std::numeric_limits<std::size_t>::max() - index_bytes ||
	    reader.remaining() != vertex_bytes + index_bytes)
		throw SerializationError("Mesh resource size mismatch: " + path.string());
	std::vector<std::uint32_t> indices;
	indices.reserve(index_count);
	if (layout == MeshLayout::Color)
	{
		ColorVertices vertices;
		vertices.reserve(vertex_count);
		for (std::size_t index = 0; index < vertex_count; ++index)
			vertices.push_back({.pos = reader.vec<3>(), .normal = reader.vec<3>()});
		for (std::size_t index = 0; index < index_count; ++index)
		{
			const auto vertex = reader.u32();
			if (vertex >= vertex_count)
				throw SerializationError("Mesh resource index is out of range: " + path.string());
			indices.push_back(vertex);
		}
		if (!reader.finished())
			throw SerializationError("Unexpected trailing mesh resource data: " + path.string());
		return std::make_unique<ColorMesh>(std::move(vertices), std::move(indices));
	}
	if (layout == MeshLayout::Textured)
	{
		TexVertices vertices;
		vertices.reserve(vertex_count);
		for (std::size_t index = 0; index < vertex_count; ++index)
			vertices.push_back({.pos = reader.vec<3>(),
			                    .normal = reader.vec<3>(),
			                    .texCoord = reader.vec<2>(),
			                    .tangent = reader.vec<4>()});
		for (std::size_t index = 0; index < index_count; ++index)
		{
			const auto vertex = reader.u32();
			if (vertex >= vertex_count)
				throw SerializationError("Mesh resource index is out of range: " + path.string());
			indices.push_back(vertex);
		}
		if (!reader.finished())
			throw SerializationError("Unexpected trailing mesh resource data: " + path.string());
		return std::make_unique<TexMesh>(std::move(vertices), std::move(indices));
	}
	if (layout == MeshLayout::Skinned)
	{
		SkinnedVertices vertices;
		vertices.reserve(vertex_count);
		for (std::size_t index = 0; index < vertex_count; ++index)
		{
			SDS::SkinnedVertex vertex;
			vertex.bone_ids = reader.vec<4>();
			vertex.bone_weights = reader.vec<4>();
			vertex.pos = reader.vec<3>();
			vertex.normal = reader.vec<3>();
			vertex.texCoord = reader.vec<2>();
			vertex.tangent = reader.vec<4>();
			vertices.push_back(vertex);
		}
		for (std::size_t index = 0; index < index_count; ++index)
		{
			const auto vertex = reader.u32();
			if (vertex >= vertex_count)
				throw SerializationError("Mesh resource index is out of range: " + path.string());
			indices.push_back(vertex);
		}
		if (!reader.finished())
			throw SerializationError("Unexpected trailing mesh resource data: " + path.string());
		return std::make_unique<SkinnedMesh>(std::move(vertices), std::move(indices));
	}
	throw SerializationError("Unsupported mesh resource layout: " + path.string());
}

std::vector<std::byte> read_payload(const std::filesystem::path &path, const std::size_t expected)
{
	std::ifstream stream(path, std::ios::binary | std::ios::ate);
	if (!stream || stream.tellg() < 0 || static_cast<std::uintmax_t>(stream.tellg()) != expected)
		throw SerializationError("Texture resource size mismatch: " + path.string());
	std::vector<std::byte> bytes(expected);
	stream.seekg(0);
	if (expected && !stream.read(reinterpret_cast<char *>(bytes.data()), expected))
		throw SerializationError("Unable to read texture resource: " + path.string());
	return bytes;
}
} // namespace

SceneResourceWriter::SceneResourceWriter(Serializer &document, const ECS &ecs, std::filesystem::path directory) :
	ecs(ecs),
	directory(std::move(directory)),
	resources(document.map("resources")),
	meshes(resources.sequence("meshes")),
	materials(resources.sequence("materials")),
	asset_sources(resources.sequence("asset_sources"))
{
}

void SceneResourceWriter::write_imported_source(
	Serializer out, const ImportedResourceProvenance& source)
{
	auto& registrations = asset_source_ids[source.source];
	const auto registration = registration_text(source);
	const auto found = std::ranges::find_if(registrations, [&](const AssetSourceDescriptor& descriptor)
	{
		if (descriptor.registration == source.registration)
			return true;
		return descriptor.registration ? std::string_view(*descriptor.registration) == registration
			: registration.empty();
	});
	std::uint64_t id;
	if (found == registrations.end())
	{
		id = next_asset_source_id++;
		auto entry = asset_sources.append_map();
		entry.write("id", id);
		entry.write("path", source.source);
		if (!registration.empty())
			entry.write("registration", registration);
		registrations.push_back({source.registration, id});
	}
	else
		id = found->id;
	out.write("source_id", id);
	if (!source.member.empty())
		out.write("member", source.member);
	out.write("kind", source.kind == EExternalResourceKind::Texture ? "texture" : "model");
	out.write("scene", source.scene);
	out.write("node", source.node);
	out.write("primitive", source.primitive);
	out.write("material", source.material);
	out.write("image", source.image);
	out.write("texture_semantic", source.texture_semantic);
	out.write("skin", source.skin);
	out.write("animation", source.animation);
}

void SceneResourceWriter::write_mesh_reference(Serializer out, const MeshID id)
{
	// Provenance is the dividing line between imported and generated data. An
	// imported resource is reproducible from its source and is therefore never
	// copied into the save directory.
	if (const auto *source = ecs.provenance().mesh(id))
	{
		write_imported_source(out.map("source"), *source);
		return;
	}
	write_generated_mesh(id);
	out.write("resource_id", id.get_underlying());
}

void SceneResourceWriter::write_material_reference(Serializer out, const MaterialID id)
{
	if (const auto* material_override = ecs.provenance().material_override(id))
	{
		write_imported_source(out.map("source"), material_override->source);
		auto saved_override = out.map("pbr_override");
		if (material_override->base_color_factor)
			Serialization::write_vec4(
				saved_override, "base_color_factor", *material_override->base_color_factor);
		if (material_override->metallic_factor)
			saved_override.write("metallic_factor", *material_override->metallic_factor);
		if (material_override->roughness_factor)
			saved_override.write("roughness_factor", *material_override->roughness_factor);
		if (material_override->normal_scale)
			saved_override.write("normal_scale", *material_override->normal_scale);
		if (material_override->alpha_mode)
			saved_override.write("alpha_mode", alpha_mode_name(*material_override->alpha_mode));
		if (material_override->alpha_cutoff)
			saved_override.write("alpha_cutoff", *material_override->alpha_cutoff);
		if (material_override->double_sided)
			saved_override.write("double_sided", *material_override->double_sided);
		if (material_override->emissive_factor)
			Serialization::write_vec3(
				saved_override, "emissive_factor", *material_override->emissive_factor);
		if (material_override->occlusion_strength)
			saved_override.write("occlusion_strength", *material_override->occlusion_strength);
		auto textures = saved_override.map("textures");
		const auto write_texture_override = [this, &textures](
			const std::string_view name,
			const std::optional<PbrTextureOverride>& texture_override)
		{
			if (!texture_override)
				return;
			auto saved = textures.map(name);
			if (texture_override->mode == PbrTextureOverride::Mode::Cleared)
			{
				saved.write("state", "cleared");
				return;
			}
			saved.write("state", "replaced");
			write_material_reference(saved.map("resource"), texture_override->texture);
			write_sampler(saved.map("sampler"), texture_override->sampler);
		};
		write_texture_override("base_color", material_override->base_color_texture);
		write_texture_override(
			"metallic_roughness", material_override->metallic_roughness_texture);
		write_texture_override("normal", material_override->normal_texture);
		write_texture_override("emissive", material_override->emissive_texture);
		write_texture_override("occlusion", material_override->occlusion_texture);
		return;
	}
	if (const auto *source = ecs.provenance().material(id))
	{
		write_imported_source(out.map("source"), *source);
		return;
	}
	write_generated_material(id);
	out.write("resource_id", id.get_underlying());
}

void SceneResourceWriter::write_generated_mesh(const MeshID id)
{
	if (!written_meshes.emplace(id, true).second)
		return;
	const auto &mesh = ecs.meshes().get(id);
	MeshLayout layout;
	if (dynamic_cast<const ColorMesh *>(&mesh))
		layout = MeshLayout::Color;
	else if (dynamic_cast<const TexMesh *>(&mesh))
		layout = MeshLayout::Textured;
	else if (dynamic_cast<const SkinnedMesh *>(&mesh))
		layout = MeshLayout::Skinned;
	else
		throw SerializationError("Unsupported generated mesh type");
	const auto filename = "mesh_" + std::to_string(id.get_underlying()) + ".dat";
	write_mesh_file(directory / filename, mesh, layout);
	auto entry = meshes.append_map();
	entry.write("id", id.get_underlying());
	entry.write("file", filename);
}

void SceneResourceWriter::write_generated_material(const MaterialID id)
{
	if (!written_materials.emplace(id, true).second)
		return;
	const auto &material = ecs.materials().get(id);
	auto entry = materials.append_map();
	entry.write("id", id.get_underlying());
	if (const auto* composition = dynamic_cast<const CompositedTextureMaterial*>(&material))
	{
		entry.write("type", "composited_texture");
		entry.write("width", composition->width);
		entry.write("height", composition->height);
		auto layers = entry.sequence("layers");
		for (const auto& layer : composition->layers)
		{
			auto saved_layer = layers.append_map();
			write_material_reference(saved_layer.map("source"), layer.source->get_id());
			Serialization::write_vec2(saved_layer, "centre", layer.centre);
			Serialization::write_vec2(saved_layer, "scale", layer.scale);
			saved_layer.write("rotation_radians", layer.rotation_radians);
			Serialization::write_vec3(saved_layer, "tint", layer.tint);
			saved_layer.write("opacity", layer.opacity);
		}
		return;
	}
	if (const auto *pbr = dynamic_cast<const PbrMaterial *>(&material))
	{
		// PBR materials are small structured values, so keeping their parameters
		// in YAML is more readable than creating another binary resource.
		entry.write("type", "pbr");
		auto parameters = entry.map("parameters");
		Serialization::write_vec4(parameters, "base_color_factor", pbr->data.base_color_factor);
		parameters.write("metallic_factor", pbr->data.metallic_factor);
		parameters.write("roughness_factor", pbr->data.roughness_factor);
		parameters.write("normal_scale", pbr->data.normal_scale);
		parameters.write("alpha_mode", alpha_mode_name(pbr->properties.alpha_mode));
		parameters.write("alpha_cutoff", pbr->properties.alpha_cutoff);
		parameters.write("double_sided", pbr->properties.double_sided);
		Serialization::write_vec3(
			parameters, "emissive_factor", pbr->properties.emissive_factor);
		parameters.write("occlusion_strength", pbr->properties.occlusion_strength);
		auto textures = entry.map("textures");
		const auto write_binding = [this, &textures](
			const std::string_view name,
			const std::optional<PbrMaterial::TextureBinding>& binding)
		{
			if (!binding)
				return;
			auto saved = textures.map(name);
			write_material_reference(saved.map("resource"), binding->texture);
			write_sampler(saved.map("sampler"), binding->sampler);
		};
		write_binding("base_color", pbr->textures.base_color);
		write_binding("metallic_roughness", pbr->textures.metallic_roughness);
		write_binding("normal", pbr->textures.normal);
		write_binding("emissive", pbr->textures.emissive);
		write_binding("occlusion", pbr->textures.occlusion);
		return;
	}
	const auto *texture = dynamic_cast<const TextureMaterial *>(&material);
	if (!texture)
		throw SerializationError("Unsupported generated material type");
	validate_texture(*texture, "generated material " + std::to_string(id.get_underlying()));
	if (texture->data_len && (!texture->data || !texture->data->get()))
		throw SerializationError("Generated texture has no pixel data");
	const auto filename = "texture_" + std::to_string(id.get_underlying()) + ".dat";
	// Generated texture payloads are already encoded according to format and mip
	// metadata. Store those bytes verbatim; scene.yaml carries their interpretation.
	std::ofstream stream(directory / filename, std::ios::binary | std::ios::trunc);
	if (!stream ||
	    (texture->data_len && !stream.write(reinterpret_cast<const char *>(texture->data->get()), texture->data_len)))
		throw SerializationError("Unable to write texture resource: " + filename);
	entry.write("type", "texture");
	entry.write("file", filename);
	entry.write("data_len", texture->data_len);
	entry.write("width", texture->width);
	entry.write("height", texture->height);
	entry.write("channels", texture->channels);
	entry.write("format", format_name(texture->format));
	entry.write("semantic", semantic_name(texture->semantic));
	entry.write("source", texture->source);
	auto mips = entry.sequence("mip_sizes");
	for (const auto size : texture->mip_sizes)
		mips.append(size);
}

SceneResourceReader::SceneResourceReader(ECS &ecs, std::filesystem::path directory) :
	ecs(ecs), directory(std::move(directory))
{
}

ImportedResourceProvenance SceneResourceReader::read_imported_source(const Deserializer& in) const
{
	const auto source_id = in.read<std::uint64_t>("source_id");
	const auto found = asset_sources.find(source_id);
	if (found == asset_sources.end())
		throw SerializationError("Unknown asset source ID at " + in.path());
	auto source = found->second;
	if (has_key(in, "member"))
		source.member = in.read<std::string>("member");
	if (has_key(in, "kind"))
	{
		const auto kind = in.read<std::string>("kind");
		if (kind != "model" && kind != "texture")
			throw SerializationError("Unsupported external resource kind at " + in.path());
		source.kind = kind == "texture" ? EExternalResourceKind::Texture : EExternalResourceKind::Model;
	}
	if (has_key(in, "scene")) source.scene = in.read<int>("scene");
	if (has_key(in, "node")) source.node = in.read<int>("node");
	if (has_key(in, "primitive")) source.primitive = in.read<int>("primitive");
	if (has_key(in, "material")) source.material = in.read<int>("material");
	if (has_key(in, "image")) source.image = in.read<int>("image");
	if (has_key(in, "texture_semantic")) source.texture_semantic = in.read<int>("texture_semantic");
	if (has_key(in, "skin")) source.skin = in.read<int>("skin");
	if (has_key(in, "animation")) source.animation = in.read<int>("animation");
	return source;
}

void SceneResourceReader::load_model_source(const Deserializer &source)
{
	const auto provenance = read_imported_source(source);
	const auto key = source_key(provenance, source.read<std::uint64_t>("source_id"));
	if (imported_models.contains(key))
		return;
	imported_models.emplace(key, ecs.assets().restore_model(ecs, provenance));
}

void SceneResourceReader::prepare(const Deserializer &document)
{
	if (has_key(document, "resources"))
	{
		const auto saved_resources = document.child("resources");
		if (has_key(saved_resources, "asset_sources"))
			for (const auto& entry : saved_resources.child("asset_sources").elements())
			{
				const auto id = entry.read<std::uint64_t>("id");
				ImportedResourceProvenance source{.source = entry.read<std::string>("path")};
				if (has_key(entry, "registration"))
					source.registration = std::make_shared<const std::string>(
						entry.read<std::string>("registration"));
				if (!asset_sources.emplace(id, std::move(source)).second)
					throw SerializationError("Duplicate asset source ID at " + entry.path());
			}
	}
	// First restore imported model sources. Loading one model may register its
	// meshes, materials, skeletons, and animations together, so each model/scene
	// pair is loaded at most once even if many saved references point into it.
	const auto ecs_document = has_key(document, "ecs") ? document.child("ecs") : document;
	if (has_key(ecs_document, "skeletal_system"))
		for (const auto &entry : ecs_document.child("skeletal_system").elements())
			if (has_key(entry, "imported_source"))
			{
				const auto source = entry.child("imported_source");
				const auto provenance = read_imported_source(source);
				if (!ecs.provenance().find_skeleton(provenance))
					load_model_source(source);
			}
	if (has_key(ecs_document, "renderable_system"))
		for (const auto &entry : ecs_document.child("renderable_system").elements())
		{
			const auto mesh = entry.child("mesh");
			if (has_key(mesh, "source"))
			{
				const auto source = read_imported_source(mesh.child("source"));
				if (source.kind == EExternalResourceKind::Model &&
				    !ecs.provenance().find_mesh(ecs.meshes(), source))
					load_model_source(mesh.child("source"));
			}
			for (const auto &material : entry.child("materials").elements())
				if (has_key(material, "source"))
				{
					const auto source = read_imported_source(material.child("source"));
					if (source.kind == EExternalResourceKind::Model &&
					    !ecs.provenance().find_material(ecs.materials(), source))
						load_model_source(material.child("source"));
				}
		}

	// Generated resources are reconstructed before component systems deserialize.
	// The maps retain owning handles and also preserve sharing between renderables.
	const auto saved_resources = document.child("resources");
	for (const auto &entry : saved_resources.child("meshes").elements())
	{
		const auto id = entry.read<std::uint64_t>("id");
		const auto file = resource_path(directory, entry.read<std::string>("file"), entry.child("file").path());
		if (!meshes.emplace(id, ecs.meshes().add(read_mesh_file(file))).second)
			throw SerializationError("Duplicate generated mesh resource at " + entry.path());
	}
	for (const auto &entry : saved_resources.child("materials").elements())
	{
		const auto id = entry.read<std::uint64_t>("id");
		std::unique_ptr<Material> material;
		const auto type = entry.read<std::string>("type");
		if (type == "pbr")
			continue;
		else if (type == "texture")
		{
			auto texture = std::make_unique<TextureMaterial>();
			texture->data_len = entry.read<std::size_t>("data_len");
			texture->width = entry.read<std::uint32_t>("width");
			texture->height = entry.read<std::uint32_t>("height");
			texture->channels = entry.read<std::uint32_t>("channels");
			texture->format = read_format(entry.child("format"));
			texture->semantic = read_semantic(entry.child("semantic"));
			texture->source = entry.read<std::string>("source");
			for (const auto &mip : entry.child("mip_sizes").elements())
				texture->mip_sizes.push_back(mip.as<std::size_t>());
			validate_texture(*texture, entry.path());
			const auto file = resource_path(directory, entry.read<std::string>("file"), entry.child("file").path());
			// Unlike externally loaded images, this payload has no loader/cache owner.
			// OwnedTextureData keeps the restored bytes alive with the material.
			texture->data = std::make_unique<OwnedTextureData>(read_payload(file, texture->data_len));
			material = std::move(texture);
		}
		else if (type == "composited_texture")
		{
			continue;
		}
		else
		{
			throw SerializationError("Unsupported generated material type at " + entry.path());
		}
		if (!materials.emplace(id, ecs.materials().add(std::move(material))).second)
			throw SerializationError("Duplicate generated material resource at " + entry.path());
	}
	for (const auto& entry : saved_resources.child("materials").elements())
	{
		if (entry.read<std::string>("type") != "composited_texture")
			continue;
		const auto id = entry.read<std::uint64_t>("id");
		std::vector<TextureCompositionLayer> layers;
		for (const auto& saved_layer : entry.child("layers").elements())
		{
			layers.push_back({
				.source = read_material_reference(saved_layer.child("source")),
				.centre = Serialization::read_vec2(saved_layer, "centre"),
				.scale = Serialization::read_vec2(saved_layer, "scale"),
				.rotation_radians = saved_layer.read<float>("rotation_radians"),
				.tint = Serialization::read_vec3(saved_layer, "tint"),
				.opacity = saved_layer.read<float>("opacity"),
			});
		}
		auto composition = std::make_unique<CompositedTextureMaterial>(
			entry.read<std::uint32_t>("width"), entry.read<std::uint32_t>("height"),
			std::move(layers));
		if (!materials.emplace(id, ecs.materials().add(std::move(composition))).second)
			throw SerializationError("Duplicate generated material resource at " + entry.path());
	}
	for (const auto& entry : saved_resources.child("materials").elements())
	{
		if (entry.read<std::string>("type") != "pbr")
			continue;
		const auto id = entry.read<std::uint64_t>("id");
		const auto parameters = entry.child("parameters");
		const auto textures = entry.child("textures");
		const auto read_binding = [this, &textures](const std::string_view name)
			-> std::optional<PbrMaterial::TextureBinding>
		{
			if (!has_key(textures, name))
				return std::nullopt;
			const auto saved = textures.child(name);
			const auto owner = read_material_reference(saved.child("resource"));
			return PbrMaterial::TextureBinding{
				owner->get_id(), read_sampler(saved.child("sampler")) };
		};
		PbrMaterial::TextureSlots slots{
			.base_color = read_binding("base_color"),
			.metallic_roughness = read_binding("metallic_roughness"),
			.normal = read_binding("normal"),
			.emissive = read_binding("emissive"),
			.occlusion = read_binding("occlusion"),
		};
		try
		{
			auto material = std::make_unique<PbrMaterial>(
				Serialization::read_vec4(parameters, "base_color_factor"),
				parameters.read<float>("metallic_factor"),
				parameters.read<float>("roughness_factor"),
				std::move(slots),
				parameters.read<float>("normal_scale"),
				PbrMaterial::Properties{
					.alpha_mode = read_alpha_mode(parameters.child("alpha_mode")),
					.alpha_cutoff = parameters.read<float>("alpha_cutoff"),
					.double_sided = parameters.read<bool>("double_sided"),
					.emissive_factor = Serialization::read_vec3(
						parameters, "emissive_factor"),
					.occlusion_strength = parameters.read<float>("occlusion_strength"),
				});
			if (!materials.emplace(id, ecs.materials().add(std::move(material))).second)
				throw SerializationError("Duplicate generated material resource at " + entry.path());
		}
		catch (const std::invalid_argument& error)
		{
			throw SerializationError(
				"Invalid PBR material at " + entry.path() + ": " + error.what());
		}
	}
}

MeshHandle SceneResourceReader::read_mesh_reference(const Deserializer &in)
{
	if (has_key(in, "resource_id"))
	{
		const auto id = in.read<std::uint64_t>("resource_id");
		if (!meshes.contains(id))
			throw SerializationError("Missing generated mesh resource at " + in.path());
		return meshes.at(id);
	}
	const auto source = read_imported_source(in.child("source"));
	if (source.kind != EExternalResourceKind::Model)
		throw SerializationError("Mesh source is not an external model at " + in.path());
	const auto id = ecs.provenance().find_mesh(ecs.meshes(), source);
	if (!id)
		throw SerializationError("Missing imported mesh resource at " + in.path());
	return ecs.meshes().acquire(*id);
}

MaterialHandle SceneResourceReader::read_material_reference(const Deserializer &in)
{
	if (has_key(in, "resource_id"))
	{
		const auto id = in.read<std::uint64_t>("resource_id");
		if (!materials.contains(id))
			throw SerializationError("Missing generated material resource at " + in.path());
		return materials.at(id);
	}
	const auto source = read_imported_source(in.child("source"));
	if (has_key(in, "pbr_override"))
	{
		if (source.kind != EExternalResourceKind::Model)
			throw SerializationError("PBR override source is not a model at " + in.path());
		const auto source_id = ecs.provenance().find_material(
			ecs.materials(), source);
		if (!source_id)
			throw SerializationError("Missing imported PBR override source at " + in.path());
		const auto* base = dynamic_cast<const PbrMaterial*>(
			&ecs.materials().get(*source_id));
		if (!base)
			throw SerializationError("PBR override source has the wrong type at " + in.path());
		const auto saved_override = in.child("pbr_override");
		ImportedPbrMaterialOverride material_override{
			.source = source,
			.original = {
				.base_color_factor = base->data.base_color_factor,
				.metallic_factor = base->data.metallic_factor,
				.roughness_factor = base->data.roughness_factor,
				.normal_scale = base->data.normal_scale,
				.properties = base->properties,
				.textures = base->textures,
			},
		};
		auto base_color_factor = base->data.base_color_factor;
		auto metallic_factor = base->data.metallic_factor;
		auto roughness_factor = base->data.roughness_factor;
		auto normal_scale = base->data.normal_scale;
		auto properties = base->properties;
		if (has_key(saved_override, "base_color_factor"))
			material_override.base_color_factor = base_color_factor
				= Serialization::read_vec4(saved_override, "base_color_factor");
		if (has_key(saved_override, "metallic_factor"))
			material_override.metallic_factor = metallic_factor
				= saved_override.read<float>("metallic_factor");
		if (has_key(saved_override, "roughness_factor"))
			material_override.roughness_factor = roughness_factor
				= saved_override.read<float>("roughness_factor");
		if (has_key(saved_override, "normal_scale"))
			material_override.normal_scale = normal_scale
				= saved_override.read<float>("normal_scale");
		if (has_key(saved_override, "alpha_mode"))
			material_override.alpha_mode = properties.alpha_mode
				= read_alpha_mode(saved_override.child("alpha_mode"));
		if (has_key(saved_override, "alpha_cutoff"))
			material_override.alpha_cutoff = properties.alpha_cutoff
				= saved_override.read<float>("alpha_cutoff");
		if (has_key(saved_override, "double_sided"))
			material_override.double_sided = properties.double_sided
				= saved_override.read<bool>("double_sided");
		if (has_key(saved_override, "emissive_factor"))
			material_override.emissive_factor = properties.emissive_factor
				= Serialization::read_vec3(saved_override, "emissive_factor");
		if (has_key(saved_override, "occlusion_strength"))
			material_override.occlusion_strength = properties.occlusion_strength
				= saved_override.read<float>("occlusion_strength");

		auto slots = base->textures;
		const auto textures = saved_override.child("textures");
		const auto read_texture_override = [this, &textures](
			const std::string_view name,
			std::optional<PbrMaterial::TextureBinding>& slot,
			std::optional<PbrTextureOverride>& texture_override)
		{
			if (!has_key(textures, name))
				return;
			const auto saved = textures.child(name);
			const auto state = saved.read<std::string>("state");
			if (state == "cleared")
			{
				slot.reset();
				texture_override = PbrTextureOverride{
					.mode = PbrTextureOverride::Mode::Cleared };
				return;
			}
			if (state != "replaced")
				throw SerializationError("Invalid PBR texture override at " + saved.path());
			const auto owner = read_material_reference(saved.child("resource"));
			const auto sampler = read_sampler(saved.child("sampler"));
			slot = PbrMaterial::TextureBinding{ owner->get_id(), sampler };
			texture_override = PbrTextureOverride{
				.mode = PbrTextureOverride::Mode::Replaced,
				.texture = owner->get_id(),
				.sampler = sampler,
			};
		};
		read_texture_override("base_color", slots.base_color,
			material_override.base_color_texture);
		read_texture_override("metallic_roughness", slots.metallic_roughness,
			material_override.metallic_roughness_texture);
		read_texture_override("normal", slots.normal, material_override.normal_texture);
		read_texture_override("emissive", slots.emissive,
			material_override.emissive_texture);
		read_texture_override("occlusion", slots.occlusion,
			material_override.occlusion_texture);
		try
		{
			auto owner = ecs.materials().add(std::make_unique<PbrMaterial>(
				base_color_factor, metallic_factor, roughness_factor,
				std::move(slots), normal_scale, properties));
			ecs.provenance().register_material_override(
				owner->get_id(), std::move(material_override));
			return owner;
		}
		catch (const std::invalid_argument& error)
		{
			throw SerializationError(
				"Invalid PBR material override at " + in.path() + ": " + error.what());
		}
	}
	if (source.kind == EExternalResourceKind::Texture)
	{
		const auto semantic = static_cast<ETextureSemantic>(source.texture_semantic);
		if (semantic < ETextureSemantic::COLOR || semantic >= ETextureSemantic::COUNT)
			throw SerializationError("Invalid external texture semantic at " + in.path());
		const auto source_entry = in.child("source");
		const auto key = texture_source_key(
			source, source_entry.read<std::uint64_t>("source_id"));
		if (!imported_textures.contains(key))
			imported_textures.emplace(
				key, ecs.assets().restore_texture(ecs, source));
		return imported_textures.at(key);
	}
	const auto id = ecs.provenance().find_material(ecs.materials(), source);
	if (!id)
		throw SerializationError("Missing imported material resource at " + in.path());
	return ecs.materials().acquire(*id);
}

void SceneResourceReader::register_renderable_id(const RenderableID saved, const RenderableID restored)
{
	if (!renderable_ids.emplace(saved, restored).second)
		throw SerializationError("Duplicate saved renderable ID " + std::to_string(saved.get_underlying()));
}

void SceneResourceReader::register_skeleton_id(const SkeletonID saved, const SkeletonID restored)
{
	if (!skeleton_ids.emplace(saved, restored).second)
		throw SerializationError("Duplicate saved skeleton ID " + std::to_string(saved.get_underlying()));
}

RenderableID SceneResourceReader::read_renderable_id(const RenderableID saved) const
{
	const auto found = renderable_ids.find(saved);
	if (found == renderable_ids.end())
		throw SerializationError("Unknown saved renderable ID " + std::to_string(saved.get_underlying()));
	return found->second;
}

ResourceLoader::LoadedAnimations SceneResourceReader::restore_animations(
	const ImportedResourceProvenance& source, const SkeletonID skeleton)
{
	return ecs.assets().restore_animations(ecs, source, skeleton);
}

SkeletonID SceneResourceReader::read_skeleton_id(const SkeletonID saved) const
{
	const auto found = skeleton_ids.find(saved);
	if (found == skeleton_ids.end())
		throw SerializationError("Unknown saved skeleton ID " + std::to_string(saved.get_underlying()));
	return found->second;
}
