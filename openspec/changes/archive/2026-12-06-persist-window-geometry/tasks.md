# Tasks

## 1. Window geometry unit

- [x] 1.1 Add `src/window_geometry.{hpp,cpp}` (registered in `src/meson.build`) with `WindowGeometry`, `WorkArea`, `load_window_geometry`, `save_window_geometry` and `resolve_window_geometry` as specified in design.md decision 2; verify `meson compile -C build/debug -j 6 sandbox` succeeds.
- [x] 1.2 Add `test/window_geometry_tests.cpp` (registered in `test/meson.build`) covering: save/load round-trip; missing file → empty; malformed YAML, missing field and non-positive size → empty with no throw; no saved geometry → default size centred on the primary area; saved geometry on a disconnected monitor → centred on primary; partial overlap above the threshold → moved inside its work area; oversized geometry → clamped and shifted inside the area; second monitor kept when it has the largest overlap. Verify with `meson test -C build/debug -j 6` (brief output).

## 2. Window integration

- [x] 2.1 Extend `App::Window` with an optional geometry-file parameter. At creation, collect monitor work areas (primary first), resolve the target geometry, create the window at the resolved size, set the restored position before it is shown, and maximise after the first show when the saved state was maximised (design.md decision 4). Keep `Window(false)` / `MockWindow` free of GLFW and file access. Verify the build and existing tests pass.
- [x] 2.2 Track the restored rectangle with window position and size callbacks that are installed at creation and ignore updates while maximised or minimised, and save `{restored, maximized}` in `~App::Window` before the window is destroyed (design.md decisions 5–6). Verify by launching sandbox, moving and resizing, quitting, and checking that `~/.config/sandbox/window.yaml` holds the expected values; then maximise, quit, and check that the file keeps the pre-maximise rectangle with `maximized: true`.
- [ ] 2.3 In `GameEngine`, pass `ResourcePaths::get_user_config_path("window.yaml")` only when both `runtime_options.width` and `runtime_options.height` are unset (design.md decision 3). Verify that a run with an explicit size (e.g. the rendering-fidelity worker or a benchmark worker with width/height) leaves an existing `window.yaml` unchanged and opens at the requested size.
- [x] 2.4 Remove `Config::get_window_pos()` and its `window.cpp` use, so default placement comes from `resolve_window_geometry`; verify with `rg -n "get_window_pos|window_pos" src applications test configs` returning nothing and the build succeeding.

## 3. Cleanup and documentation

- [x] 3.1 Confirm `configs/imgui.ini` is unreferenced (`rg -n "configs/imgui|imgui.ini" --glob '!build/**'` shows only the user-config path in the GUI manager). It is untracked and gitignored (`configs/*`), so it is a local leftover, not repository content; it is left for the user to remove.
- [x] 3.2 Update the configuration bullet in `docs/ASSETS.md` to say the user config directory holds `imgui.ini` (UI layout) and `window.yaml` (window geometry, ignored for explicitly sized runs, deleting it resets placement); verify the paragraph matches the implemented behaviour.
- [x] 3.3 Add a `docs/TODO.md` entry: on a move to native Wayland (GLFW 3.4 `GLFW_PLATFORM_WAYLAND`), skip position restore and keep size and maximised restore; verify the entry is present.

## 4. End-to-end verification on the desktop

- [x] 4.1 On the GNOME (XWayland) session, relaunch sandbox after moving it to a distinctive position and confirm it reopens there (`xwininfo -name sandbox | rg Absolute` matches the saved `x`/`y` within decoration tolerance). If the window manager ignores the pre-show position, apply the design.md fallback (set the position again after `glfwShowWindow`) and recheck.
- [x] 4.2 Relaunch sandbox five times without touching the window and confirm the position and size don't drift; confirm the ImGui dock layout and panel visibility come back unchanged at the restored size (workspace-layout requirement).
- [x] 4.3 Edit `window.yaml` to put the window far off-screen (e.g. `x: 10000`) and confirm sandbox opens centred on the primary monitor; replace the file with invalid YAML and confirm startup succeeds with a logged warning and default geometry.
