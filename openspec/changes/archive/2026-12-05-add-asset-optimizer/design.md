# Design

## Context

See proposal.md for motivation. Constraints that shape the approach:

- **Tangent and normal-mip code is internal to the loader.**
  - `GltfImport::generate_tangents` (MikkTSpace, Gram-Schmidt correction, vertex
    deduplication into a `TangentRemap`) lives in
    `src/resource_loader/resource_loader_mesh.ipp`.
  - `build_normal_mip_chain` lives in an anonymous namespace in
    `resource_loader_material.ipp`.
  - The loader runs tangent generation *after* converting positions and normals
    to Krisp's left-handed basis. The tool must work in glTF's basis.
- **The loader is built at `-O3`** in every build type through the
  `resource_loader_objects` extraction in `src/meson.build`.
- **The DDS reader** (`load_dds_texture_data`) accepts only legacy-header DXT5.
  `ETextureFormat` has `RGBA8` and `BC3`. `texture_format()` maps semantics to
  sRGB or UNORM Vulkan formats.
- **Fragment shaders** decode normal maps as `texture(...).xyz * 2 - 1`:
  `shaders/rasterization_shaders/texture/fragment_shader.glsl` and the skinned
  variant.
- **Available packages:**
  - `stb_dxt.h` provides `stb_compress_dxt_block` and `stb_compress_bc5_block`.
  - `stb_image_resize2.h`, `stb_image` and the fastgltf `FileExporter` are in
    existing Conan packages.
- **Existing tool convention:** `tools/environment_map_precompute` is a single
  Meson executable under `tools/`.

## Goals / Non-Goals

**Goals:**
- One implementation of tangent generation, normal mip chains and block
  compression, shared by the runtime and the offline tool.
- A pass pipeline where a new pass or asset kind is an addition, not an edit
  to a central dispatcher.
- Byte-deterministic output for identical input and options.

**Non-Goals:**
- **Out of scope for now:**
  - meshopt re-encoding, vertex-cache or overdraw optimisation, LODs,
    quantisation
  - animation compression
  - `.kasset` output
  - a BC3 or BC5 encoder better than stb's
  - batch or recursive directory processing
- **Never planned:** runtime use of the optimiser, and GPU-side encoding.
- **Not changing:** the benchmark preparer's download, verification, ZIP
  safety and material recipe. Only its tangent and texture steps move to the
  tool.

## Decisions

### D1. Shared library `src/asset_processing/`
A static library, `asset_processing_objects`. It depends only on glm,
MikkTSpace, stb and meshoptimizer, with no Vulkan, ECS, engine types or
fastgltf. It is compiled at `optimization=3` with `-ffp-contract=off`, and so
is the loader. The engine's `krisp_libs` extracts its objects, and the tool
links it through `asset_processing_dep`. Its contents:

- `tangents.hpp`: `generate_tangents(positions, normals, texcoords, indices)`
  returns a remap that lists the source vertex and tangent for each output
  vertex, plus remapped indices. Also `validate_tangents` and `repair_tangents`
  (orthogonalise, fall back to an axis, keep handedness).
- `normal_maps.hpp`:
  - `build_normal_mip_chain(rgba8 base)` returns RGBA8 levels
  - `angular_error(source, decoded)` returns the median and 95th percentile
- `block_compression.hpp`: `encode_bc3(level)` and `encode_bc5(level)`, with
  4x4 padding.
- `dds.hpp`: `write_dds(format, levels)` and `read_dds(bytes)`. Both are
  format-tagged, so the engine and the tool share one parser.

Errors are reported by throwing an `AssetProcessingError`. The loader wraps it
in `ResourceLoadError` with its own context.

*Alternative:* keep the code in the loader and have the tool link all of
`krisp_libs`. Rejected: the tool would pull in Vulkan, the ECS and the window
system just to run MikkTSpace, and the loader's internal headers would become
a public surface by accident.

