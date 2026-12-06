# Proposal

## Why

Engine and application UI state is shared between game-thread `process()` and graphics-thread `draw()` under one recursive `EngineUiManager::state_mutex`. The two loops block each other, and expensive panel actions (scene saves, resource loads) stall UI rendering. The current plan in `docs/TODO.md` (graphics thread owns ImGui, with command queues and snapshots per panel) would need new infrastructure for every panel. A simpler model is available: GLFW input already arrives on the game thread, so the game thread can own the whole ImGui context, and only finished UI draw data needs to cross to the graphics thread.

## What Changes

- The game thread owns the ImGui UI context and the GLFW platform backend. It builds a complete UI frame each tick, including the loading screen, and the graphics thread never calls ImGui frame or widget APIs.
- The existing split between game and graphics threads is kept. The game thread never touches Vulkan. The graphics thread hosts ImGui's Vulkan backend in its own private ImGui context. ImGui is built with a per-thread current-context pointer, so the two contexts share no state.
- The game thread publishes each completed UI frame as an immutable, self-contained draw-data copy through a latest-wins mailbox. The graphics thread renders the latest published UI frame with the Vulkan backend and keeps rendering it until a newer one arrives.
- ImGui-managed textures (the dynamic font atlas) are sent across as copied texture-update records. The graphics thread keeps renderer-side copies of them. User textures (`ImGui::Image` descriptors) stay valid while any pending or in-flight UI frame references them.
- Panel interactions that currently call into the graphics thread directly become explicit cross-thread requests or published values. This covers the texture viewer, the render-slice selector and buffer-capacity statistics.
- **BREAKING (internal API)**: remove `EngineUiManager::state_mutex` and the locks taken around event polling and panel calls. A panel's `process()` and `draw()` both run on the game thread.
- Replace the "Replace the coarse GUI mutex" entry in `docs/TODO.md`, and update `docs/ARCHITECTURE.md` (UI threading) and `docs/PERFORMANCE.md` (UI cost on the game thread; mutex stall removed).

## Capabilities

### New Capabilities
- `ui-thread-ownership`: which thread owns UI state and the ImGui context, confinement of the graphics API to the graphics thread, how completed UI frames reach the renderer, how UI textures stay valid across threads, and how UI input stays on the event thread with no shared locks.

### Modified Capabilities
<!-- None. The existing window-presentation-lifecycle requirement to refresh UI
     image bindings after presentation resource replacement is unchanged in behaviour. -->

## Impact

- **Build**: `conanfile.py` (requirement and `package_info()` defines), `meson.build`, `third_party/meson.build`, new `third_party/ImGui/` core sources, `imconfig.h` hook and `krisp_imgui_context.cpp`.
- **Code**: `src/graphics_engine/graphics_engine_gui_manager.{hpp,ipp}` (split into a game-side UI host and a graphics-side UI renderer), `src/gui/gui_manager.hpp`, `src/gui/application_ui_manager.{hpp,cpp}`, `src/gui/gui_windows/*` (texture viewer, render slicer, statistics), `src/game_engine.{hpp,cpp}` (UI frame build in the main loop and in `service_loading()`), `src/game_engine_callbacks.cpp`, `src/graphics_engine/graphics_engine.cpp` (render loop draws the published UI frame), `src/graphics_engine/resource_manager/graphics_buffer_manager.ipp`, `src/graphics_engine/engine_base.hpp`, `test/mock_graphics_engine.hpp`.
- **Behaviour**: the UI refreshes at the simulation tick rate rather than the render rate. If the graphics thread renders faster, it repeats the latest UI frame. UI building cost (typically well under 1 ms) moves into the game tick, and the cross-thread lock goes away.
- **Dependencies**: the `imgui/1.92.8-docking` Conan requirement is replaced by vendored ImGui core and backends at the latest release, v1.93.1-docking, in `third_party/ImGui/`. The vendored `imconfig.h` makes the current-context pointer thread-local. The headers are installed for consumers. This needs the dependency-change build sequence (`conan install`, `meson setup --reconfigure`). The 1.92.9 change that commits keyboard-typed scalar input only on validation applies to engine panels.
- **Out of scope**: ImGui multi-viewport (detached OS windows), merging each panel's `process()`/`draw()` into a single method, and any change to application UI registration or theming APIs.
