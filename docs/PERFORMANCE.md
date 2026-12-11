# Performance

This file holds the current cost model and measured hotspots. Keep it to
*current* behaviour: replace outdated notes instead of appending history, and
keep raw measurement evidence in commit messages or benchmark run output. Costs
are modelled expectations unless a measurement is cited.

## Measuring

Benchmark only in optimized Release with assertions disabled (`build/release`,
`--buildtype=release -Db_ndebug=true`); the benchmark runner rejects anything
else. See [BENCHMARKS.md](benchmarks/BENCHMARKS.md) for suites and baseline
comparison and [RUNTIME_OBSERVATION.md](RUNTIME_OBSERVATION.md) for the timing
boundaries.

Debug builds enable `VK_LAYER_KHRONOS_validation`, whose CPU cost can sharply
reduce FPS in draw-heavy scenes. For interactive Debug runs, disable its checks
without unloading it:

```sh
VK_LAYER_DISABLES=VK_VALIDATION_FEATURE_DISABLE_ALL_EXT uv run krisp sandbox --debug
```

Do not use `VK_LOADER_LAYERS_DISABLE`: Debug requests the layer explicitly, so
filtering it out can break instance creation. Debug timings are never
comparable to Release.

Same-host baseline/control runs of unchanged code (2026-11, RTX 5070 Ti, Xvfb)
varied by up to ±35% in submission rate and ±45% in CPU active work, while GPU
medians stayed within ±0.2%. Regressions of a few percent in CPU or throughput
metrics cannot be resolved without a quiet, controlled host; GPU spans are the
most reliable signal.

## Measured hotspots

**Point-light shadow generation dominates the shadowed Sponza workload.**
Release, RTX 2070, 1280×720, 4× MSAA, 1024² faces, 16-tap PCF (before face
rejection):

| Shadow-casting lights | Uncapped presents/s | Total GPU ms | Shadow GPU ms | Main GPU ms |
| --- | --- | --- | --- | --- |
| 0 (unshadowed) | 280 | 3.33 | — | — |
| 1 | 100 | 9.77 | 6.15 | 3.33 |
| 4 | 33 | 29.07 | 22.96 | 6.06 |
| 8 | 16.6 | 58.46 | 47.24 | 11.10 |

Every caster (3.74 M triangles, 401 draws) is sent through a geometry shader
that emits it to all six faces of every light, with no light-range culling and
no caching. Probes showed the cost is geometry output, not pixels: 256² faces
and removing radial depth barely changed it, while rejecting triangles outside
each face's clip volume cut it roughly in half. Production face rejection
reduced one-light shadow time from 6.14 to 3.37 ms (99 → 139 presents/s). A
one-face-per-invocation geometry-shader layout was slower. Remaining options
are in [research/SHADOW_PERFORMANCE.md](research/SHADOW_PERFORMANCE.md).

**Uniform upload grew ~5× after the Vulkan modernisation** (dynamic rendering,
VMA, Synchronization2; 2026-11-05, RTX 5070 Ti): ~0.04 → ~0.20 ms per frame,
with CPU graphics active work up 6–13% and synthetic-scene GPU spans down
11–13%. At the time every per-object uniform and bone write mapped and unmapped
the whole buffer through VMA; buffers are now persistently mapped, and the
figure has not been re-measured since.

**Frame pacing.** Independently paced 60 Hz game and graphics loops with a
latest-wins mailbox produce repeated and skipped snapshots as their phases
drift, causing visible stutter. One-tick translation interpolation did not fully
fix it. Paced multi-light runs also miss 60 Hz with large frame-time tails.

**Environment lighting precompute.** Processing the default skybox on the CPU
took 3.23 s (Debug): 2.44 s specular prefilter, 648 ms BRDF LUT, 142 ms
irradiance, versus 41 ms to decode the faces. Hence the precomputed `.krisp-ibl`
asset (~600 KiB); other cubemaps still pay this cost synchronously at load.

## Cost model

### Lighting and shadows

- Each lit fragment loops over up to eight lights. Each contributing shadowed
  light costs 16 cube-array depth samples (up to 128 per fragment), with
  per-tap direction normalisation and receiver-plane correction.
