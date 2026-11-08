#version 450

#extension GL_GOOGLE_include_directive : enable

#include "../../library/library.glsl"

layout(location=0) in vec3 in_position;
layout(location=1) in vec3 in_normal;
layout(location=3) in vec4 bone_ids;
layout(location=4) in vec4 bone_weights;

layout(location=2) out vec3 surface_normal;
layout(location=4) out vec3 frag_pos;

layout(set=RASTERIZATION_PER_RENDERABLE_FRAME_SET_OFFSET, binding=RASTERIZATION_OBJECT_DATA_BINDING) uniform ObjectDataBuffer
{
	ObjectData data;
} object_data;

layout(set=RASTERIZATION_PER_RENDERABLE_FRAME_SET_OFFSET, binding=RASTERIZATION_BONE_DATA_BINDING) readonly buffer BoneDataBuffer
{
	Bone data[];
} bone_data;

layout(set=RASTERIZATION_LOW_FREQ_SET_OFFSET, binding=RASTERIZATION_GLOBAL_DATA_BINDING) uniform GlobalDataBuffer
{
	GlobalData data;
} global_data;

mat4 get_bone_matrix(float index)
{
	return bone_data.data[int(index)].final_transform;
}

void main()
{
	const mat4 skin_matrix =
		get_bone_matrix(bone_ids.x) * bone_weights.x +
		get_bone_matrix(bone_ids.y) * bone_weights.y +
		get_bone_matrix(bone_ids.z) * bone_weights.z +
		get_bone_matrix(bone_ids.w) * bone_weights.w;
	const mat4 model_skin = object_data.data.model * skin_matrix;
	frag_pos = (model_skin * vec4(in_position, 1.0)).xyz;
	surface_normal = transpose(inverse(mat3(model_skin))) * in_normal;
	gl_Position = global_data.data.proj * global_data.data.view * vec4(frag_pos, 1.0);
}
