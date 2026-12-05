environment_map_precompute = executable(
	'environment_map_precompute',
	'environment_map_precompute.cpp',
	'../src/graphics_engine/environment_map_asset.cpp',
	'../src/graphics_engine/environment_map_processor.cpp',
	'../third_party/stb_image/stb_image.cpp',
	include_directories: [
		include_directories('../src/graphics_engine'),
		include_directories('../third_party/stb_image')],
	dependencies: [
		dependency('glm', required: true),
		dependency('stb', required: true)])

# The default lighting belongs to the engine, including library-only builds.
skybox_faces = files(
    '../resources/default/textures/skybox/right.jpg',
    '../resources/default/textures/skybox/left.jpg',
    '../resources/default/textures/skybox/top.jpg',
    '../resources/default/textures/skybox/bottom.jpg',
    '../resources/default/textures/skybox/front.jpg',
    '../resources/default/textures/skybox/back.jpg')
default_environment_lighting = custom_target(
    'default_environment_lighting',
    input: skybox_faces,
    output: 'default_environment.krisp-ibl',
    install: true,
    install_dir: get_option('datadir') / 'krisp',
    install_tag: 'engine',
    command: [environment_map_precompute, '@OUTPUT@', '@INPUT@'])

# Offline asset optimisation. Always optimized without FP contraction, like
# asset_processing, so Debug and Release builds write identical assets.
asset_optimizer_lib = static_library(
	'asset_optimizer_lib',
	'asset_optimizer/file_output.cpp',
	'asset_optimizer/gltf_asset.cpp',
	'asset_optimizer/image_asset.cpp',
	'asset_optimizer/pipeline.cpp',
	'asset_optimizer/report.cpp',
	'asset_optimizer/passes/tangent_pass.cpp',
	'asset_optimizer/passes/texture_pass.cpp',
	dependencies: [asset_processing_dep, dependency('fastgltf'), dependency('fmt'),
		dependency('nlohmann_json'), dependency('stb')],
	cpp_args: ['-ffp-contract=off'],
	override_options: ['optimization=3'])

asset_optimizer_dep = declare_dependency(
	include_directories: include_directories('asset_optimizer'),
	dependencies: [asset_processing_dep, dependency('fastgltf'), dependency('fmt')],
	link_with: asset_optimizer_lib)

asset_optimizer = executable(
	'asset_optimizer',
	'asset_optimizer/main.cpp',
	dependencies: [asset_optimizer_dep],
	override_options: ['optimization=3'])
