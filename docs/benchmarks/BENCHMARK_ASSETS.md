# Performance benchmark assets

The benchmarks use pinned copies of Khronos Flight Helmet and Intel Sponza,
stored outside the repository in `build/benchmark-assets` (shared by Debug and
Release). `./run benchmarks -- performance run` prepares the cache when it is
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

Profile `engine-pbr-opaque-bc3-normal-mips-v1`, converter `krisp-benchmark-assets/4`:

- **Materials.** Flight Helmet loses its ambient-occlusion bindings, and
  `LensesMat` becomes opaque (dropping `KHR_materials_transmission` if present).
  Sponza's `light_bulb` emissive component 2 is normalised from `1.00000012` to
  `1.0`. Any other material extension, unsupported binding or sampler,
  non-triangle primitive, unexpected attribute, or alpha material fails
  preparation. Sponza's unbound `TEXCOORD_1` and all-white `COLOR_0` are left in
  place but verified.
- **Tangents.** 39 invalid source tangents parallel to their normals (37 in
  `decals_1st_floor`, two in `lamps_2ndfloor_02`, pinned in the lock file) are
  replaced by the least-aligned axis projected onto the normal plane, preserving
  handedness.
- **Textures.** The 87 source PNGs become lossy BC3/DXT5 DDS. Normal maps get
  complete chains (area-filtered, renormalised vectors, positive-Z fallback)
  compressed per level; other maps keep a base level only. Images shared between
  normal and other slots get separate variants. Derived glTF uses
  `MSFT_texture_dds` marked used and required, with no PNG fallback.
  Reading PNGs requires Pillow 11.3.0:
  `python3 -m pip install -r applications/benchmarks/performance/requirements-assets.txt`
  (only needed when deriving new assets).

`prepared.json` records the profile, converter version, source identities and
licence hashes, material changes, per-file SHA256, expected
mesh/material/texture/renderable counts, a geometry and texture memory audit,
the fixed Sponza camera views, and the helmet import scale. All of it is part of
benchmark compatibility. A cache from a recognised older profile is rebuilt from
its verified sources in a staging directory and published with the old cache
kept as a backup; unknown profiles are rejected.
