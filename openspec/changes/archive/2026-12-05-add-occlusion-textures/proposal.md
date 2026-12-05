# Proposal

## Why

The engine rejects glTF `occlusionTexture`, yet many PBR assets ship one, usually
packed into the red channel of the metallic-roughness image (an ORM texture).
Today such assets fail to import: three Khronos rendering-fidelity references
(`AlphaBlendModeTest`, `NormalTangentTest`, `NormalTangentMirrorTest`) error out
on it, and benchmark preparation has to strip Flight Helmet's six occlusion
bindings. Supporting occlusion closes a core glTF material gap at almost no
memory cost for packed assets.

## What Changes

- Import `occlusionTexture` and its `strength`. Shading reads occlusion from the
  red channel and applies it only to image-based (environment) lighting, as glTF
  specifies. Direct point lights are unaffected.
- Add an occlusion slot to `PbrMaterial`, with a neutral default like the other
  optional slots, and carry it through scene saving, provenance and the
  material-edit API.
- **BREAKING:** replace the per-slot `ETextureSemantic` values (base colour,
  metallic-roughness, normal, emissive) with decode policies: sRGB colour,
  linear data and normal. Texture handles are keyed by source image and
  policy, so an ORM image bound as both metallic-roughness and occlusion uses
  one GPU image. Base colour and emissive sharing an image also stop being
  duplicated. Saved scenes use the new names; old scenes are not read.
- Load BC4 DDS images (legacy `ATI1`/`BC4U`, DX10 `BC4_UNORM`) as
  `VK_FORMAT_BC4_UNORM_BLOCK`, accepted only in the occlusion slot.
- `asset_optimizer` texture pass handles the occlusion role: an image used for
  both occlusion and metallic-roughness stays one linear BC3 image; an image used
  only for occlusion becomes BC4, both with complete mip chains.
- Benchmark preparation keeps Flight Helmet's occlusion bindings (new profile and
  converter version; previous profile migrates).
- Rendering-fidelity reference assets are prepared through `asset_optimizer`
  and Krisp renders the optimised copies (sources stay for the independent
  renderers). Every reference case now renders, including `NormalTangentTest`,
  and needs baseline review.

## Capabilities

### New Capabilities
- `material-occlusion`: importing, storing and shading ambient-occlusion
  textures, including the BC4 single-channel format they may use.

### Modified Capabilities
- `asset-optimization`: the texture pass gains an occlusion role (shared ORM
  images stay BC3; standalone occlusion maps become BC4).
- `performance-benchmarking`: the Flight Helmet material profile no longer removes
  occlusion bindings; profile identity changes.

## Impact

- Code: `src/renderable/material.hpp`, `shared_code/shared_data_structures.txt`,
  the texture and skinned fragment shaders and `library.glsl`, descriptor layout
  and writes in `graphics_engine.cpp`/`descriptor_manager.ipp`, the texture
  manager, resource loader material code and `asset_processing` (BC4 encode,
  decode and DDS), `asset_registry`, `scene_resources.cpp`, resource provenance,
  `game_engine.cpp` material edits and the GUI material editor,
  `tools/asset_optimizer` texture pass, `benchmark_assets.py`, its lock file and
  the rendering-fidelity worker's profile check.
- Rendering: one extra texture sample per fragment for materials with occlusion;
  one more combined image sampler per material descriptor set.
- Saved scenes: semantic names change; existing saves with texture semantics are
  not loaded (no compatibility required).
- Fidelity and benchmark baselines need re-recording.
- Docs: `ASSETS.md`, `RENDERING.md`, `PERFORMANCE.md`,
  `benchmarks/BENCHMARK_ASSETS.md`, `TODO.md` (remove the occlusion item).
