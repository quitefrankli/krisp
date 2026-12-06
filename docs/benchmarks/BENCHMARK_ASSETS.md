# Performance benchmark assets

The benchmarks use pinned copies of Khronos Flight Helmet and Intel Sponza,
stored outside the repository in `build/benchmark-assets` (shared by Debug and
Release). `uv run krisp benchmarks performance run` prepares the cache when it is
missing; `prepare-assets` (or `python3 applications/benchmarks/performance/benchmark_assets.py`)
does so explicitly.

Preparation downloads sources only when needed, verifies each pinned SHA256,
extracts only the Sponza files the base glTF references, validates models and
textures, writes derived glTF, and atomically publishes an immutable cache with
`prepared.json`. A valid cache is reused; a damaged cache or one prepared
against an unknown lock fails closed. Runs verify prepared checksums before
launching workers and never download during measurement.

**Offline sources:** place the Khronos files under `SOURCE_DIR/FlightHelmet/`
(paths listed in `applications/benchmarks/performance/assets.lock.json`) and
Intel's archive at `SOURCE_DIR/main_sponza.zip`, then pass
`--source-directory SOURCE_DIR`. ZIP entries are checked for traversal,
duplicates, encryption, and symlinks.

**Licences:** Flight Helmet (KhronosGroup/glTF-Sample-Models
`d7a3cc8e51d7c573771ae77a57f16b0662a905c6`, PNG glTF variant) is CC0 1.0, donated
by Microsoft. Intel Sponza Base Scene is CC BY 4.0. READMEs, licence files, and
original archives are retained in the cache; URLs, revisions, and hashes are in
the lock file.

## Preparation recipe

Profile `engine-pbr-opaque-orm-bc3-bc5n-mips-v1`, converter `krisp-benchmark-assets/6`.
`benchmark_assets.py` applies the material recipe and writes a staged glTF; the
engine's `asset_optimizer` (see [ASSETS.md](../ASSETS.md#asset-optimizer))
then derives the runtime tangents and textures, one run per model.

- **Materials.** Flight Helmet keeps its six ambient-occlusion bindings, which
  share its occlusion-roughness-metallic images; `LensesMat` becomes opaque (dropping `KHR_materials_transmission` if present).
  Sponza's `light_bulb` emissive component 2 is normalised from `1.00000012` to
  `1.0`. Any other material extension, unsupported binding or sampler,
  non-triangle primitive, unexpected attribute, or alpha material fails
  preparation. Sponza's unbound `TEXCOORD_1` and all-white `COLOR_0` are left in
  place but verified.
- **Tangents.** The optimiser repairs every invalid source tangent. For the
  pinned Sponza that is 39 tangents parallel to their normals (37 in
  `decals_1st_floor`, two in `lamps_2ndfloor_02`), each replaced by the
  orthogonalised tangent or a perpendicular axis, preserving handedness.
  `prepared.json` records the repair count per mesh.
- **Textures.** The 87 source PNGs become lossy DDS with complete mip chains:
  normal maps BC5 (renormalised vectors), base colour BC3 (sRGB-aware
  downsampling), metallic-roughness BC3 (linear, also sampled for packed
  occlusion; no source has a standalone occlusion map, so no BC4 is written).
  Images shared between normal
  and other slots get separate variants. Derived glTF uses `MSFT_texture_dds`
  marked used and required, with no PNG fallback. `prepared.json` records each
  normal map's BC5 angular error against its PNG source (Z rebuilt from X and Y,
  as shading does); across the 28 normal maps the median is at most 3.2° and
  the 95th percentile at most 7.3°.
- **Tools.** Preparation needs only the Python standard library and a built
  `asset_optimizer` (the runner passes the one from its own build; direct use
  takes `--optimizer`, defaulting to the Release then the Debug build). Debug
  and Release optimisers produce identical files. Neither is needed to reuse a
  valid cache.

`prepared.json` records the profile, converter version, source identities and
licence hashes, material changes, per-file SHA256, expected
mesh/material/texture/renderable counts, a geometry and texture memory audit,
the fixed Sponza camera views, and the helmet import scale. All of it is part of
benchmark compatibility. A cache from a recognised older profile is rebuilt from
its verified sources in a staging directory and published with the old cache
kept as a backup; unknown profiles are rejected.
