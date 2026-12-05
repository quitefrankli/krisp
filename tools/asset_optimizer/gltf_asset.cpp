#include "gltf_asset.hpp"
#include "file_output.hpp"
#include "optimizer_error.hpp"

#include "asset_processing/asset_processing_error.hpp"
#include "asset_processing/meshopt.hpp"

#include <fastgltf/core.hpp>
#include <fmt/core.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <numeric>
#include <string_view>

namespace AssetOptimizer
{
namespace
{
using fastgltf::Extensions;

constexpr Extensions DECODED_EXTENSIONS = Extensions::EXT_meshopt_compression
	| Extensions::KHR_meshopt_compression
	| Extensions::KHR_mesh_quantization
	| Extensions::MSFT_texture_dds;

// Extensions the optimiser keeps when writing. Any other used extension would be
// dropped silently by the writer, so documents using one are rejected.
constexpr std::array<std::string_view, 2> PRESERVED_EXTENSIONS{
	"KHR_mesh_quantization",
	"MSFT_texture_dds",
};
constexpr std::array<std::string_view, 2> MESHOPT_EXTENSIONS{
	"EXT_meshopt_compression",
	"KHR_meshopt_compression",
};

constexpr std::string_view GENERATOR = "krisp asset_optimizer";

std::span<const std::byte> resident_bytes(const fastgltf::DataSource& source)
{
	return std::visit(fastgltf::visitor{
		[](const auto&) -> std::span<const std::byte>
		{
			throw OptimizerError("glTF data source is not resident");
		},
		[](const fastgltf::sources::Fallback&) -> std::span<const std::byte> { return {}; },
		[](const fastgltf::sources::Array& array) -> std::span<const std::byte>
		{
			return { array.bytes.data(), array.bytes.size_bytes() };
		},
		[](const fastgltf::sources::Vector& vector) -> std::span<const std::byte>
		{
			return { vector.bytes.data(), vector.bytes.size() };
		},
		[](const fastgltf::sources::ByteView& view) -> std::span<const std::byte> { return view.bytes; },
	}, source);
}

std::span<const std::byte> checked_subspan(
	const std::span<const std::byte> bytes, const size_t offset, const size_t length, const std::string_view what)
{
	if (offset > bytes.size() || length > bytes.size() - offset)
		throw OptimizerError(fmt::format("{} is outside its buffer", what));
	return bytes.subspan(offset, length);
}

AssetProcessing::MeshoptMode meshopt_mode(const fastgltf::MeshoptCompressionMode mode)
{
	switch (mode)
	{
	case fastgltf::MeshoptCompressionMode::Attributes: return AssetProcessing::MeshoptMode::Attributes;
	case fastgltf::MeshoptCompressionMode::Triangles: return AssetProcessing::MeshoptMode::Triangles;
	case fastgltf::MeshoptCompressionMode::Indices: return AssetProcessing::MeshoptMode::Indices;
	}
	throw OptimizerError("unknown meshopt compression mode");
}

AssetProcessing::MeshoptFilter meshopt_filter(const fastgltf::MeshoptCompressionFilter filter)
{
	switch (filter)
	{
	case fastgltf::MeshoptCompressionFilter::None: return AssetProcessing::MeshoptFilter::None;
	case fastgltf::MeshoptCompressionFilter::Octahedral: return AssetProcessing::MeshoptFilter::Octahedral;
	case fastgltf::MeshoptCompressionFilter::Quaternion: return AssetProcessing::MeshoptFilter::Quaternion;
	case fastgltf::MeshoptCompressionFilter::Exponential: return AssetProcessing::MeshoptFilter::Exponential;
	case fastgltf::MeshoptCompressionFilter::Color: return AssetProcessing::MeshoptFilter::Color;
	}
	throw OptimizerError("unknown meshopt compression filter");
}

fastgltf::MimeType sniff_mime_type(const std::span<const std::byte> bytes)
{
	const auto starts_with = [bytes](const std::string_view magic)
	{
		return bytes.size() >= magic.size() && std::memcmp(bytes.data(), magic.data(), magic.size()) == 0;
	};
	if (starts_with("\x89PNG\r\n\x1a\n"))
		return fastgltf::MimeType::PNG;
	if (starts_with("\xff\xd8\xff"))
		return fastgltf::MimeType::JPEG;
	if (starts_with("DDS "))
		return fastgltf::MimeType::DDS;
	return fastgltf::MimeType::None;
}

std::string_view image_extension(const fastgltf::MimeType mime_type)
{
	switch (mime_type)
	{
	case fastgltf::MimeType::PNG: return ".png";
	case fastgltf::MimeType::JPEG: return ".jpg";
	case fastgltf::MimeType::DDS: return ".dds";
	default: break;
	}
	throw OptimizerError("image has an unsupported format");
}

bool contains(const auto& range, const auto& value)
{
	return std::ranges::find(range, value) != std::ranges::end(range);
}

fastgltf::AccessorBoundsArray copy_bounds(const fastgltf::AccessorBoundsArray& source)
{
	fastgltf::AccessorBoundsArray copy(source.size(), source.type());
	for (size_t component = 0; component < source.size(); ++component)
	{
		if (source.isType<double>())
			copy.set<double>(component, source.get<double>(component));
		else
			copy.set<std::int64_t>(component, source.get<std::int64_t>(component));
	}
	return copy;
}

void align_to_four(std::vector<std::byte>& buffer)
{
	buffer.resize((buffer.size() + 3) & ~size_t{ 3 });
}
}

GltfAsset GltfAsset::load(const std::filesystem::path& path)
{
	const auto fail = [&path](const fastgltf::Error error)
	{
		throw OptimizerError(fmt::format("cannot load '{}': {} ({})", path.string(),
			fastgltf::getErrorMessage(error), fastgltf::getErrorName(error)));
	};
	auto data = fastgltf::GltfDataBuffer::FromPath(path);
	if (data.error() != fastgltf::Error::None)
		fail(data.error());
	fastgltf::Parser parser(DECODED_EXTENSIONS);
	auto parsed = parser.loadGltf(data.get(), path.parent_path(),
		fastgltf::Options::LoadExternalBuffers | fastgltf::Options::LoadExternalImages);
	if (parsed.error() != fastgltf::Error::None)
		fail(parsed.error());

	GltfAsset result;
	result.document = std::move(parsed.get());
	auto& document = result.document;
	for (const auto& extension : document.extensionsUsed)
		if (!contains(PRESERVED_EXTENSIONS, extension)
			&& !contains(MESHOPT_EXTENSIONS, extension))
			throw OptimizerError(fmt::format("'{}' uses unsupported extension {}", path.string(), extension));

	result.views.reserve(document.bufferViews.size());
	for (size_t index = 0; index < document.bufferViews.size(); ++index)
	{
		const auto& view = document.bufferViews[index];
		const auto label = fmt::format("buffer view {}", index);
		if (view.meshoptCompression)
		{
			const auto& compression = *view.meshoptCompression;
			if (compression.count * compression.byteStride != view.byteLength)
				throw OptimizerError(fmt::format("{} has an inconsistent decoded size", label));
			const auto compressed = checked_subspan(resident_bytes(document.buffers.at(compression.bufferIndex).data),
				compression.byteOffset, compression.byteLength, label);
			try
			{
				result.views.push_back(AssetProcessing::decode_meshopt_view(compressed, compression.count,
					compression.byteStride, meshopt_mode(compression.mode), meshopt_filter(compression.filter)));
			}
			catch (const AssetProcessingError& error)
			{
				throw OptimizerError(fmt::format("{}: {}", label, error.what()));
			}
			continue;
		}
		const auto bytes = checked_subspan(resident_bytes(document.buffers.at(view.bufferIndex).data),
			view.byteOffset, view.byteLength, label);
		result.views.emplace_back(bytes.begin(), bytes.end());
	}

	result.encoded_images.reserve(document.images.size());
	for (size_t index = 0; index < document.images.size(); ++index)
	{
		const auto& image = document.images[index];
		EncodedImage encoded;
		encoded.label = image.name.empty() ? fmt::format("image {}", index) : std::string(image.name);
		std::visit(fastgltf::visitor{
			[&](const fastgltf::sources::BufferView& view)
			{
				const auto bytes = result.view_bytes(view.bufferViewIndex);
				encoded.bytes.assign(bytes.begin(), bytes.end());
				encoded.mime_type = view.mimeType;
			},
			[&](const fastgltf::sources::Array& array)
			{
				encoded.bytes.assign(array.bytes.begin(), array.bytes.end());
				encoded.mime_type = array.mimeType;
			},
			[&](const fastgltf::sources::Vector& vector)
			{
				encoded.bytes.assign(vector.bytes.begin(), vector.bytes.end());
				encoded.mime_type = vector.mimeType;
			},
			[&](const auto&)
			{
				throw OptimizerError(fmt::format("{} is not resident", encoded.label));
			},
		}, image.data);
		if (encoded.mime_type == fastgltf::MimeType::None)
			encoded.mime_type = sniff_mime_type(encoded.bytes);
		result.encoded_images.push_back(std::move(encoded));
	}
	return result;
}

std::span<const std::byte> GltfAsset::view_bytes(const size_t view) const
{
	return views.at(view);
}

size_t GltfAsset::add_view(std::vector<std::byte> bytes, const std::optional<fastgltf::BufferTarget> target)
{
	fastgltf::BufferView view;
	view.bufferIndex = 0;
	view.byteLength = bytes.size();
	if (target)
		view.target = *target;
	document.bufferViews.push_back(std::move(view));
	views.push_back(std::move(bytes));
	return views.size() - 1;
}

const fastgltf::Accessor& GltfAsset::checked_accessor(const size_t accessor_index) const
{
	const auto& accessor = document.accessors.at(accessor_index);
	if (!accessor.bufferViewIndex || accessor.count == 0)
		return accessor;
	const auto& view = document.bufferViews.at(*accessor.bufferViewIndex);
	const size_t element = fastgltf::getElementByteSize(accessor.type, accessor.componentType);
	const size_t stride = view.byteStride.value_or(element);
	const size_t size = views.at(*accessor.bufferViewIndex).size();
	if (accessor.byteOffset > size || (accessor.count - 1) > (size - accessor.byteOffset) / stride
		|| accessor.byteOffset + (accessor.count - 1) * stride + element > size)
		throw OptimizerError(fmt::format("accessor {} is outside its buffer view", accessor_index));
	return accessor;
}

template <glm::length_t N>
size_t GltfAsset::add_float_accessor(
	const std::span<const glm::vec<N, float>> values, const std::optional<fastgltf::BufferTarget> target)
{
	const auto bytes = std::as_bytes(values);
	fastgltf::Accessor accessor;
	accessor.count = values.size();
	accessor.type = N == 2 ? fastgltf::AccessorType::Vec2
		: N == 3 ? fastgltf::AccessorType::Vec3 : fastgltf::AccessorType::Vec4;
	accessor.componentType = fastgltf::ComponentType::Float;
	if (!values.empty())
	{
		auto minimum = fastgltf::AccessorBoundsArray::ForType<double>(N);
		auto maximum = fastgltf::AccessorBoundsArray::ForType<double>(N);
		for (glm::length_t component = 0; component < N; ++component)
		{
			const auto [low, high] = std::ranges::minmax(values, {},
				[component](const auto& value) { return value[component]; });
			minimum.template set<double>(component, low[component]);
			maximum.template set<double>(component, high[component]);
		}
		accessor.min = std::move(minimum);
		accessor.max = std::move(maximum);
	}
	accessor.bufferViewIndex = add_view({ bytes.begin(), bytes.end() }, target);
	document.accessors.push_back(std::move(accessor));
	return document.accessors.size() - 1;
}

size_t GltfAsset::add_accessor(const std::span<const glm::vec2> values, const std::optional<fastgltf::BufferTarget> target)
{
	return add_float_accessor<2>(values, target);
}

size_t GltfAsset::add_accessor(const std::span<const glm::vec3> values, const std::optional<fastgltf::BufferTarget> target)
{
	return add_float_accessor<3>(values, target);
}

size_t GltfAsset::add_accessor(const std::span<const glm::vec4> values, const std::optional<fastgltf::BufferTarget> target)
{
	return add_float_accessor<4>(values, target);
}

size_t GltfAsset::add_index_accessor(const std::span<const uint32_t> indices)
{
	const auto bytes = std::as_bytes(indices);
	fastgltf::Accessor accessor;
	accessor.count = indices.size();
	accessor.type = fastgltf::AccessorType::Scalar;
	accessor.componentType = fastgltf::ComponentType::UnsignedInt;
	accessor.bufferViewIndex = add_view({ bytes.begin(), bytes.end() }, fastgltf::BufferTarget::ElementArrayBuffer);
	document.accessors.push_back(std::move(accessor));
	return document.accessors.size() - 1;
}

std::vector<std::byte> GltfAsset::dense_elements(const size_t accessor_index) const
{
	const auto& accessor = checked_accessor(accessor_index);
	const size_t element = fastgltf::getElementByteSize(accessor.type, accessor.componentType);
	std::vector<std::byte> dense(accessor.count * element);
	if (accessor.bufferViewIndex)
	{
		const auto bytes = view_bytes(*accessor.bufferViewIndex);
		const size_t stride = document.bufferViews[*accessor.bufferViewIndex].byteStride.value_or(element);
		for (size_t index = 0; index < accessor.count; ++index)
			std::memcpy(dense.data() + index * element, bytes.data() + accessor.byteOffset + index * stride, element);
	}
	if (accessor.sparse)
	{
		const auto& sparse = *accessor.sparse;
		const auto indices = view_bytes(sparse.indicesBufferView);
		const auto values = view_bytes(sparse.valuesBufferView);
		const size_t index_size = fastgltf::getComponentByteSize(sparse.indexComponentType);
		if (sparse.indicesByteOffset + sparse.count * index_size > indices.size()
			|| sparse.valuesByteOffset + sparse.count * element > values.size())
			throw OptimizerError(fmt::format("sparse accessor {} is outside its buffer views", accessor_index));
		for (size_t entry = 0; entry < sparse.count; ++entry)
		{
			uint32_t target = 0;
			for (size_t byte = 0; byte < index_size; ++byte)
				target |= std::to_integer<uint32_t>(indices[sparse.indicesByteOffset + entry * index_size + byte]) << (8 * byte);
			if (target >= accessor.count)
				throw OptimizerError(fmt::format("sparse accessor {} index is out of range", accessor_index));
			std::memcpy(dense.data() + target * element, values.data() + sparse.valuesByteOffset + entry * element, element);
		}
	}
	return dense;
}

size_t GltfAsset::add_gathered_accessor(const size_t pattern_index, const std::span<const uint32_t> sources)
{
	const auto dense = dense_elements(pattern_index);
	const auto& pattern = document.accessors[pattern_index];
	const size_t element = fastgltf::getElementByteSize(pattern.type, pattern.componentType);
	// Vertex attribute elements must start on four-byte boundaries.
	const size_t stride = (element + 3) & ~size_t{ 3 };
	std::vector<std::byte> bytes(sources.size() * stride);
	for (size_t index = 0; index < sources.size(); ++index)
	{
		if (sources[index] >= pattern.count)
			throw OptimizerError(fmt::format("vertex {} is outside accessor {}", sources[index], pattern_index));
		std::memcpy(bytes.data() + index * stride, dense.data() + sources[index] * element, element);
	}
	fastgltf::Accessor accessor;
	accessor.count = sources.size();
	accessor.type = pattern.type;
	accessor.componentType = pattern.componentType;
	accessor.normalized = pattern.normalized;
	// Gathering only repeats source elements, so the bounds still hold.
	if (pattern.min)
		accessor.min = copy_bounds(*pattern.min);
	if (pattern.max)
		accessor.max = copy_bounds(*pattern.max);
	accessor.name = pattern.name;
	const auto view = add_view(std::move(bytes), fastgltf::BufferTarget::ArrayBuffer);
	if (stride != element)
		document.bufferViews[view].byteStride = stride;
	accessor.bufferViewIndex = view;
	document.accessors.push_back(std::move(accessor));
	return document.accessors.size() - 1;
}

std::vector<uint32_t> GltfAsset::read_indices(const fastgltf::Primitive& primitive, const size_t vertex_count) const
{
	std::vector<uint32_t> indices;
	if (primitive.indicesAccessor)
	{
		indices = read_accessor<uint32_t>(*primitive.indicesAccessor);
		if (std::ranges::any_of(indices, [vertex_count](const uint32_t index) { return index >= vertex_count; }))
			throw OptimizerError("primitive index is outside its vertices");
	}
	else
	{
		indices.resize(vertex_count);
		std::iota(indices.begin(), indices.end(), 0u);
	}
	return indices;
}

void GltfAsset::remove_unused_accessors()
{
	std::vector<bool> used(document.accessors.size(), false);
	const auto mark = [&used](const size_t index) { used.at(index) = true; };
	for (const auto& mesh : document.meshes)
		for (const auto& primitive : mesh.primitives)
		{
			for (const auto& attribute : primitive.attributes)
				mark(attribute.accessorIndex);
			for (const auto& target : primitive.targets)
				for (const auto& attribute : target)
					mark(attribute.accessorIndex);
			if (primitive.indicesAccessor)
				mark(*primitive.indicesAccessor);
		}
	for (const auto& skin : document.skins)
		if (skin.inverseBindMatrices)
			mark(*skin.inverseBindMatrices);
	for (const auto& animation : document.animations)
		for (const auto& sampler : animation.samplers)
		{
			mark(sampler.inputAccessor);
			mark(sampler.outputAccessor);
		}

	std::vector<size_t> remap(document.accessors.size());
	std::vector<fastgltf::Accessor> kept;
	for (size_t index = 0; index < document.accessors.size(); ++index)
		if (used[index])
		{
			remap[index] = kept.size();
			kept.push_back(std::move(document.accessors[index]));
		}
	document.accessors = std::move(kept);
	for (auto& mesh : document.meshes)
		for (auto& primitive : mesh.primitives)
		{
			for (auto& attribute : primitive.attributes)
				attribute.accessorIndex = remap[attribute.accessorIndex];
			for (auto& target : primitive.targets)
				for (auto& attribute : target)
					attribute.accessorIndex = remap[attribute.accessorIndex];
			if (primitive.indicesAccessor)
				primitive.indicesAccessor = remap[*primitive.indicesAccessor];
		}
	for (auto& skin : document.skins)
		if (skin.inverseBindMatrices)
			skin.inverseBindMatrices = remap[*skin.inverseBindMatrices];
	for (auto& animation : document.animations)
		for (auto& sampler : animation.samplers)
		{
			sampler.inputAccessor = remap[sampler.inputAccessor];
			sampler.outputAccessor = remap[sampler.outputAccessor];
		}
}

void GltfAsset::remove_unused_images()
{
	std::vector<bool> used(document.images.size(), false);
	for (const auto& texture : document.textures)
	{
		if (texture.imageIndex)
			used.at(*texture.imageIndex) = true;
		if (texture.ddsImageIndex)
			used.at(*texture.ddsImageIndex) = true;
	}
	std::vector<size_t> remap(document.images.size());
	std::vector<fastgltf::Image> kept;
	std::vector<EncodedImage> kept_encoded;
	for (size_t index = 0; index < document.images.size(); ++index)
		if (used[index])
		{
			remap[index] = kept.size();
			kept.push_back(std::move(document.images[index]));
			kept_encoded.push_back(std::move(encoded_images[index]));
		}
	document.images = std::move(kept);
	encoded_images = std::move(kept_encoded);
	for (auto& texture : document.textures)
	{
		if (texture.imageIndex)
			texture.imageIndex = remap[*texture.imageIndex];
		if (texture.ddsImageIndex)
			texture.ddsImageIndex = remap[*texture.ddsImageIndex];
	}
}

void GltfAsset::add_extension(const std::string& name, const bool required)
{
	if (!contains(document.extensionsUsed, name))
		document.extensionsUsed.push_back(name);
	if (required && !contains(document.extensionsRequired, name))
		document.extensionsRequired.push_back(name);
}

void GltfAsset::remove_extension(const std::string& name)
{
	std::erase(document.extensionsUsed, name);
	std::erase(document.extensionsRequired, name);
}

size_t GltfAsset::write(const std::filesystem::path& path)
{
	const auto extension = path.extension();
	const bool binary = extension == ".glb";
	if (!binary && extension != ".gltf")
		throw OptimizerError(fmt::format("glTF output must be .glb or .gltf: '{}'", path.string()));

	remove_unused_accessors();
	remove_unused_images();

	// Lay out every still-referenced view in one buffer, in first-use order.
	std::vector<std::byte> buffer;
	std::vector<fastgltf::BufferView> laid_out;
	std::vector<std::optional<size_t>> remap(views.size());
	const auto place_bytes = [&](const std::span<const std::byte> bytes, const fastgltf::BufferView* source)
	{
		align_to_four(buffer);
		fastgltf::BufferView view;
		view.bufferIndex = 0;
		view.byteOffset = buffer.size();
		view.byteLength = bytes.size();
		if (source)
		{
			view.byteStride = source->byteStride;
			view.target = source->target;
			view.name = source->name;
		}
		buffer.insert(buffer.end(), bytes.begin(), bytes.end());
		laid_out.push_back(std::move(view));
		return laid_out.size() - 1;
	};
	const auto place = [&](const size_t index)
	{
		if (!remap.at(index))
			remap[index] = place_bytes(views[index], &document.bufferViews[index]);
		return *remap[index];
	};
	for (auto& accessor : document.accessors)
	{
		if (accessor.bufferViewIndex)
			accessor.bufferViewIndex = place(*accessor.bufferViewIndex);
		if (accessor.sparse)
		{
			accessor.sparse->indicesBufferView = place(accessor.sparse->indicesBufferView);
			accessor.sparse->valuesBufferView = place(accessor.sparse->valuesBufferView);
		}
	}

	size_t written = 0;
	const auto stem = path.stem().string();
	for (size_t index = 0; index < document.images.size(); ++index)
	{
		const auto& image = encoded_images.at(index);
		if (binary)
		{
			document.images[index].data = fastgltf::sources::BufferView{
				.bufferViewIndex = place_bytes(image.bytes, nullptr), .mimeType = image.mime_type };
			continue;
		}
		const auto name = fmt::format("{}_image{}{}", stem, index, image_extension(image.mime_type));
		replace_file(path.parent_path() / name, image.bytes);
		written += image.bytes.size();
		document.images[index].data = fastgltf::sources::URI{
			.fileByteOffset = 0, .uri = fastgltf::box<fastgltf::URI>(std::in_place, name), .mimeType = image.mime_type };
	}

	document.buffers.clear();
	if (!buffer.empty())
	{
		align_to_four(buffer);
		fastgltf::Buffer output;
		output.byteLength = buffer.size();
		if (binary)
			output.data = fastgltf::sources::Vector{ .bytes = std::move(buffer), .mimeType = fastgltf::MimeType::GltfBuffer };
		else
		{
			const auto name = stem + ".bin";
			replace_file(path.parent_path() / name, buffer);
			written += buffer.size();
			output.data = fastgltf::sources::URI{ .fileByteOffset = 0, .uri = fastgltf::box<fastgltf::URI>(std::in_place, name) };
		}
		document.buffers.push_back(std::move(output));
	}
	document.bufferViews = std::move(laid_out);
	for (const auto meshopt : MESHOPT_EXTENSIONS)
		remove_extension(std::string(meshopt));
	document.assetInfo.generator = GENERATOR;

	// The document now describes the written layout; drop the stale view copies.
	views.clear();
	fastgltf::Exporter exporter;
	if (binary)
	{
		auto result = exporter.writeGltfBinary(document);
		if (result.error() != fastgltf::Error::None)
			throw OptimizerError(fmt::format("cannot export '{}': {}", path.string(), fastgltf::getErrorMessage(result.error())));
		replace_file(path, result.get().output);
		return written + result.get().output.size();
	}
	auto result = exporter.writeGltfJson(document, fastgltf::ExportOptions::PrettyPrintJson);
	if (result.error() != fastgltf::Error::None)
		throw OptimizerError(fmt::format("cannot export '{}': {}", path.string(), fastgltf::getErrorMessage(result.error())));
	const auto& json = result.get().output;
	replace_file(path, std::as_bytes(std::span(json)));
	return written + json.size();
}
}
