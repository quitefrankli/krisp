# Architecture

Krisp runs a game thread and a graphics thread. The game thread owns mutable
scene state (objects, ECS, camera, audio, application state) and publishes
immutable render snapshots. The graphics thread owns the window-facing Vulkan
objects, GPU representations of renderables, and the render loop. Graphics code
must not read mutable game objects, the ECS, or the game camera.

Ray tracing is unsupported; its C++ and shader build paths stay disabled
(`raytracing.*` is dormant). The supported renderer is rasterization.

## Render boundary

At the end of each completed game update the game thread publishes an immutable
`RenderFrame` through a latest-wins mailbox. Publication never waits for
graphics; loading the latest publication never waits for the game thread. The
graphics thread loads at most one publication per loop iteration and retains
that `shared_ptr<const RenderFrame>` while recording every pass, so a draw
cannot mix state from different game updates. Intermediate publications during
a slow draw are dropped.

A frame contains everything rasterization needs: camera and light state,
particles, one state and immutable definition per `RenderableID`, bone poses
keyed by `SkeletonID`, render mode, and the set of stencil-highlighted object
IDs. Because presentation state travels in the frame, dropping a publication
cannot lose a state transition. Shutdown uses a dedicated atomic stop request.

- **Renderable definitions** retain mesh and material handles, optional
  `ObjectID` grouping and optional skeleton binding. Renderable state holds the
  composed world transform and effective visibility.
- **Identity is immutable.** Mesh, materials, pipeline, grouping and skeleton
  binding cannot change for a `RenderableID`; replacement creates a new ID.
  A `SkeletonID` identifies one immutable hierarchy and inverse-bind layout;
  only its pose changes. The mailbox rejects changed definitions and retired-ID
  reintroduction.
- **Topology revisions.** The ECS draws a process-unique revision whenever a
  renderable is added, removed or replaced. Frames carry it; a frame repeating
  the previous revision has the same definitions in the same order, so the
  producer, mailbox and graphics thread skip rebuilding and re-validating them.
- **`ObjectID` is not an ownership key.** Graphics uses it only to group
  renderables for stencil selection and per-light shadow suppression.
- **Point lights** are published ordered by ascending `ObjectID`, at most eight
  per frame. Disabled lights still occupy an entry. Graphics assigns dense
  shadow slots only to enabled, shadow-casting lights with nonzero radiance.

Deterministic screen recording and explicit frame captures add an
acknowledgement rendezvous without another state queue: the game publishes one
frame and waits until graphics has copied that exact `frame_number`. Stopping or
shutdown cancels the wait.

## Startup loading

`GameEngine::run()` accepts an optional scene-initialization callback:

```cpp
engine.run([](GameEngine& engine)
{
	const auto assets = engine.assets().load_asset("content/scene.kasset");
	const auto assembly = AssetRegistry::default_assembly(assets);
	const auto model = engine.assets().instantiate_model(engine.get_ecs(), assembly);
	// Create scene objects and attach the model's renderables here.
});
```

The GLFW window is created hidden and shown when `run()` begins; a `Loading...`
overlay is presented before the callback runs. Ownership during startup:

- CPU workers parse and decode registered asset sources into source-owned
  caches. They never touch the live ECS or its provenance registry.
- The game thread adopts assets into live stores, creates skeletons and objects,
  and registers provenance. It pumps window events every 10 ms while waiting
  on workers and between model mesh-node groups. Other work in the callback and
  `IApplication::on_begin()` runs without event pumping and should stay short.
- The graphics thread realises the published startup scene incrementally (at
  most eight renderables or 4 ms per iteration; one upload is not preemptible).
  The overlay stays until graphics acknowledges presenting the completed frame;
  gameplay ticks start after that.

Loading suppresses gameplay and editor input. Escape or closing the window
requests shutdown, which waits for in-flight CPU work. Asset operations outside
startup remain synchronous.

Because mesh and material constructors may run on workers, `GenericID` uses an
atomic counter. Restoring serialized IDs uses `raise_next_id()`; `set_next_id()`
is for explicit initialization and tests only.

## UI threading

All UI is built on the game thread, which also processes window events.
`UiHost` owns the UI ImGui context, the GLFW platform backend, and the engine
panels (`EngineUiManager`). Panels' `process()` and `draw()` both run there, so
they read and change engine state without locks. Each game tick (and every
`service_loading()` call during startup, for the loading screen) builds one
frame and publishes a deep-copied, immutable `UiFrame` through
`UiRendererChannel`, a latest-wins mailbox like the render boundary's. The UI
therefore refreshes at the simulation tick rate; the renderer redraws the
latest frame when it runs faster.

The graphics thread's `UiRenderer` owns a separate, private ImGui context that
hosts only the Vulkan renderer backend. ImGui's current-context pointer is
per-thread (see `third_party/ImGui/README.md`), so the two contexts share no
state and the game thread never touches Vulkan. Draw commands carry opaque
`UiTextureKey`s:

- UI-managed textures (the font atlas) travel as versioned, immutable pixel
  copies in every frame's full texture table, so a dropped frame cannot lose an
  update. The renderer mirrors them through the backend.
- Renderer-owned images (texture viewer, render slices) are requested as
  desired state in the frame. The renderer answers in `UiRendererFeedback`
  (keys, extents, errors, buffer capacities), published through a second
  mailbox. A replaced binding is retired only after a consumed frame reports
  having seen the replacing feedback and earlier submissions have completed.
  Keys without a live binding are skipped.

Screenshot, recording, and loading flags are atomics on the same channel, which
lives in `GraphicsEngineBase` next to the render-frame mailbox.

## Entity component system

`ECS` owns one instance of each component system (transforms, renderables,
skeletons, animations, equipment, lights, clickables, hoverables, physics,
particles) and exposes them through accessors such as `ecs.physics()`. Each
system is constructed with only the systems it reads. The two back-edges, from
renderables to the skeleton and equipment systems and from skeletons to
animations, are `RenderableListener` and `SkeletonListener` notifications. The
ECS keeps cross-system operations: adding and removing objects, scene
serialization, resets and dry runs. It is not movable; a reset rebuilds the
systems in place, so references to them remain valid.

## Engine modules

Behaviour that only some applications want is packaged as an `EngineModule`
under `src/modules/` and enabled with `GameEngine::add_module<T>()`, which
constructs the module with the engine. Modules receive tick, key, game-mode,
object-removal and scene-reset hooks in the order they were added, and may save
scene state under their own key in the scene document's `modules` map. Saved
module state is checked against the dry-run ECS before a load touches the live
scene, so a module must be added before loading scenes that contain its state.

- `PlayerModule` makes normal mode drive a `PlayerCharacter`: entering normal
  mode activates the next player by object ID (and is refused without one),
  the camera follows it, Space jumps, and the `noclip` command toggles it.
  Without the module, normal mode has no player or camera follow.
- `TilesModule` owns a `TileSystem` of hoverable tile grids and saves it with
  the scene.

Hover highlighting is generic: the engine highlights whichever hoverable entity
the mouse ray hits.

## Physics and picking

Jolt is the only collision system. Clickable and hoverable entities, tiles and
gizmo handles are picked by casting rays against their Jolt shapes; entities
that should be pickable without taking part in the simulation get a static
`QueryOnly` body, and `ECS::add_mesh_query_body` shapes one from the entity's
renderable meshes. Bodies are scaled by their entity's world scale, refreshed
when the scale changes. Candidate raycasts place rigid bodies at their entity's
current pose, so entities moved since the last physics step pick where they
are drawn.

## Graphics engine components

| Area | Responsibility |
| --- | --- |
| `graphics_engine.*` | Render loop, frame mailbox, graphics renderables, submodules. |
| `graphics_engine_instance/device/swap_chain.*` | Instance, surface, device, VMA allocator, queues, swap chain, per-image frames. |
| `graphics_engine_frame.*` | Records and submits one frame; owns its fences, semaphores, transient resources. |
| `render_draw_list.*` | Per-pass classification and state ordering, rebuilt on topology change. |
| `resource_manager/` | Command buffers, GPU buffers, descriptor sets. |
| `pipeline/` | Builds and caches graphics pipelines and layouts. |
| `renderers/` | Shadow-map, HDR raster, presentation, quad, particle, UI renderers. |
| `graphics_engine_ui_renderer.*` / `ui_texture_registry.*` | UI renderer context and backend; reconciles published UI frames with UI texture bindings. |
| `graphics_renderable.*` | Graphics-owned state for one immutable renderable definition. |
| `graphics_engine_texture*` | Texture and environment-lighting resources. |
| `environment_map_processor.*` / `environment_map_asset.*` | Skybox → IBL processing and its versioned `.krisp-ibl` cache. |
| `texture_compositor.*` | GPU base-colour overlay compositions. |
| `video_recorder.*` | Fixed-rate video encoding from bounded asynchronous capture. |

Most submodules inherit `GraphicsEngineBaseModule` for access to the owning
`GraphicsEngine` and shared Vulkan services. Entry points:
[`graphics_engine.hpp`](../src/graphics_engine/graphics_engine.hpp) (lifecycle),
[`graphics_engine_frame.cpp`](../src/graphics_engine/graphics_engine_frame.cpp)
(recording, synchronization, pass order),
[`renderer_manager.cpp`](../src/graphics_engine/renderers/renderer_manager.cpp)
(renderer set), and
[`graphics_resource_manager.hpp`](../src/graphics_engine/resource_manager/graphics_resource_manager.hpp)
(allocation).

### Vulkan baseline