- Shadow command recording scales with shadowed lights × caster draws.
- Each shadow cube is ~24 MiB (six 1024² `D32_SFLOAT` layers) per swap-chain
  image. Capacity grows by powers of two and never shrinks before shutdown.
- With shadows disabled, the shadow pass and its clears are skipped; capacity is
  kept for re-enabling.
- Reduce PCF taps or add spatial culling only after profiling identifies them;
  revalidate shadow stability when changing the kernel.

### Shading

- The GGX/Smith BRDF, inverse-square attenuation, and a per-vertex
  inverse-transpose normal matrix run on every lit path. The static normal
  matrix could be precomputed per renderable; skinned meshes need the
  per-vertex form for blended non-uniform scale.
- Every lit fragment also does three IBL lookups (irradiance, specular — up to
  two mips under trilinear — and BRDF LUT).
- Optional texture slots (five per material) bind shared 1×1 neutral images and
  are skipped by flags, avoiding per-combination pipelines. Present maps add a
  sample each, including occlusion even when it shares the metallic-roughness
  image (a likely texture-cache hit); normal maps add tangent arithmetic.
- Pipeline variants multiply across vertex layout × textured/factor-only ×
  lit/unlit × alpha mode × sidedness × stencil. Unlit fragments skip all
  lighting, and unlit renderables skip the shadow pass.
- `MASK` adds discard (and a base-colour sample in the shadow pass), which can
  hurt early depth. Double-sided disables culling. `BLEND` draws are
  depth-sorted on the CPU every frame and add overdraw.
- HDR targets are RGBA16F (twice the former BGRA8 bandwidth) plus one
  full-screen presentation draw.

### Textures and memory

- Decoded RGBA8 images cost `4 × w × h` bytes per level; normal-map chains add
  ~⅓ (up to ~2× for very thin images) and CPU filtering at load. Images without
  mips alias under minification.
- BC3 and BC5 DDS stay compressed (~1 byte/pixel) on upload and sampling.
- Decoded images, GPU images, and samplers are shared across slots that read an
  image the same way (sRGB colour, linear data, or normal), so packed
  occlusion-roughness-metallic and shared base-colour/emissive images upload
  once; each material binding still uses a descriptor.
- MikkTSpace can split vertices at tangent seams.
- Base-colour compositions: one full-output draw per layer, generated once when
  first live, so many new compositions can spike one frame. Outputs are
  single-mip RGBA8 (4 MiB at 1024²). An engine-wide pool of 128 compositor
  layer descriptors limits the combined layers of live compositions.
- VMA suballocates device memory and may retain partly used blocks, so reserved
  memory can exceed live resources.
- The shared vertex and index buffers start at 72 MB and 40 MB (consumers can
  set initial capacities through `RuntimeOptions`; benchmark workers use 128 MiB
  and 64 MiB) and grow on demand to at least double, up to 4 GiB each. Growth
  allocates the new buffer, copies the old contents on the GPU and waits for the
  queue to idle, so it costs a one-off stall during upload and briefly holds
  both buffers in device memory.
- Mesh, material and texture uploads, with their image layout transitions, are
  recorded into one batch command buffer and staged linearly in one staging
  buffer that grows to fit the largest upload. The batch is submitted and its
  fence waited on once before the frame submits, so a frame that uploads pays
  one GPU round trip rather than one per copy. It is flushed early when staging fills,
  before single-time commands, and before retired resources are freed.

### Frame preparation and submission

- Snapshot construction scales with renderables, skeleton poses, bone
  attachments, particles, and highlighted IDs. While the topology revision is
  unchanged a tick only composes transforms, visibility and bone poses; the
  sorted definition list, its validation and the graphics-side ID indices are
  rebuilt only when renderables are added, removed or replaced. Follow cameras update after
  physics and application ticks so camera and target share one pose.
- Topology (draw lists, per-renderable resources) is rebuilt only when
  membership changes, and each draw item caches its material state (alpha
  mode, cutoff, sidedness, premultiplication) at rebuild. Draw lists are
  state-sorted to skip redundant pipeline and vertex binds; the shared index
  buffer is bound once per pass and addressed with `firstIndex`. Transform and
  material descriptor sets are still bound per draw.
