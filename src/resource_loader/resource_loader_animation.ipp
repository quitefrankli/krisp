#include "resource_loader.hpp"
#include "gltf_document.hpp"
#include "identifications.hpp"
#include "entity_component_system/ecs.hpp"

#include <glm/glm.hpp>

#include <map>
#include <stdexcept>
#include <vector>

struct SamplerKey
{
	glm::vec4 value{0.0f};
	glm::vec4 in_tangent{0.0f};
	glm::vec4 out_tangent{0.0f};
	float time = 0.0f;
};

struct SamplerData
{
	BoneAnimation::Interpolation interpolation = BoneAnimation::Interpolation::LINEAR;
	std::vector<SamplerKey> keys;
};

struct ImportedAnimation
{
	std::string name;
	std::vector<BoneAnimation> bone_animations;
	int source_index = -1;
};

SamplerData get_sampler_data(
	const GltfDocument& document,
	const fastgltf::AnimationSampler& sampler)
{
	SamplerData retval;
	switch (sampler.interpolation)
	{
		case fastgltf::AnimationInterpolation::Linear:
			retval.interpolation = BoneAnimation::Interpolation::LINEAR;
			break;
		case fastgltf::AnimationInterpolation::Step:
			retval.interpolation = BoneAnimation::Interpolation::STEP;
			break;
		case fastgltf::AnimationInterpolation::CubicSpline:
			retval.interpolation = BoneAnimation::Interpolation::CUBIC_SPLINE;
			break;
	}

	const auto& accessors = document.asset.accessors;
	if (sampler.inputAccessor >= accessors.size())
		throw ResourceLoadError("ResourceLoader: invalid input accessor");
	if (sampler.outputAccessor >= accessors.size())
		throw ResourceLoadError("ResourceLoader: invalid output accessor");
	const auto& input_accessor = accessors[sampler.inputAccessor];
	const auto& output_accessor = accessors[sampler.outputAccessor];

	if (input_accessor.componentType != fastgltf::ComponentType::Float
		|| input_accessor.type != fastgltf::AccessorType::Scalar)
		throw ResourceLoadError("ResourceLoader: only float scalar input accessors are supported");
	const bool vec3_output = output_accessor.type == fastgltf::AccessorType::Vec3;
	if (output_accessor.componentType != fastgltf::ComponentType::Float
		|| (!vec3_output && output_accessor.type != fastgltf::AccessorType::Vec4))
		throw ResourceLoadError("ResourceLoader: only float vec3 and vec4 output accessors are supported");

	const size_t outputs_per_key = retval.interpolation == BoneAnimation::Interpolation::CUBIC_SPLINE ? 3 : 1;
	if (output_accessor.count != input_accessor.count * outputs_per_key)
		throw ResourceLoadError("ResourceLoader: animation output count does not match its interpolation mode");

	const auto times = GltfImport::read_accessor<float>(document, GltfImport::checked_accessor(
		document, sampler.inputAccessor, fastgltf::AccessorType::Scalar,
		"ResourceLoader: only float scalar input accessors are supported"));
	std::vector<glm::vec4> values;
	if (vec3_output)
	{
		const auto vec3_values = GltfImport::read_vec3(document, sampler.outputAccessor);
		values.reserve(vec3_values.size());
		for (const auto& value : vec3_values)
			values.emplace_back(value, 0.0f);
	}
	else
		values = GltfImport::read_vec4(document, sampler.outputAccessor);

	retval.keys.reserve(times.size());
	for (size_t i = 0; i < times.size(); ++i)
	{
		SamplerKey key;
		key.time = times[i];
		if (retval.interpolation == BoneAnimation::Interpolation::CUBIC_SPLINE)
		{
			key.in_tangent = values[i * 3];
			key.value = values[i * 3 + 1];
			key.out_tangent = values[i * 3 + 2];
		}
		else
		{
			key.value = values[i];
		}
		retval.keys.push_back(key);
	}

	return retval;
}

