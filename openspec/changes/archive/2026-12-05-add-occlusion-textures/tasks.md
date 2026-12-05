# Tasks

## 1. Texture decode policies

- [x] 1.1 Replace `ETextureSemantic`'s per-slot values with `COLOR`, `LINEAR` and `NORMAL` (design D1), updating the loader, `AssetRegistry`, the texture manager, descriptor writes, `game_engine.cpp` material edits, the GUI and `scene_resources.cpp` (serialised names `color`, `linear`, `normal`). Move the base-colour composition check and the BC5 rule onto slot or policy as D1 describes. Verify with `meson test -C build/debug -j 6 krisp_tests` (`--gtest_brief=1`), and add a registry test showing one image used as base colour and emissive yields one texture handle.
- [x] 1.2 Update `docs/ASSETS.md` (texture handles are per source image and decode policy) and `docs/SERIALIZATION.md` if it names semantics. Verify the docs match the code with `rg -n 'BASE_COLOR|METALLIC_ROUGHNESS' docs src` returning no stale semantic names.

## 2. Occlusion slot and shading

- [x] 2.1 Add the occlusion slot to `PbrMaterial::TextureSlots` and `occlusion_strength` (validated to [0, 1]) to `PbrMaterial`/`MaterialData`; add `PBR_OCCLUSION_TEXTURE` and `RASTERIZATION_OCCLUSION_TEXTURE_DATA_BINDING` to `shared_data_structures.txt`; add the binding to the descriptor layout and writes with the neutral white image, and raise the combined-image-sampler pool size. Verify the sandbox builds (`meson compile -C build/debug -j 6 sandbox`) and existing tests pass.
- [x] 2.2 Pass an occlusion factor into `evaluate_gltf_image_based_lighting` and compute it in the texture and skinned fragment shaders (design D2). Verify shaders compile, and that the rendering-fidelity run reproduces every current capture of assets without occlusion pixel-identically.
- [x] 2.3 Import `occlusionTexture` and `strength` in `resource_loader_material.ipp` with the `LINEAR` policy, removing the rejection; record strength in resource provenance. Verify with resource-loader tests: a packed ORM material imports with both slots referencing one texture handle; strength 0.25 is preserved; strength 1.5 fails naming the material.
- [x] 2.4 Persist the occlusion slot and strength in saved scenes, and expose occlusion in `PbrMaterialEdit` and the GUI material editor. Verify with a scene round-trip test (texture and strength 0.5 preserved) and an edit-API test that sets and clears occlusion.
- [x] 2.5 Update `docs/ASSETS.md` (occlusion supported, rejection list), `docs/RENDERING.md` (occlusion applies only to image-based lighting), `docs/PERFORMANCE.md` (one sample per occluded fragment, ORM shares its GPU image) and remove the occlusion item from `docs/TODO.md`. Verify the docs describe the implemented behaviour.

## 3. BC4 occlusion maps

- [x] 3.1 Add `encode_bc4`/`decode_bc4` to `asset_processing/block_compression` and BC4 (legacy `ATI1`, `BC4U`; DX10 80) to `read_dds`/`write_dds`. Verify with unit tests: BC4 round trip on 1x1 and 5x3 images within a bounded error, and DDS header round trips for each accepted header.
- [x] 3.2 Add `ETextureFormat::BC4` with the `VK_FORMAT_BC4_UNORM_BLOCK` mapping, loader rejection outside the occlusion slot, and `"bc4"` in `scene_resources.cpp` requiring mip metadata. Verify with tests: a BC4 occlusion map loads with its mips through `MSFT_texture_dds`; a BC4 base colour fails naming the material and slot; a BC4 texture survives a scene round trip.
- [x] 3.3 Document BC4 in `docs/ASSETS.md` (accepted headers, occlusion-only rule). Verify against the loader's accepted headers.

## 4. Optimiser occlusion role

- [x] 4.1 Classify occlusion uses in the texture pass (design D4): images shared with metallic-roughness keep the `Linear` BC3 variant; occlusion-only images get an `Occlusion` role encoded as BC4 with a linear red-channel mip chain. Verify with `asset_optimizer` tests: a packed ORM fixture yields one BC3 image referenced by both slots; a standalone occlusion fixture yields a BC4 image with a complete chain; the engine imports both outputs; a second run leaves the output unchanged.
- [x] 4.2 Update the `asset_optimizer` section of `docs/ASSETS.md` with the occlusion role. Verify the documented behaviour matches a run on the fixtures.

## 5. Benchmark profile

- [x] 5.1 Stop removing `occlusionTexture` in `benchmark_assets.py`, drop the `removed_occlusion_bindings` delta, bump to `engine-pbr-opaque-orm-bc3-bc5n-mips-v1`/`krisp-benchmark-assets/6`, add the previous profile to the migratable list, regenerate the lock file's runtime hashes, and update the fidelity worker's pinned profile. Verify `test_benchmark_assets.py` and `test_benchmark_runner.py` pass, and that a real cache on the previous profile migrates with a backup kept.
- [x] 5.2 Update `docs/benchmarks/BENCHMARK_ASSETS.md` for the new profile (Flight Helmet keeps occlusion; ORM images stay BC3). Verify the doc matches `prepared.json`.

## 6. Integration

- [x] 6.1 Run the rendering-fidelity suite against a HEAD build and compare captures pixel by pixel. Verify that procedural captures are unchanged, that every reference case renders (optimised assets change textured references), and present the diffs for baseline approval.
- [x] 6.2 Run the Release `smoke`, `standard` and `asset-loading` suites on the discrete GPU, confirm every worker completes, and record the new standard and asset-loading baselines (run IDs in the commit message). Verify a follow-up comparison reports a compatible baseline.
- [x] 6.3 Run `meson test -C build/debug -j 6` and `openspec validate add-occlusion-textures --strict`. Verify both pass.

## 7. Optimised fidelity reference assets

- [x] 7.1 Run `asset_optimizer` during fidelity preparation into `meshes/<name>/optimized/`, pin the outputs in the lock (schema 2) with a `--update-lock` refresh, pass the launcher's optimiser, and render the optimised copy in the worker (design D6). Verify with `test_fidelity_assets.py` (stub optimiser: outputs recorded, drift rejected until the lock is updated), Debug and Release optimisers producing identical locks, and the real cache verifying.
- [x] 7.2 Add an `asset_optimizer` test for a JPEG base-colour source. Verify `asset_optimizer_tests` pass.
- [x] 7.3 Update `docs/benchmarks/RENDERING_FIDELITY.md` and record the alpha-mask mip erosion seen in `AlphaBlendModeTest` in `docs/TODO.md`. Verify the docs match the preparation code.

## Workflow follow-up

- Archive this change after review and commit.
