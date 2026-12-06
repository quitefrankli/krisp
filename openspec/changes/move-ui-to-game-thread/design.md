# Design

## Context

See proposal.md (Why) and `specs/ui-thread-ownership/spec.md` for the requirements.

Current state:

- `GraphicsEngineGuiManager` is a graphics-engine submodule. It owns the ImGui context, both backends (`imgui_impl_glfw`, `imgui_impl_vulkan`) and `EngineUiManager`. Its `draw()` runs `NewFrame` … `Render` on the graphics thread, including the loading screen.
- GLFW input callbacks are installed by `ImGui_ImplGlfw_InitForVulkan(window, true)`. They fire on the game/main thread inside `GameEngine::poll_window_events()`, which holds the recursive `state_mutex`. Panel `process(GameEngine&)` runs on the game thread under the same lock.
- `ImGui_ImplGlfw_NewFrame()` runs on the graphics thread today. It calls GLFW functions that are documented as main-thread-only (cursor position and shape, input mode). This is the GLFW limitation behind the current design, and this change removes it.
- Panels make direct cross-thread calls:
  - `GuiPhoto` calls `texture_requester` from `draw()`, which creates a Vulkan descriptor.
  - `GuiRenderSlicer` calls `slice_requester` from `draw()`, which reconfigures the quad renderer.
  - `graphics_buffer_manager` writes `GuiStatistics` capacities from the graphics thread.
  - `GuiDebug`'s screenshot and recording flags are already atomics.
- ImGui core (1.92.8-docking) is a prebuilt Conan library, so `GImGui` (the current-context pointer) is a process-wide global. The Conan recipe has no option for a custom `imconfig`. The backends are already vendored in `third_party/ImGui/` and compiled by the project. Krisp re-exports ImGui headers to consumers: application UI windows call ImGui directly, and `package_info()` exports the engine's public defines.
- The Vulkan backend keeps its state in whichever ImGui context is current (`io.BackendRendererUserData`, backend flags, `platform_io.Renderer_RenderState`). Running it against the UI context would make that context an object shared by the game and graphics threads.
- The render boundary already uses a latest-wins `std::atomic<std::shared_ptr<const …>>` mailbox (`RenderFrameMailbox`).

## Goals / Non-Goals

**Goals:**
- Keep the existing thread split: the game thread owns the UI, ImGui's UI context and their CPU data, and never includes, creates or calls anything Vulkan. The graphics thread owns every Vulkan object and ImGui's renderer backend. No object is shared between them.
- Only plain data crosses the boundary: an immutable UI frame from game to graphics, an immutable renderer feedback record from graphics to game, and atomic request flags.
- Keep the Vulkan backend for rendering and texture upload. Do not write a custom ImGui renderer.

**Non-Goals:**
- Decoupling the UI refresh rate from the simulation tick.
- Multi-viewport support. Docking inside the main window is unaffected.
- Merging each panel's `process()`/`draw()` into a single method. Both now run on one thread, so this can be done later as a separate cleanup.

## Decisions

### D1. Two ImGui contexts, one per thread, with a per-thread current-context pointer

ImGui is built with a per-thread current-context pointer, so each thread has its own context and they share no state:

- **UI context (game thread).** A new game-side `UiHost` (owned by `GameEngine`) creates it on the main thread and owns it, together with the GLFW platform backend, the settings handler and `EngineUiManager`. Each game tick it runs `ImGui_ImplGlfw_NewFrame`/`NewFrame`, draws persistent windows, panels and application UI (logic moved verbatim from `GraphicsEngineGuiManager::draw*`), calls `Render`, and publishes. No renderer backend is ever initialised on this context. `UiHost` declares the renderer's capabilities itself: `ImGuiBackendFlags_RendererHasTextures | RendererHasVtxOffset`, a backend renderer name, and a maximum texture size of 4096. The Vulkan specification guarantees `maxImageDimension2D ≥ 4096`, so this needs no device query from the game thread.
- **Renderer context (graphics thread).** The graphics-side `UiRenderer` creates a private context at the start of `GraphicsEngine::run()` on the graphics thread. It makes the context current there, runs `ImGui_ImplVulkan_Init`, and tears everything down (mirrors, backend, context) before `run()` returns, using RAII so the exception paths are covered. This context never calls `NewFrame`. It exists only to hold the Vulkan backend's state. The main thread never sees it.