### D2. Tangent generation runs in glTF space in both callers
The loader moves its `generate_tangents` call before the basis conversion. It
generates on glTF-space positions, normals and UVs, then converts the whole
vertex, tangent included, with `tangent_to_krisp_basis`. That way a tangent
baked offline and a tangent generated at runtime are identical after
conversion, which the spec requires.

*Alternative:* generate in Krisp space and have the tool convert back.
Rejected: MikkTSpace is not exactly mirror-symmetric, so results would differ
slightly and a parity test would need tolerances.

### D3. Tool structure: document kinds and passes
```
tools/asset_optimizer/
  main.cpp              argument parsing, report printing, exit codes
  pipeline.hpp/.cpp     Pass interface, registry, ordered run
  gltf_asset.hpp/.cpp   load (fastgltf + meshopt decode), mutate, export
  image_asset.hpp/.cpp  standalone PNG/JPEG -> DDS
  passes/tangent_pass.cpp
  passes/texture_pass.cpp
```
- A `Pass` has `name()`, `applies_to(AssetKind)` and
  `run(Asset&, Report&)`. Passes register in a static table, in order.
- Unknown `--only` names are rejected before any I/O.
- `Asset` is a variant of `GltfAsset` and `ImageAsset`. A new asset kind adds
  an alternative plus a loader and writer.

The tool's glTF loading reuses the engine's meshopt decode logic. That logic
moves into `asset_processing` as `decode_meshopt_view(...)`, which keeps the
library independent of fastgltf: it takes raw bytes plus the mode and filter
parameters.

*Alternative:* load through the engine's `ResourceLoader`. Rejected: it
produces engine meshes in Krisp space, not an editable glTF document.

### D4. Writing glTF
The tool edits `fastgltf::Asset` in place and owns the new buffer bytes:
- Replaced attributes get new accessors and buffer views in a single new
  buffer.
- Unreferenced views and buffers are dropped, and meshopt compression is
  removed from rewritten primitives.
- Output is written with `fastgltf::FileExporter`: `writeGltfBinary` for
  `.glb`, `writeGltfJson` with buffer and image file paths for `.gltf`.
- The tool writes to a temporary file beside the target, then renames it over
  the target.
- Determinism: stable iteration order, no timestamps, and the exporter's
  generator string fixed to `krisp asset_optimizer`.

### D5. Tangent pass
- **Which primitives:** those that have a material with a normal texture and
  `TEXCOORD_0`. Other primitives are left untouched, matching what the loader
  requires.
- **Valid tangents** pass through unchanged.
- **Parallel or degenerate tangents** are repaired in place, with the same
  vertex count.
- **Missing tangents** are generated. The remap rewrites every vertex
  attribute (POSITION, NORMAL, TEXCOORD_n, COLOR_n, JOINTS_n, WEIGHTS_n) by
  source index, and rewrites the indices.
- **Rejected:** primitives with morph targets, and generation on non-indexed
  primitives whose attributes cannot be remapped.
- **Missing normals:** the pass generates flat normals the way the loader
  does, since tangents need them, and records this in the report.

### D6. Texture pass
- **Classifying images:** each image is classified by the material slots that
  reference it.
  - Normal slot: BC5 variant.
  - Base colour or emissive: sRGB BC3 variant.
  - Metallic-roughness: linear BC3 variant.
  - An image used in several categories gets one output image per category.
    Textures are retargeted to point at the right variant.
- **Colour mip chains:** base colour and emissive mips are downsampled in
  linear space with `stb_image_resize2`, using its sRGB-aware mode. The
  metallic-roughness mips use linear mode.
- **Normal mip chains:** the normal mip chain comes from the shared library and
  is encoded per level with `encode_bc5`. Angular error is computed on the base
  level.
- **DDS headers:** BC5 is written with a DX10 header
  (`DXGI_FORMAT_BC5_UNORM`). BC3 keeps the legacy DXT5 header, which every
  existing reader already accepts.