- Host-visible buffers (per-object uniforms, bones, staging, readback) are
  mapped once and stay mapped; a write costs a copy plus a flush, which is a
  no-op on host-coherent memory.
- Frame resources are per swap-chain image; draw submission never waits for
  queue idle. Deferred retirement avoids device-wide stalls but lets old and new
  allocations coexist while frames are in flight.
- UI frames are built on the game tick: event-free UI processing, ImGui frame
  building, and a deep copy of the draw lists into an immutable `UiFrame`.
  With the full editor UI this adds roughly 0.1 ms per tick and removes about
  the same from each graphics frame, which only re-resolves texture keys when
  a new UI frame arrives and records it. Release, RTX 5070 Ti, 500 moving
  objects, uncapped: tick p50 about 0.25 ms, graphics active work p50
  about 0.13 ms.
- UI texture updates (font-atlas growth or new glyphs) copy the whole affected
  texture once into a new immutable version; unchanged versions are shared by
  every later frame. The renderer re-uploads a texture only when its version
  changes.
- On X11 servers that present over the window's X connection, such as Xvfb,
  the GLFW platform backend's per-frame window queries can wait behind a
  presentation, adding up to one present call to a game tick. Hardware
  presentation on a desktop session is not affected.
- Recording keeps at most two queued frames for the encoder (~16 MiB at 1080p)
  and applies backpressure beyond that.

### Animation

- World transforms are cached and dirtied per subtree.
- Each skeleton has one bone-buffer slot per swap-chain image, shared by all its
  renderables; target-skeleton imports reuse it instead of duplicating rigs.
- Cross-fades keep per-bone source/target poses while active. Bone attachments
  compose the source skeleton's model-space pose once per frame.

### Physics

- Jolt steps at a fixed 60 Hz with at most four accumulated steps per update,
  using worker threads and a 10 MiB temporary allocator per world. Dynamic
  bodies publish a pose blended between the last two steps by the leftover
  accumulator fraction, so a tick that runs zero or two steps does not stutter;
  entity poses trail the simulation by up to one step. Capacities:
  65,536 bodies, 65,536 pairs, 10,240 contacts.
- Continuous collision detection is opt-in per body; shape changes rebuild the
  body, so batch them.
- Static triangle meshes are cooked synchronously at body creation (not per
  frame); bodies also keep their source vectors for saving, and there is no
  cross-body shape cache. Prefer simplified collision geometry.
- Capsule controllers run sequential Jolt `ExtendedUpdate` queries before the
  rigid-body step. Reuse controllers instead of recreating them.

### Loading

- Startup budgets bound the work between checkpoints (8 renderables / 4 ms per
  graphics iteration, 10 ms event polling), not total startup time.
- Decoding a document retains the parsed fastgltf asset with all buffers and
  encoded images resident; meshopt-compressed views are decompressed once at
  decode and kept alongside, so compressed assets hold both copies. Images are
  decoded to pixels only for textures that are built. Eager registration moves
  decode earlier but retains the same data.
- In large textured scenes, reading dependency files (first touch of the
  retained file buffers) and image decode dominate instantiation; mesh
  conversion is next. Material construction itself is negligible.
- Resource-loading translation units, including stb image decoding and
  MikkTSpace, always compile at `-O3`, including Debug.
- Generating missing tangents runs MikkTSpace over every triangle (about 1 s
  per million triangles) plus vertex deduplication; assets that ship TANGENT
  avoid it.
- `asset_optimizer` output removes both dominant costs: tangents are baked and
  textures are BC3/BC5 DDS uploaded without decoding. For a 5M-triangle model
  with three 4K-8K textures, CPU import falls from about 6.3 s to 0.25 s. The
  trade-off is file size: views are stored uncompressed and DDS mip chains
  are larger than JPEG/PNG (45 MB meshopt GLB to 300 MB), so first-touch file
  reads grow accordingly.

### Observation

Runtime observation, when enabled, copies fixed-size records into two bounded
per-thread rings (overflow invalidates benchmark results) and adds eight
timestamp queries per in-flight frame. It adds no waits; its overhead has not
been quantified. Without an observer nothing is allocated. The benchmark FPS/TPS
overlay is included in measured work.