**Build.** Conan's recipe cannot take a custom `imconfig`, so ImGui core (`imgui.cpp`, `imgui_draw.cpp`, `imgui_tables.cpp`, `imgui_widgets.cpp` and the public headers) is vendored, together with the GLFW and Vulkan backends, at the latest release, v1.93.1-docking. The vendored `imconfig.h`, which is ImGui's documented customisation point and always included by `imgui.h`, declares `extern thread_local ImGuiContext* KrispImGuiContext;` and `#define GImGui KrispImGuiContext`. `krisp_imgui_context.cpp` defines the variable. The `imgui` Conan requirement is removed. Every includer gets the same definition without a compile-time define, so no translation unit or consumer can end up with a different `GImGui`. The vendored headers are installed under `include/krisp/ImGui`, which is exported as a package include directory. ImGui core is compiled optimised in every build type, the same as the third-party resource-loading objects, so Debug UI cost stays representative. `third_party/ImGui/README.md` lists the Krisp-marked local edits to reapply on upgrade.

Result: game code includes no Vulkan backend header and holds no Vulkan handle. Graphics code never touches the UI context. The only things that cross threads are the data in D2–D4.

- *Alternative: one shared context, with the Vulkan backend initialised against it in graphics-owned code before the graphics thread starts.* No build change, but the backend's state would live inside the game-owned context. Safety would rest on a field-by-field audit of backend internals, re-checked on every ImGui upgrade, which breaks the ownership boundary. Rejected. It remains the fallback if vendoring the core turns out to be impractical.
- *Alternative: a local Conan recipe fork that accepts a custom `imconfig`.* Same result as vendoring, but adds recipe maintenance, and the backends are vendored already. Rejected.
- *Alternative: write an engine-native renderer for `ImDrawData`.* This would duplicate about 300 lines of maintained backend code (pipeline, buffers, texture uploads). Rejected.
- *Alternative from `docs/TODO.md`: the graphics thread owns ImGui, with command queues and snapshots per panel.* Every panel would need command and snapshot types, and input would still have to be forwarded across threads. Rejected. See proposal.

### D2. UI frames are deep-copied snapshots in a latest-wins mailbox

After `ImGui::Render()`, the game thread builds an immutable `UiFrame`:

- display size and framebuffer scale;
- one `ImDrawList::CloneOutput()` per draw list (copies of the command, vertex and index buffers);
- a texture table (D3);
- the renderer-feedback sequence the game last observed (D4).

Each draw command's `ImTextureRef` is resolved on the game thread to a plain engine UI-texture key, and `_TexData` is cleared. Cloned lists carry no `ImDrawListSharedData` pointer, so the copy holds no pointers into UI-context memory. Cloned-list allocation and destruction go through ImGui's process-wide allocator, not a context, so the graphics thread can release frames safely. Every `UserCallback` command is rejected, so no UI-thread code runs on the graphics thread. Since ImGui 1.92.8, even the reset-render-state callback is a function pointer owned by each context, so it cannot cross between contexts. Krisp uses no draw callbacks.

`UiFrameMailbox` follows `RenderFrameMailbox`: an `std::atomic<std::shared_ptr<const UiFrame>>`. Each render loop iteration loads the latest frame, copies the command list once with texture keys replaced by descriptors, and calls `ImGui_ImplVulkan_RenderDrawData` with `Textures = nullptr` while the renderer context is current. The published frame is never modified. Recording copies vertex and index data into the backend's per-frame buffers, so only texture bindings need lifetimes that extend past recording (D3, D4).

- *Alternative: attach the UI frame to `RenderFrame`.* This would keep UI and scene on the same tick, but `RenderFrame` is not published during most of loading, and the loading screen needs frames. The UI being one tick ahead of the scene is not visible. Rejected.

### D3. UI-managed textures travel as versioned, immutable pixel copies

The game thread handles ImGui's texture requests itself, because the backend never sees the context's `Textures` list:

- **WantCreate / WantUpdates:** copy the full pixels into a new `shared_ptr<const UiTexturePixels>`, bump that texture's version, give it a stable key derived from `UniqueID`, and `SetStatus(OK)`.
- **WantDestroy:** drop it from the table and mark it destroyed.

