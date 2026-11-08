#version 450

#include "../../library/library.glsl"


// keep in mind that some types such as dvec3 uses 2 slots therefore we need the next layout location to be 2 indices after
layout(location=0) in vec3 in_position;
layout(location=1) in vec3 in_normal;
layout(location=3) in vec4 bone_ids;
layout(location=4) in vec4 bone_weights;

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
	// this is blending the different transforms together, the reason it works is because...
	// 1. the bone weights are normalized
	// 2. Matrices are linear => Av + Bv = (A + B)v
	mat4 skin_matrix =
		get_bone_matrix(bone_ids.x) * bone_weights.x + 
		get_bone_matrix(bone_ids.y) * bone_weights.y + 
		get_bone_matrix(bone_ids.z) * bone_weights.z + 
		get_bone_matrix(bone_ids.w) * bone_weights.w;
	const mat4 model_skin = object_data.data.model * skin_matrix;
	const vec3 frag_pos = (model_skin * vec4(in_position, 1.0)).xyz;
	const vec3 skinned_normal = normalize(transpose(inverse(mat3(model_skin))) * in_normal);

    gl_Position = global_data.data.proj * global_data.data.view
		* vec4(frag_pos + skinned_normal * STENCIL_OFFSET, 1.0);
}
