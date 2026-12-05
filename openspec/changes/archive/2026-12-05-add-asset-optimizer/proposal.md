# Proposal

## Why

Models without authored tangents and with PNG/JPEG textures pay for
preparation work on every load. A 5M-triangle model spends about 87% of its
6.9 s load generating tangents and deduplicating vertices, and another 7%
decoding images. The repository has no reusable way to do this work once,
offline. The only existing BC3 path compresses normal maps with large angular
error (19° median on some benchmark materials), so a proper offline pipeline
also needs a normal-map format suited to unit vectors.

## What Changes

- Add `tools/asset_optimizer`, a C++ command-line tool that writes a
  load-optimised copy of a source asset and never modifies the source. It is
  built as a pipeline of independent passes, so new passes and asset kinds can
  be added later without restructuring it. Initial passes:
  - **tangents**: generates missing tangents and repairs invalid ones, using
    the same algorithm as the engine's runtime fallback.
  - **textures**: converts PNG/JPEG images to DDS. Colour, metallic-roughness
    and emissive maps become BC3 with full mip chains. Normal maps become BC5
    with renormalised mip chains, and the tool reports their angular error.
- Extract tangent generation and repair, the normal-map mip chain, block
  compression and DDS writing into a shared asset-processing library with no
  Vulkan or ECS dependencies. The engine loader and the tool both link it.
- Add BC5 texture support to the engine:
  - DDS loading of BC5 from the DX10 header and the legacy `ATI2`/`BC5U` FourCCs
  - BC5 restricted to the normal slot
  - a `BC5` texture format, sampled as `VK_FORMAT_BC5_UNORM_BLOCK`
  - `"bc5"` in serialised scene resources
- **BREAKING (rendering):** fragment shaders rebuild normal-map Z from X and Y
  for every normal-map format. Z values stored in RGBA8 normal maps are ignored.
- Packaging stays in `tools/pack_kasset.py`, which consumes the optimiser's
  output.
- Benchmark asset preparation (`benchmark_assets.py`) keeps its pinned sources
  and material recipe, but hands tangent repair and texture conversion to
  `asset_optimizer`. As a result:
  - normal maps become BC5, and every map gets a full mip chain
  - the Python BC3 encoder, the Pillow dependency and the 39 pinned tangent
    repairs are removed
  - the profile becomes `engine-pbr-opaque-bc3-bc5n-mips-v1` with converter
    `krisp-benchmark-assets/5`
  - **BREAKING (benchmarks):** existing prepared caches migrate to the new
    profile, and existing baselines become incompatible.

## Capabilities

### New Capabilities
- `asset-optimization`: offline conversion of source assets into
  load-optimised copies through composable passes, starting with tangents and
  textures.
- `compressed-normal-textures`: loading, validation and shading of
  two-channel BC5 normal maps, including Z reconstruction.

### Modified Capabilities
- `performance-benchmarking`: prepared benchmark textures change profile (BC5
  normal maps, full mip chains), and preparation relies on the asset optimiser.
  This replaces the pinned tangent-correction rule and the Pillow dependency,
  and lets caches from the previous DDS profile migrate.

## Impact

- **New code:**
  - `src/asset_processing/` (shared library)
  - `tools/asset_optimizer/` (executable, plus a Meson test)
- **Modified code:**
  - `src/resource_loader/` mesh and material import: uses the shared library,
    and the DDS reader gains BC5
  - `src/renderable/material.hpp` (`ETextureFormat`)
  - `src/serialization/scene_resources.cpp`
  - `src/graphics_engine/graphics_engine_texture_manager.ipp`
  - the texture and skinned rasterisation fragment shaders
  - `applications/benchmarks/performance/benchmark_assets.py`,
    `assets.lock.json`, `requirements-assets.txt` (removed), the benchmark
    runner's preparation step, and `test_benchmark_assets.py`
- **Dependencies:** no new ones. Uses `stb_dxt.h`, `stb_image_resize2.h` and
  the fastgltf exporter from existing Conan packages.
- **Tests and baselines:**
  - new unit, loader and end-to-end tests
  - rendering-fidelity baselines may change wherever normal maps store
    non-unit Z
  - performance and asset-loading baselines must be re-recorded against the
    new benchmark profile
- **Docs:** `docs/ASSETS.md`, `docs/PERFORMANCE.md`,
  `docs/research/NORMAL_MAP_QUALITY.md`,
  `docs/benchmarks/BENCHMARK_ASSETS.md`.