Every `UiFrame` carries the complete current table `{key, version, format, size, pixels}`. Pixel buffers are shared between frames until they change. The graphics thread compares each entry with its own mirror `ImTextureData` (owned by `UiRenderer`, used only with the renderer context). On a version change it fills the mirror and passes it to `ImGui_ImplVulkan_UpdateTexture`. Mirrors missing from the table are retired after in-flight frames complete. All mirrors are destroyed through the backend before `ImGui_ImplVulkan_Shutdown`.

Because the table is the full state rather than a list of deltas, a skipped frame cannot lose an update, and no ordered queue is needed. This satisfies the "Skipped frame carries a texture update" scenario.

- *Alternative: an ordered queue of rectangle-level updates.* Less copying, but it needs a separate non-latest-wins channel plus replay logic. Rejected. Atlas changes come in bursts (new glyph sizes), and atlases are a few MB at most.

### D4. Renderer-owned images use desired state and published feedback, not callbacks

Panels stop holding `VkDescriptorSet` values and requester callbacks.

- **Game to graphics:** the `UiFrame` carries the desired state for each renderer-owned image: `texture preview → MaterialHandle | none` and `render slice → none | shadow_map`. It is replaceable state, so latest-wins delivery is correct.
- **Graphics to game:** the renderer reconciles desired against actual state, creating descriptors and reconfiguring the quad renderer. It then publishes an immutable `UiRendererFeedback` through a second atomic `shared_ptr` mailbox. The record contains a monotonically increasing sequence number, a UI-texture key and extent for each image (or an error string), and the buffer capacities.
- **Game side:** panels read the latest feedback during `process()` and show the keys with `ImGui::Image`.
- **Retirement:** when a descriptor is replaced in feedback sequence *N*, the renderer frees it only after it has consumed a `UiFrame` that reports observed sequence ≥ *N* and the frames recorded before that have completed. A key that does not resolve to a live descriptor is skipped. This happens legitimately when the render-slice image is replaced while the device is idle during swapchain recreation.

`GuiDebug`'s existing atomic screenshot and recording flags move off the panel into a small `UiRendererChannel`. The channel also owns both mailboxes and is shared by `GameEngine` and `GraphicsEngine`. The graphics engine no longer reaches `EngineUiManager`, and `IGraphicsEngine::get_gui_manager()` is removed.

### D5. Loading UI is built from `service_loading()`

`GameEngine::service_loading()` already runs every ~10 ms during loading. It builds and publishes a UI frame containing the loading screen and the optional performance overlay, so the loading screen comes from the same single owner. The graphics engine's `is_loading()` checks read an atomic on the channel.

### D6. Remove the lock

With D1–D5 in place, the following go away:
- `EngineUiManager::state_mutex`, along with every `lock_guard` around event polling and panel calls;
- the recursive-reentrancy comment;
- `set_window_visibility`'s lock;
- `GraphicsEngineGuiManager`'s lock use.

`GraphicsEngineGuiManager` becomes a renderer-only `UiRenderer` (renderer context, mailbox consumption, texture mirrors, image reconciliation, backend calls, swapchain image-count handling).

## Risks / Trade-offs

- [ImGui upgrades now mean updating vendored sources by hand, not bumping a Conan version] → Core and backends are already vendored together at one revision. Document the update procedure next to the sources.
- [Thread-local access adds a TLS lookup per `GImGui` read] → Negligible next to widget work. Confirm in the 5.2 measurement.
- [The UI refresh rate follows the simulation tick. With a low `simulation_hz` the UI feels sluggish] → Accepted. Interactive runs use ~60 Hz. Record the behaviour in `docs/ARCHITECTURE.md`.
- [UI build cost (<1 ms typical) plus snapshot copying now count against the game tick] → Measure with runtime observation before and after. The removed mutex stalls should more than offset it. Update `docs/PERFORMANCE.md`.
- [Full-atlas copies during glyph bursts] → Bounded by atlas size and infrequent. Revisit only if measurements show it.
- [Preview images appear one or two ticks later than with today's synchronous callback] → Accepted. Panels already tolerate delay (`cycles_before_draw`).

## Migration Plan

Internal refactor with no save-format or public-API compatibility to keep. Consumers rebuild against the new package: ImGui headers now come from Krisp's installed headers with the exported define, not from a transitive Conan `imgui` requirement. Land it as one change: the lock can only be removed once every panel has moved. Rollback is a revert.