static std::vector<ImportedAnimation> import_animations(
	const GltfDocument& document,
	const std::vector<Bone>& initial_bones,
	const int skin_index,
	const std::vector<size_t>& source_joint_to_target,
	const int selected_animation = -1)
{
	const auto& model = document.asset;
	const auto& skin = model.skins.at(skin_index);
	if (source_joint_to_target.size() != skin.joints.size())
		throw ResourceLoadError("ResourceLoader: animation joint mapping size differs from source skin");
	std::vector<ImportedAnimation> final_animations;

	const std::map<size_t, size_t> node_to_joint = [&skin, &source_joint_to_target] {

		std::map<size_t, size_t> retval;
		for (size_t i = 0; i < skin.joints.size(); i++)
		{
			retval[skin.joints[i]] = source_joint_to_target[i];
		}
		return retval;
	}();

	const size_t first_animation = selected_animation < 0 ? 0 : static_cast<size_t>(selected_animation);
	const size_t end_animation = selected_animation < 0
		? model.animations.size() : first_animation + 1;
	for (size_t animation_index = first_animation; animation_index < end_animation; ++animation_index)
	{	
		const auto& animation = model.animations[animation_index];
		// An animation represents a collection of BoneAnimations, each of which is a collection of keyframes
		std::vector<BoneAnimation> new_bone_animations(initial_bones.size());
		for (size_t bone_idx = 0; bone_idx < initial_bones.size(); ++bone_idx)
			new_bone_animations[bone_idx].base_transform = initial_bones[bone_idx].relative_transform;
		bool has_joint_channels = false;

		for (const auto& channel : animation.channels)
		{
			if (!channel.nodeIndex || *channel.nodeIndex >= model.nodes.size())
				throw ResourceLoadError("ResourceLoader: invalid target node");

			const auto node_it = node_to_joint.find(*channel.nodeIndex);
			if (node_it == node_to_joint.end())
			{
				// glTF animations may also target helper nodes outside this skin.
				continue;
			}
			if (channel.path != fastgltf::AnimationPath::Rotation
				&& channel.path != fastgltf::AnimationPath::Translation
				&& channel.path != fastgltf::AnimationPath::Scale)
				throw ResourceLoadError("ResourceLoader: only rotation, translation and scale target paths are supported");
			has_joint_channels = true;
			const auto joint_idx = node_it->second;
			if (channel.samplerIndex >= animation.samplers.size())
				throw ResourceLoadError("ResourceLoader: invalid animation sampler");

			auto sampler_data = get_sampler_data(document, animation.samplers[channel.samplerIndex]);
			auto& bone_animation = new_bone_animations[joint_idx];
			if (channel.path == fastgltf::AnimationPath::Rotation)
			{
				for (auto& key : sampler_data.keys)
				{
					key.value = GltfImport::quaternion_to_krisp_basis(key.value);
					key.in_tangent = GltfImport::quaternion_to_krisp_basis(key.in_tangent);
					key.out_tangent = GltfImport::quaternion_to_krisp_basis(key.out_tangent);
				}
				bone_animation.rotation_track.interpolation = sampler_data.interpolation;
				for (const auto& key : sampler_data.keys)
					bone_animation.rotation_track.keys.push_back({ key.time, key.value, key.in_tangent, key.out_tangent });
			}
			else
			{
				if (channel.path == fastgltf::AnimationPath::Translation)
				{
					for (auto& key : sampler_data.keys)
					{
						key.value.x = -key.value.x;
						key.in_tangent.x = -key.in_tangent.x;
						key.out_tangent.x = -key.out_tangent.x;
					}
				}
				auto& track = channel.path == fastgltf::AnimationPath::Translation
					? bone_animation.translation_track : bone_animation.scale_track;
				track.interpolation = sampler_data.interpolation;
				for (const auto& key : sampler_data.keys)
					track.keys.push_back({ key.time, glm::vec3(key.value), glm::vec3(key.in_tangent), glm::vec3(key.out_tangent) });
			}
			for (const auto& key : sampler_data.keys)
			{
				bone_animation.animation_start_secs =
					std::min(bone_animation.animation_start_secs, key.time);
				bone_animation.animation_end_secs =
					std::max(bone_animation.animation_end_secs, key.time);
			}
		}
		if (!has_joint_channels)
			continue;

		final_animations.push_back({
			animation.name.empty() ? "Animation " + std::to_string(animation_index + 1) : animation.name,
			std::move(new_bone_animations), static_cast<int>(animation_index)
		});
	}

	return final_animations;
}