- **glTF references:** textures get `MSFT_texture_dds` with `source` dropped.
  The extension goes into `extensionsUsed` and `extensionsRequired`, and the
  now-unused PNG and JPEG images are removed.
- **Existing DDS images** pass through unchanged, which makes a second run
  idempotent.

### D7. Engine BC5 support
- **DDS reading:** `read_dds` recognises:
  - the legacy `DXT5`, `ATI2` and `BC5U` FourCCs
  - DX10 `BC3_UNORM`, `BC3_UNORM_SRGB` (treated as BC3) and `BC5_UNORM`

  It rejects everything else, naming the format.
- **Format and Vulkan mapping:** `ETextureFormat::BC5` maps to
  `VK_FORMAT_BC5_UNORM_BLOCK` for every semantic. The loader rejects BC5
  outside the `NORMAL` semantic, with the material and slot in the message.
- **Serialisation:** `scene_resources.cpp` adds `"bc5"`, with the same
  mip-metadata requirement as BC3.
- **Shaders:** both fragment shaders call a shared
  `decode_normal_map(vec2 rg)` in `shaders/library/library.glsl`:

  ```
  xy = rg * 2 - 1;  z = sqrt(max(1 - dot(xy, xy), 0));  return normalize(vec3(xy, z));
  ```

  `normal_scale` is applied to `xy` after reconstruction, as today.
- **Device feature:** BC compression is already required for BC3
  (`textureCompressionBC`), so nothing new is needed.

### D8. Command line
```
asset_optimizer INPUT OUTPUT [--only PASS[,PASS...]] [--report PATH] [--quiet]
```
- Exit 0 on success, 1 on a processing error, 2 on a usage error.
- The report goes to stdout:
  - passes run, and primitives and images touched
  - vertex counts before and after
  - output size
  - angular error per normal map
- `--quiet` suppresses everything except errors.
- `--report PATH` writes the same report as JSON, with a stable schema and a
  `schema_version` field. Benchmark preparation reads it.

### D9. Tests
- **`asset_processing` unit tests:**
  - tangent generation matches the loader's previous output on existing
    fixtures
  - repair of parallel tangents
  - BC5 encode/decode error bound
  - DDS round-trip for each header kind
  - normal-mip renormalisation
- **Resource-loader tests:**
  - BC5 DDS through DX10 and ATI2
  - BC5 rejected outside the normal slot
  - BC5 scene serialisation round-trip
- **One Meson end-to-end test, `asset_optimizer`:**
  - optimise a fixture glTF that has a normal map, no tangents and PNG
    textures
  - import the output with the engine loader
  - assert it has tangents, BC3 and BC5 formats, and the same triangles
  - run the tool again and assert the output is unchanged
- **Rendering fidelity:** rerun the suite and update baselines only where the
  Z-reconstruction change explains the difference.

### D10. Benchmark preparation drives the optimiser
- **What stays in `benchmark_assets.py`:**
  - the download, verification and extraction pipeline
  - the material recipe (Flight Helmet AO and lenses, Sponza light-bulb
    emissive)
  - `prepared.json` publication and cache migration

  After writing the recipe-adjusted glTF to staging, it runs `asset_optimizer
  STAGED.gltf RUNTIME.gltf --report report.json` once per model.
  `prepared.json` records the tangent repair counts and normal-map angular
  error from that report, replacing the pinned-repair metadata.
- **What is removed:**
  - the Python BC3 encoder, PNG reading, DDS writing and normal mip code
  - `_repair_pinned_tangents` and `sponza_tangent_repairs` in
    `assets.lock.json`
  - `requirements-assets.txt` and the Pillow import

  Validation of source PNG dimensions moves into a PNG header read with the
  standard library, which already exists as `_png_size`.
