sources = [
	'swapchain_selection_tests.cpp',
	'window_presentation_state_tests.cpp',
	'window_geometry_tests.cpp',
	'frame_capture_tests.cpp',
	'runtime_performance_tests.cpp',
	'test_main.cpp',
	'mesh_tests.cpp',
	'game_engine_tests.cpp',
	'audio_engine_tests.cpp',
	'ecs/clickable_ecs_tests.cpp',
	'ecs/transformation_system_tests.cpp',
	'common_tests.cpp',
	'pbr_data_layout_tests.cpp',
	'point_lighting_tests.cpp',
	'light_source_tests.cpp',
	'gui_panel_tests.cpp',
	'imgui_context_tests.cpp',
	'ui_frame_tests.cpp',
	'ui_texture_registry_tests.cpp',
	'scene_resources_tests.cpp',
	'save_file_store_tests.cpp',
	'graphics_settings_tests.cpp',
	'resource_loader_tests.cpp',
	'asset_processing_tangent_tests.cpp',
	'asset_processing_texture_tests.cpp',
	'asset_registry_tests.cpp',
	'asset_package_tests.cpp',
	'kasset_tests.cpp',
	'render_frame_tests.cpp',
	'recording_session_tests.cpp',
	'video_recorder_tests.cpp',
	'render_draw_list_tests.cpp',
	'submission_retirement_queue_tests.cpp',
	'gpu_resource_references_tests.cpp',
	'queue_family_selection_tests.cpp',
	'graphics_buffer_tests.cpp',
	'environment_map_processor_tests.cpp',
	'camera_tests.cpp',
	'game_objects_tests.cpp',
	'math_tests.cpp',
	'collider_tests.cpp',
	'mock_graphics_engine.hpp',
	'object_tests.cpp',
	'ecs/tile_system_tests.cpp',
	'ecs/equipment_tests.cpp',
	'ecs/renderable_system_tests.cpp',
	'scale_gizmo_tests.cpp']

sources += ['serializer_tests.cpp']
sources += ['ecs/physics_tests.cpp']
sources += ['ecs/skeletal_tests.cpp']

exec = executable(
	'krisp_tests',
	sources,
	dependencies: [krisp_core, dependency('gtest')],
	link_depends: krisp_runtime,
	cpp_args: [
		'-DTEST_SOURCE_DIR="@0@"'.format(meson.project_source_root()),
		'-DTEST_BUILD_DIR="@0@"'.format(meson.project_build_root())],
	install_dir: install_dir)

test('krisp_tests', exec, args: ['--gtest_brief=1'])
test('pack_kasset', find_program('python3'),
	args: [files('test_pack_kasset.py'), '-q'])

test('benchmark_statistics', find_program('python3'),
    workdir: meson.project_source_root(),
    args: ['-m', 'unittest', 'discover', '-s', meson.current_source_dir(), '-p', 'test_benchmark_statistics.py', '-q'])
test('benchmark_runner', find_program('python3'),
    workdir: meson.project_source_root(),
    args: ['-m', 'unittest', 'discover', '-s', meson.current_source_dir(), '-p', 'test_benchmark_runner.py', '-q'])

test('benchmark_assets', find_program('python3'),
    workdir: meson.project_source_root(),
    args: ['-m', 'unittest', 'discover', '-s', meson.current_source_dir(), '-p', 'test_benchmark_assets.py', '-q'])

test('rendering_fidelity_tools', find_program('python3'),
    workdir: meson.project_source_root(),
    args: ['-m', 'unittest', 'discover', '-s', meson.current_source_dir(), '-p', 'test_rendering_fidelity.py', '-q'])

foreach fidelity_test : ['test_fidelity_assets.py', 'test_fidelity_references.py', 'test_fidelity_report_references.py', 'test_baseline_cache.py']
    test(fidelity_test, find_program('python3'),
        workdir: meson.project_source_root(),
        args: ['-m', 'unittest', 'discover', '-s', meson.current_source_dir(), '-p', fidelity_test, '-q'])
endforeach

# The developer command line runs in its uv environment, which provides click.
uv = find_program('uv', required: false)
if uv.found()
    test('krisp_cli', uv,
        workdir: meson.project_source_root(),
        args: ['run', '--quiet', '--frozen', '--project', meson.project_source_root(), 'python', '-m', 'unittest',
            'discover', '-s', meson.current_source_dir(), '-p', 'test_krisp_cli.py', '-q'])
endif

executable('window_lifecycle_integration', 'window_lifecycle_integration.cpp',
    dependencies: krisp_core, link_depends: krisp_runtime)

asset_optimizer_tests = executable(
	'asset_optimizer_tests',
	'asset_optimizer_tests.cpp',
	'test_main.cpp',
	dependencies: [krisp_core, asset_optimizer_dep, dependency('gtest')],
	link_depends: krisp_runtime,
	cpp_args: [
		'-DTEST_SOURCE_DIR="@0@"'.format(meson.project_source_root()),
		'-DTEST_BUILD_DIR="@0@"'.format(meson.project_build_root())])
# The command-line cases run the asset_optimizer executable.
test('asset_optimizer', asset_optimizer_tests, args: ['--gtest_brief=1'], depends: [asset_optimizer])
