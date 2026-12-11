# Architecture TODOs

## Encapsulate mutable skeletal poses

Animation updates and render-frame pose snapshots are game-thread confined,
and graphics consumes only copied bone transforms. Bone definitions are now
private and `get_bones()` returns a const reference. However,
`get_bone_local_transform()` still returns a mutable transform reference, so
pose mutation is not expressed through an explicit skeletal-component operation.

Replace direct mutable access with explicit pose operations. This should
include animation updates, IK, editor manipulation, deserialization, and
tests. Once all callers use those operations, remove the remaining mutable pose
reference. Add synchronization only if pose mutation is later moved off the game
thread.

## Complete PBR material and lighting coverage

Direct point-light illumination and skybox-derived image-based lighting are
implemented. Remaining core and production material work includes:

- custom and true-HDR environment-map resources, including authored selection,
  intensity, and rotation;
- replace the custom `.krisp-ibl` environment cache with standard `.ktx2` files
  for irradiance, prefiltered specular, and BRDF lookup textures;
- additional texture-coordinate sets and per-texture `texCoord` selection;
- nearest texel filtering, mirrored or mixed-axis addressing, and generated mip
  chains for non-normal textures (normal maps already get CPU-generated chains);
- glTF punctual-light import and mapping to engine point-light components;
- alpha-to-coverage for masked edges: mip filtering erodes thin alpha-masked
  features (the AlphaBlendModeTest cutoff columns lose their frame lines at a
  distance), and one image can serve several cutoffs, so coverage-preserving
  mips alone cannot fix it;
- advanced glTF material and texture extensions; and
- improved transparent sorting for intersecting meshes and other ordering
  cycles; and
- investigate the NegativeScaleTest fidelity capture, whose reflected
  front/back checks fail where the Khronos renderer passes (likely
  reflected-transform culling).

## Expand compressed texture formats

The engine samples BC3 for any slot and BC5 for normal maps; `asset_optimizer`
writes both. Remaining format work:

- BC7 for base colour (and emissive): same 1 byte/pixel as BC3 with clearly
  better quality on gradients. Needs an encoder dependency in
  `asset_processing` and a DX10 DDS format in the loader.
- A better metallic-roughness format: BC3 spends its alpha block on an unused
  channel. Compare BC1 (half the memory) and BC7 (better quality) with a
  channel-error metric before choosing.
- KTX2 with Basis Universal (`KHR_texture_basisu`) to cut optimised file sizes
  (DDS output grew a 45 MB meshopt GLB to 300 MB), transcoding to BC7/BC5 at
  load. Trades a transcoder dependency and some load-time work for size.

## Expand Jolt integration

- Add a native Jolt debug renderer for collision shapes in place of the debug
  GUI's per-body triangle meshes.
- Add engine-owned APIs for constraints, vehicles, ragdolls, and soft bodies
  when an application needs them.
- Static triangle-mesh shapes and virtual capsule controllers are available through the physics API. Expand controller capabilities only when concrete requirements establish the need.

## Reduce shadow and frame-preparation cost

Measurements are in [PERFORMANCE.md](PERFORMANCE.md#measured-hotspots).

- Point-light shadow generation scales linearly with lights (~3.4 ms per light
  on the Sponza workload) because every caster is amplified to six faces by a
  geometry shader. Evaluate the options in
  [research/SHADOW_PERFORMANCE.md](research/SHADOW_PERFORMANCE.md).
- Find the cause of the ~5× uniform-upload CPU increase that appeared with the
  Vulkan 1.4 modernisation.
- Fix frame-pacing stutter from independently paced game and graphics loops
  (repeated and skipped snapshots as their phases drift).
- Cull renderables outside the camera and light frusta; every visible
  renderable is currently drawn in every pass.
- Instance draws that share a mesh and material instead of issuing one draw
  per renderable.
- Upload through a dedicated transfer queue so large uploads overlap rendering
  instead of sharing the graphics queue.

## Smaller correctness issues

- The GPU texture upload path trusts `TextureMaterial::mip_sizes` without the
  dimension/count/payload validation the DDS loader performs, so
  programmatically constructed textures can describe invalid copy regions.
- Release runs with an externally enabled validation layer report
  `VUID-VkInstanceCreateInfo-pNext-04926`: the debug-messenger structure is
  chained without `VK_EXT_debug_utils`, which is only requested when the engine
  itself enables validation.

## Restore the render slicer panel

`GuiRenderSlicer` is not registered with `EngineUiManager`: selecting the
shadow-map slice displayed no image. The UI renderer still supports render
slices (`UiImageRequests::render_slice`, `UiRendererFeedback::render_slice`).
Find why the slice image does not appear, then register the panel again.

## Window position on native Wayland

GLFW is built X11-only, so Linux windows run under XWayland and saved window
positions can be restored. Native Wayland clients cannot read or set their
position. If the engine moves to a Wayland-capable GLFW (3.4+), skip position
restore when `glfwGetPlatform() == GLFW_PLATFORM_WAYLAND` and keep restoring
size and maximised state; `window.yaml` needs no format change.
