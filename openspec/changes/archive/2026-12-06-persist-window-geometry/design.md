# Design

## Context

- `GameEngine` constructs `App::Window(runtime_options.width.value_or(1400), runtime_options.height.value_or(800))` before the graphics engine and ImGui exist. `App::Window` creates the GLFW window hidden (`GLFW_VISIBLE=false`), positions it from `Config::get_window_pos()` (a `default.yaml` key no shipped config sets, so effectively x=10, y=50), and `GameEngine::run()` shows it later.
- ImGui settings (`imgui.ini`, including the `[KrispPanel]` visibility handler) are already loaded after window creation and saved in `~GraphicsEngineGuiManager` and on ImGui's periodic autosave. The workspace-layout requirement describes this existing behaviour; it needs verification, not new code.
- GLFW is 3.3.8, built X11-only. Every GLFW window call happens on the main thread, inside `poll_events()`.
- `MockWindow` uses the protected `Window(false)` constructor and must stay unaffected.
- Per-application user configuration lives in `ResourcePaths::get_user_config_path()` (`$XDG_CONFIG_HOME/<app>/`).

## Goals / Non-Goals

**Goals:**
- Keep the validation logic (off-screen and oversize handling) a pure function that can be unit tested without a display.
- Keep the persistence policy (whether to persist, and where) in `GameEngine`, and the mechanism (apply, track, save) in `App::Window`.

**Non-Goals:**
- Native Wayland support or `xdg-session-management`.
- Multi-viewport ImGui windows; fullscreen or monitor selection.
- Saving geometry on abnormal termination (crash or kill).

## Decisions

### 1. A separate `window.yaml`, not a section in `imgui.ini`
The window is created before ImGui loads its settings, and runs with `ui=false` have no ImGui at all. A separate file read by the window keeps the dependency direction clean (window doesn't depend on GUI). *Alternative*: a custom `[KrispWindow]` ImGui settings handler. Rejected: it would require creating the window first and then moving it, which causes a visible jump.

Format (yaml-cpp, already used by `Config`):
```yaml
x: 120
y: 80
width: 1600
height: 900
maximized: false
```
All fields are required; a missing or non-integer field, or a width/height of zero or less, makes the whole file invalid and triggers the fallback. No version field: early development, no compatibility promise.

### 2. A small `WindowGeometry` unit with pure functions
New `src/window_geometry.{hpp,cpp}`:
- `struct WindowGeometry { int x, y, width, height; bool maximized; }` and `struct WorkArea { int x, y, width, height; }`.
- `std::optional<WindowGeometry> load_window_geometry(const std::filesystem::path&)` returns empty for a missing file; for an unreadable or invalid file it logs a warning and returns empty.
- `void save_window_geometry(const std::filesystem::path&, const WindowGeometry&)` creates parent directories; on failure it logs and does not throw (shutdown path).
- `WindowGeometry resolve_window_geometry(std::optional<WindowGeometry> saved, int default_width, int default_height, std::span<const WorkArea> work_areas)`, where `work_areas[0]` is the primary monitor:
  - no saved geometry → default size centred on the primary work area;
  - otherwise find the work area with the largest overlap. If the overlap is smaller than a minimum visible region (title-bar-sized, e.g. 64x32 logical px), centre on the primary area; else keep the saved position;
  - clamp the size to the chosen work area, then shift the position so the window lies inside it;
  - with no work areas (should not happen with a real display), return the saved or default geometry unchanged.

This keeps all branching testable. `App::Window` only collects `glfwGetMonitorWorkarea` results and applies the result. *Alternative*: put the logic inside `window.cpp`. Rejected: it would need a display to test.

### 3. `GameEngine` decides policy and passes an optional path
`App::Window` gains a constructor parameter `std::optional<std::filesystem::path> geometry_file`. `GameEngine` passes `ResourcePaths::get_user_config_path("window.yaml")` only when `runtime_options.width` and `runtime_options.height` are both unset; otherwise it passes nothing and the window behaves as now, except that default placement becomes centred. *Alternative*: a new `RuntimeOptions.persist_window_geometry` flag. Rejected for now: an explicit size already marks every deterministic run (benchmarks, rendering fidelity, frame-capture tests), and a second switch would be redundant. It's easy to add if an application wants a fixed default size that still persists.

`interactive` is not used as the gate: it controls input handling, and interactive benchmark runs already pass explicit sizes.

### 4. Startup sequence in `App::Window`
```
saved   = geometry_file ? load_window_geometry(*geometry_file) : nullopt
areas   = work areas of all connected monitors (primary first)
target  = resolve_window_geometry(saved, width, height, areas)
create window at target.width x target.height       // hidden (GLFW_VISIBLE=false), as now
glfwSetWindowPos(target.x, target.y)                // restored rect, before first show
show(): glfwShowWindow, then glfwMaximizeWindow if target.maximized
```
Monitors can only be queried after `glfwInit`, which already happens before window creation. Maximising happens after the first show, not via the `GLFW_MAXIMIZED` creation hint: verified on GNOME/XWayland, a window mapped maximised is un-maximised to the work-area origin because the window manager never saw its restored position. The trade-off is that a maximised window briefly appears at its restored size first.

### 5. Track the restored rectangle with callbacks
GLFW can't report the restored rectangle while a window is maximised or minimised. `App::Window` keeps `WindowGeometry restored` and updates it from `glfwSetWindowPosCallback` / `glfwSetWindowSizeCallback` only while `GLFW_MAXIMIZED` and `GLFW_ICONIFIED` are both false. It installs these callbacks itself at window creation (not in `setup_callbacks`), so tracking is independent of `IWindowCallbacks`. The callbacks must not overwrite the user-pointer contract: they use the same `glfwGetWindowUserPointer` → `App::Window*` lookup as the existing callbacks.

### 6. Save in `~App::Window`
Before `glfwDestroyWindow`, if a geometry file is set, write `{restored, maximized = glfwGetWindowAttrib(GLFW_MAXIMIZED)}`. The window outlives the graphics engine and ImGui in `GameEngine`'s member order, so this runs on every orderly shutdown. *Alternative*: save on every move or resize. Rejected: it writes the file repeatedly during a drag, for no benefit given non-goal 3.

### 7. Remove `Config::get_window_pos`
Its only caller is the window; no config sets the key. Default placement moves into `resolve_window_geometry` (centred). An application that wants a specific position can be served later by a `RuntimeOptions` field; none needs one today.

## Risks / Trade-offs

- [Mutter or another X11 window manager ignores the program-requested position on first map] → Verified manually on the GNOME/XWayland desktop as a task. If it's ignored, the fallback is to call `glfwSetWindowPos` again right after `glfwShowWindow`; size and maximised state are unaffected either way.
- [Decoration offsets cause drift between launches] → Save and restore the same quantity (GLFW client-area position and size on both paths); verify that relaunching repeatedly doesn't drift.
- [Mixed-DPI multi-monitor setups under XWayland report scaled coordinates] → Positions are saved and restored in the same coordinate space within one setup; the work-area check catches layouts that changed. Accepted.
- [A crash loses geometry changes from that session] → Accepted (non-goal); the previous file stays intact.
- [A future move to native Wayland makes `glfwSetWindowPos`/`glfwGetWindowPos` unavailable] → Recorded in `docs/TODO.md`: skip position restore when `glfwGetPlatform() == GLFW_PLATFORM_WAYLAND` (GLFW 3.4) and keep size and maximised restore. The file format needs no change.

## Migration Plan

No migration. Existing users get default centred placement on the first launch after the change, then persisted geometry. Deleting `window.yaml` resets it.
