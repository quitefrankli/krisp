# Proposal

## Why

Interactive applications such as sandbox always reopen at a fixed 1400x800 window near the top-left corner, however the user last left it. ImGui already saves and restores its dock layout and panel visibility in `$XDG_CONFIG_HOME/<app>/imgui.ini`. Because dock splits are stored in pixels, that restored layout only looks right when the window comes back at the size it was saved at. Saving the window's own geometry completes workspace persistence.

## What Changes

- The engine saves the native window's restored (un-maximised) position and size, plus its maximised state, to `$XDG_CONFIG_HOME/<app>/window.yaml` on orderly shutdown.
- On launch, when the application didn't specify a window size, the engine restores the saved geometry before showing the window.
- A saved position that would leave the window off every monitor's work area (e.g. after a monitor was unplugged) is discarded and the window is centred on the primary monitor. The size is clamped so the window fits the work area it lands on.
- A missing, unreadable or malformed geometry file falls back to the engine default without failing startup.
- Runs that set `RuntimeOptions.width/height` explicitly (benchmarks, rendering fidelity, captures) neither read nor write saved geometry, so their output stays deterministic.
- The default initial position becomes "centred on the primary monitor's work area". The unused `window_pos` configuration key and `Config::get_window_pos()` are removed. **BREAKING** (internal API only; no shipped config sets the key)
- Assumes the current X11 GLFW backend (GLFW 3.3.8, X11 only; it runs under XWayland on Wayland desktops), where the engine can set and read window position. Native Wayland, where clients can't position windows, is a known future limit recorded in `docs/TODO.md`, not handled here.

## Capabilities

### New Capabilities
- `workspace-persistence`: Restoring an interactive application's native window geometry and ImGui workspace layout between launches, including when to skip persistence and how invalid saved state is recovered.

### Modified Capabilities
<!-- None. window-presentation-lifecycle covers runtime resize/minimise behaviour, which is unchanged. -->

## Impact

- **Code**: `src/window.{hpp,cpp}` (startup geometry, tracking of the restored rectangle, saving on shutdown); a new small window-geometry unit (file format and pure validation logic); `src/game_engine.cpp` (decides whether persistence applies and passes the geometry file path to the window); `src/config.{hpp,cpp}` (removes `get_window_pos`).
- **Files**: new per-application user file `$XDG_CONFIG_HOME/<app>/window.yaml`.
- **Dependencies**: none new (yaml-cpp and GLFW are already used).
- **Tests**: unit tests for geometry file round-trip and recovery from bad files, and for off-screen and oversized validation; the existing tests that pass explicit sizes keep their behaviour.
- **Docs**: the user-configuration paragraph in `docs/ASSETS.md`; a `docs/TODO.md` entry for native Wayland.
