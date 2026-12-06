sources = files(
	'ImGui/imgui_impl_vulkan.cpp',
	'ImGui/imgui_impl_glfw.cpp')

imgui_include = include_directories('ImGui')

# Dear ImGui core is third-party code and always optimized, matching the
# Release Conan dependencies it replaces. See ImGui/README.md for updates.
imgui_core_objects = static_library(
	'third_party_imgui_core_objects',
	'ImGui/imgui.cpp',
	'ImGui/imgui_draw.cpp',
	'ImGui/imgui_tables.cpp',
	'ImGui/imgui_widgets.cpp',
	'ImGui/krisp_imgui_context.cpp',
	build_by_default: false,
	include_directories: imgui_include,
	override_options: ['optimization=3'])

# Image decoding and tangent generation are resource-loading work, which is
# always optimized, including Debug.
resource_loading_objects = static_library(
	'third_party_resource_loading_objects',
	'stb_image/stb_image.cpp',
	'MikkTSpace/mikktspace.c',
	build_by_default: false,
	dependencies: conan_dependencies,
	override_options: ['optimization=3'])

third_party_libs = static_library(
	'third_party_libs',
	sources,
	objects: [
		resource_loading_objects.extract_all_objects(recursive: false),
		imgui_core_objects.extract_all_objects(recursive: false),
	],
	include_directories: imgui_include,
	install: true,
	install_tag: 'engine',
	dependencies: conan_dependencies)

# Image decoding and MikkTSpace alone, for tools that do not link the engine.
third_party_resource_loading_dep = declare_dependency(
	include_directories: include_directories('.'),
	link_with: resource_loading_objects)

third_party_libs_dep = declare_dependency(
	include_directories: [include_directories('.'), imgui_include],
	link_with: third_party_libs)

third_party_header_files = files(
	'ImGui/imconfig.h',
	'ImGui/imgui.h',
	'ImGui/imgui_internal.h',
	'ImGui/imstb_rectpack.h',
	'ImGui/imstb_textedit.h',
	'ImGui/imstb_truetype.h',
	'ImGui/imgui_impl_glfw.h',
	'ImGui/imgui_impl_vulkan.h',
	'MikkTSpace/mikktspace.h')

install_data(third_party_header_files,
	install_dir: 'include/krisp',
	preserve_path: true,
	install_tag: 'engine')