- **Finding the optimiser:** the C++ `benchmarks` launcher
  (`applications/benchmarks/benchmarks.cpp`) already passes `--executable` and
  `--source-root` to the Python runner. It also passes `--asset-optimizer`,
  with the path compiled in through a Meson define, the same way as
  `KRISP_SOURCE_DIR`. The `benchmarks` target depends on `asset_optimizer`,
  so it is always built. The runner forwards the path to `prepare_assets`.
  - Running `benchmark_assets.py` directly takes `--optimizer PATH`, which
    defaults to the Release build, then the Debug build.
  - A missing binary fails before staging, naming the
    `meson compile -C build/<mode> asset_optimizer` command.
  - The optimiser's binary hash is *not* part of the asset identity. Output
    hashes are, and they are verified as usual.
- **Profile and cache migration:**
  - The profile becomes `engine-pbr-opaque-bc3-bc5n-mips-v1`, with converter
    `krisp-benchmark-assets/5`.
  - `engine-pbr-opaque-bc3-normal-mips-v1`/`4` joins the recognised previous
    profiles, so its cache migrates through the existing staging-and-backup
    path. `engine-pbr-opaque-bc3-v1`/`3` and the PNG profile stay recognised.
- **Debug/Release determinism:**
  - `asset_processing_objects`, the loader objects and the tool always build
    at `-O3`.
  - The encoders and mip filters must not depend on FP contraction: build with
    `-ffp-contract=off` for that library.
  - Verified by a test that prepares a small fixture with both builds when
    both exist. The asset_optimizer end-to-end test also checks output hashes
    against committed values.
- **Tests:** `test_benchmark_assets.py` drops its Pillow-dependent cases. It
  gains tests that the recipe output feeds the optimiser, that a missing
  optimiser fails before staging, and that the prior profile is recognised.
  Preparation runs a stub optimiser in unit tests and the real one in the
  Meson test.

## Risks / Trade-offs

- **[Risk] Moving tangent generation before basis conversion changes runtime
  tangents slightly for existing assets.**
  → Covered by the fidelity suite. MikkTSpace on mirrored input should agree
  up to rounding, and any differences are accepted as part of this change.
- **[Risk] Rebuilding Z changes shading for normal maps whose stored Z is not
  unit-consistent.**
  → Intended (see proposal, BREAKING). The fidelity suite shows where.
- **[Trade-off] stb's BC3 and BC5 encoders are fast but not the best quality.**
  → The angular-error report measures normal maps. A better encoder can
  replace `block_compression` later without touching callers.
- **[Risk] Vertex splitting grows buffers, and remapping JOINTS and WEIGHTS
  could corrupt skinning if the remap is wrong.**
  → The end-to-end test fixture includes a skinned primitive, and its triangle
  and attribute equality checks cover it.
- **[Trade-off] Removing meshopt compression from rewritten primitives makes
  files larger.**
  → Load time is the goal. Re-encoding is a natural later pass.
- **[Risk] The general tangent repair may change tangents beyond the 39
  previously pinned, if its validity threshold catches near-parallel cases.**
  → `prepared.json` records repair counts per mesh, and the change reviews
  them once. The benchmark profile version covers any difference.
- **[Trade-off] Benchmark preparation now needs a compiled tool.**
  → The runner always has a build directory, and direct use gets a clear
  diagnostic. Valid caches never need the tool.
- **[Trade-off] Full mip chains and BC5 change benchmark GPU memory and
  sampling cost.**
  → Intended. The new profile makes old baselines incompatible, and they are
  re-recorded.
- **[Risk] The CPU-side mip chain doubles memory per image during
  conversion.**
  → The tool processes images one at a time.

## Migration Plan

Existing prepared benchmark caches migrate automatically to the new profile
(D10), keeping a backup. Benchmark baselines must be re-recorded. Other
existing assets keep loading. Optimised assets need an
engine build with BC5 support, which is the same change. Rollback means
reverting the change, after which assets containing BC5 stop loading.