The engine requires Vulkan 1.4 with `dynamicRendering`, `synchronization2`, and
KHR or EXT `swapchain_maintenance1`; unsupported devices fail at startup.
Headers, loader, and validation layers are pinned together (see
[CONAN.md](CONAN.md)).

- **Dynamic rendering:** pipelines declare attachment formats through
  `VkPipelineRenderingCreateInfo`; no `VkRenderPass` or `VkFramebuffer` objects
  exist. Layout transitions use explicit barriers.
- **Synchronization2:** image barriers go through `command_image_barrier`
  (`vkCmdPipelineBarrier2`); submissions use `vkQueueSubmit2`. Empty scopes use
  `NONE`. Top/bottom-of-pipe stages appear only as timestamp endpoints.
- **Memory:** engine buffers and images use VMA. Swap-chain images are owned by
  Vulkan. Slot allocation inside the engine's large vertex, index, uniform, and
  storage buffers is separate from VMA suballocation: a best-fit allocator over
  free ranges indexed by size, merging neighbours on release. Uploads map for sequential
  writes; readbacks prefer cached memory and invalidate after the fence.

### Frame flow

```text
GraphicsEngine::run
  |-- accept the newest completed snapshot
  |-- reconcile renderable/skeleton membership and draw lists
  |-- retire unused mesh and material allocations
  |-- update GUI
  `-- GraphicsEngineFrame::draw
       |-- wait for the frame fence
       |-- generate pending texture compositions
       |-- record: shadow pass -> HDR scene (RGBA16F, MSAA, resolved)
       |           -> presentation (exposure + tone map) -> diagnostic quad -> ImGui
       |-- acquire, update uniforms, submit, present
```

Capture points: fidelity capture copies after presentation (before quads and
UI), debug screenshots after the diagnostic quad, and recording after ImGui.
Viewport and scissor are dynamic and set once per pass.

### Ownership and deferred retirement

One graphics renderable is reconciled per `RenderableID`, owning its transform
slot, material descriptors, and per-instance GPU state. Replacing one attachment
does not recreate others in its object group. Each `SkeletonID` has one
bone-buffer slot per swap-chain image, shared by every renderable bound to it.
CPU mesh/material data and GPU buffers/textures are shared through their
managers.

Graphics counts its own users of each mesh and material (graphics renderables,
composition layers and UI material images); it never reads the game's mesh or
material stores. Asset caches register the same content, with the same ID, each
time it is instantiated, so each ID's use count carries a generation: a retired
ID that is reacquired before its retirement completes keeps its GPU data.

Each graphics submission receives a monotonically increasing serial tied to its
frame fence. Removed renderable, skeleton, mesh, and material allocations move
to a retirement batch tagged with the latest submitted serial and are freed once
that serial completes, so topology changes never call `vkDeviceWaitIdle()`.
Uniform-buffer and descriptor-pool capacity covers the active topology plus one
retired set per in-flight image. Replacing the global environment is the one
deliberate device-idle wait; shutdown also waits, then flushes all batches.

### Window presentation

The event thread publishes framebuffer size, iconification and a generation
counter through `Window::get_presentation_state()`. Logical window size remains
the cursor-normalisation basis. Camera aspect updates happen on the game thread
before publication.

Graphics coalesces framebuffer generations and rebuilds presentation resources
after draining graphics and presentation fences. Pipelines and scene assets
survive recreation; fixed-size shadow, particle, and preview resources survive
when the image count is unchanged, otherwise per-image renderable/skeleton
resources and ImGui render buffers are rebuilt.

Iconification or a zero framebuffer suspends acquisition, drawing, and
presentation on a condition variable; simulation and audio continue. A
framebuffer size change finalises an active recording. Submitted captures
complete at their original size; unsubmitted and newly requested captures fail
explicitly while suspended or recreating.

`window_lifecycle_integration` provides native lifecycle checks; it needs a
desktop window manager and is outside the Meson test schedule:

```sh
meson compile -C build/debug -j 6 window_lifecycle_integration
build/debug/test/window_lifecycle_integration deferred|loading|close-minimised|captures
```

## Frame capture

`FrameCaptureSession` accepts one bounded request at a time. It binds to the
next completed publication and returns frame identity, extent, source format and
colour space, and top-to-bottom RGBA8 bytes after the submission fence. RGBA8
and BGRA8 sources (UNORM or sRGB) are supported; anything else, cancellation,
shutdown, and deadline failures resolve with an explicit failed result. Callers
must make resource readiness explicit and hold scene state fixed while a request
resolves. Normal rendering has no capture staging cost.
`UiRendererChannel::request_screenshot()` (also `GuiDebug::request_screenshot()`)
is a thread-safe request for a PNG screenshot of the current extent.

Recording advances the game by exactly `1 / recording_fps` per published frame,
so render and encoder stalls stretch wall-clock time, not video time. F2 toggles
recording; the debug panel selects 15–60 FPS.
