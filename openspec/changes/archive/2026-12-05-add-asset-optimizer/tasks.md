# Tasks

## 1. Shared asset-processing library

- [x] 1.1 Create `src/asset_processing/` as the static library `krisp_asset_processing` (glm, MikkTSpace and stb only; `optimization=3` and `-ffp-contract=off` in every build type). Link it into `krisp_libs`. Verify `meson compile -C build/debug -j 6 sandbox` succeeds.
- [x] 1.2 Move tangent generation, validation and repair from `resource_loader_mesh.ipp` into `tangents.hpp/.cpp`, throwing `AssetProcessingError`. Have the loader call it and wrap errors in `ResourceLoadError`. Verify the existing resource-loader tests pass.
- [x] 1.3 Move tangent generation in `resource_loader.cpp` ahead of the Krisp-basis conversion (design D2), converting generated tangents with `tangent_to_krisp_basis`. Verify the resource-loader tangent tests pass, and add a unit test showing that generation on a mirrored fixture matches the converted result.
- [x] 1.4 Move `build_normal_mip_chain` into `normal_maps.hpp/.cpp` and add `angular_error`. Verify with unit tests for renormalised mips, the positive-Z fallback and the error statistics.
- [x] 1.5 Move the meshopt view decoding from `resource_loader.cpp` into `asset_processing` as `decode_meshopt_view`, with no fastgltf dependency. Verify the meshopt and quantisation loader test passes.
- [x] 1.6 Add `block_compression.hpp/.cpp` (`encode_bc3`, `encode_bc5`, with padding for sizes that aren't multiples of 4). Verify with unit tests that decode the blocks and bound the error, including on a 1x1 and a 5x3 image.
- [x] 1.7 Add `dds.hpp/.cpp`, with `read_dds` (legacy DXT5, ATI2, BC5U; DX10 BC3, BC3 sRGB, BC5) and `write_dds`. Replace the loader's DDS header parsing with `read_dds`. Verify with header round-trip unit tests and the existing DDS loader tests.

## 2. Engine BC5 normal maps

- [x] 2.1 Add `ETextureFormat::BC5`, the `VK_FORMAT_BC5_UNORM_BLOCK` mapping in `texture_format()`, and loader rejection of BC5 outside the `NORMAL` semantic. Verify with resource-loader tests: a BC5 normal map loads through DX10 and through ATI2, and a BC5 base colour fails with the material and slot named.
- [x] 2.2 Add `"bc5"` to `scene_resources.cpp`, requiring mip metadata as BC3 does. Verify with a serialisation round-trip test of a BC5 texture.
- [x] 2.3 Add `decode_normal_map` to `shaders/library/library.glsl` and use it in the texture and skinned fragment shaders (Z reconstruction, `normal_scale` applied to XY). Verify the shaders compile and that the sandbox renders a normal-mapped model with a BC5 normal map and with an RGBA8 one.
- [ ] 2.4 Run the rendering-fidelity suite. Update baselines only where the difference comes from Z reconstruction or the move of tangent generation into glTF space. Verify the suite passes and that the diffs were reviewed.
- [x] 2.5 Update `docs/ASSETS.md` (Images and Mipmaps: BC5, accepted DDS headers, the normal-slot restriction) and `docs/RENDERING.md` (normal-map Z reconstruction). Verify the docs match the implemented behaviour.

## 3. Optimiser pipeline and I/O

- [x] 3.1 Scaffold `tools/asset_optimizer/`:
  - `main.cpp` with the D8 command line, exit codes and the `--report` JSON schema
  - `pipeline.hpp/.cpp` with the Pass interface, registry and `--only` validation
  - a Meson executable linking `krisp_asset_processing`, fastgltf and meshoptimizer

  Verify that `asset_optimizer --only bogus in.glb out.glb` exits 2 and lists the passes, and that an unsupported input type exits 1 without writing output.
- [x] 3.2 Implement `GltfAsset` loading: glTF/GLB with external and embedded buffers and images, plus meshopt decoding. Implement writing: GLB embedded, or glTF with sibling files; unused buffers and views dropped; deterministic output; temporary file then rename. Verify that with no passes selected, a round-trip of an existing test fixture loads in the engine with the same mesh, and that two runs produce identical bytes.
- [x] 3.3 Implement `ImageAsset` (PNG/JPEG to DDS). Verify that a standalone PNG converted to `.dds` loads as an engine texture.

## 4. Tangent pass

- [x] 4.1 Implement the tangent pass (design D5): pass valid tangents through, repair invalid ones in place, generate missing ones with full attribute remapping, generate missing normals, and reject morph targets. Verify with tool tests: a generated output loads without runtime tangent generation, a skinned fixture keeps identical triangles, joints and weights, and a morph-target fixture fails naming the primitive.
- [x] 4.2 Verify parity: tangents baked by the tool, once loaded, equal the tangents the engine generates at runtime for the same source.

## 5. Texture pass

- [x] 5.1 Implement image classification and variant splitting by material slot. Implement BC3 encoding with sRGB-aware or linear mip chains, and BC5 normal-map encoding. Set up `MSFT_texture_dds` references (used and required, PNG and JPEG sources removed), pass existing DDS through, and report angular error. Verify with tool tests:
  - base colour is BC3 with a full chain
  - normal map is BC5 with unit-length decoded mips
  - an image shared between normal and colour slots yields two variants
  - the report lists the median and 95th-percentile error
- [x] 5.2 Add the `asset_optimizer` Meson end-to-end test: optimise the fixture with every pass, import it with the engine, check tangents, formats and triangles, run again and check the output is unchanged. Verify with `meson test -C build/debug -j 6 asset_optimizer`.
- [x] 5.3 Document the tool in `docs/ASSETS.md`: usage, passes, output layout, the report, and how it fits with `pack_kasset.py`. Verify that the documented command works as written on the Tripo model.

## 6. Benchmark preparation on the optimiser

- [x] 6.1 Have the `benchmarks` launcher pass `--asset-optimizer`, with the path compiled in through a Meson define and a target dependency. Have the runner forward it to `prepare_assets`, and add `--optimizer` with Release-then-Debug defaults to direct `benchmark_assets.py` use. Verify with `test_benchmark_runner.py` argument tests and a test that a missing optimiser fails before staging, naming the build command.
- [x] 6.2 Replace the Python texture and tangent steps in `benchmark_assets.py` with an `asset_optimizer` call per model. Record tangent repair counts and normal-map angular error from `--report` in `prepared.json`. Remove the BC3 encoder, the Pillow import, `requirements-assets.txt`, `_repair_pinned_tangents` and `sponza_tangent_repairs` in `assets.lock.json`. Verify `test_benchmark_assets.py` passes without Pillow installed.
- [x] 6.3 Bump the profile to `engine-pbr-opaque-bc3-bc5n-mips-v1` and the converter to `krisp-benchmark-assets/5`. Add `engine-pbr-opaque-bc3-normal-mips-v1`/`4` to the recognised previous profiles. Verify with a test that a cache in the previous profile migrates through staging with a backup kept, and an unknown profile fails closed.
- [x] 6.4 Prepare the real cache from pinned sources with a Release-built and a Debug-built optimiser. Verify the runtime file hashes are identical, that Sponza has no tangent parallel to its normal, and review the per-mesh repair counts against the 39 previously pinned.
- [x] 6.5 Run the `smoke` suite and the `asset-loading` suite on the new cache. Verify every case completes, and that textured cases report BC5 normal-map memory in the texture audit.
- [x] 6.6 Update `docs/benchmarks/BENCHMARK_ASSETS.md`:
  - the new profile, converter, recipe split between Python and optimiser
  - BC3 and BC5 lossiness with the recorded angular errors
  - no Pillow dependency

  Update `docs/research/NORMAL_MAP_QUALITY.md` with the measured BC5 error for `brickwall_01` and `arch_stone_wall_01` against the previous BC3 figures. Verify the docs match the prepared `prepared.json`.

## 7. Integration

- [x] 7.1 Optimise `resources/default/meshes/tripo_pbr_model.glb` and measure its Release load stages against the unoptimised source. Update `docs/PERFORMANCE.md` with the current cost model for optimised assets; the numbers go in the commit message. Verify the optimised model loads and renders in the sandbox.
- [x] 7.2 Re-record the Release standard and asset-loading baselines on the new profile, with run IDs in the commit message. Verify a follow-up comparison run reports a compatible baseline.
- [x] 7.3 Run the full test suite (`meson test -C build/debug -j 6`, GoogleTest with `--gtest_brief=1`), and `openspec validate add-asset-optimizer --strict`. Verify both pass, including the Python suites that previously needed Pillow.

## Workflow follow-up

- Archive this change after review and commit.
