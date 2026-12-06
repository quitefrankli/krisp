# Rendering fidelity

The fidelity mode of the `benchmarks` application checks the final pixels
produced by the production Vulkan renderer on the current GPU and driver. It
compares every decoded RGBA8 channel and the image dimensions exactly. A single changed channel
fails comparison; there are no tolerances, masks, or perceptual pass criteria.
PNG compression and ancillary metadata do not affect the verdict.

## Running

From the repository root, with the normal Conan dependencies, a working Vulkan
device, Xvfb (`xvfb-run` and `xauth`), and Python 3 with Pillow installed:

```sh
uv run krisp benchmarks fidelity run --report
uv run krisp benchmarks fidelity run --case pbr-factors --report
```

`krisp` builds Debug by default; `--release` (before the fidelity command, as
in `uv run krisp benchmarks fidelity --release run`) selects a separate profile
whose baselines do not apply to Debug. Each run starts one private Xvfb display
for its workers, so no windows appear on the desktop; Vulkan still uses the
hardware GPU. Missing Xvfb dependencies fail with a diagnostic rather than
falling back to visible windows. A restricted sandbox may need GPU access.

Each selected capture runs in two fresh processes. The worker freezes a defined
scene state, captures an identified immutable snapshot after presentation
processing, and excludes UI, diagnostic quads, and performance overlays. It
waits for resources and capture completion rather than sleeping for an assumed
warm-up interval. All required variants must complete. The two captures must
match each other before baseline comparison can pass.

Prepare both pinned caches before a full run. Workers never download assets;
missing or corrupt assets fail the affected case rather than being skipped:

```sh
uv run krisp benchmarks performance prepare-assets   # Sponza
uv run krisp benchmarks fidelity prepare-assets      # imported Khronos glTF cases (needs asset_optimizer)
```

## Independent renderer references

The `reference-*` cases import official Khronos assets. Preparation keeps each
pinned source and runs it through `asset_optimizer` (see
[ASSETS.md](../ASSETS.md#asset-optimizer)) into `meshes/<name>/optimized/`.
Krisp renders the optimised copy (baked tangents, BC3/BC4/BC5 DDS with mip
chains); the independent renderers below render the sources. The lock pins the
optimised file hashes, so a changed optimiser fails preparation. After an
intentional change, refresh the hashes with `fidelity prepare-assets
--update-lock` and review the affected baselines. The cases therefore guard
against regressions in what Krisp ships rather than match the authored source
exactly. Avocado
and the textureless metallic/roughness asset use explicit uniform scene
normalizations to keep their very small source geometry beyond the runtime
camera near plane; their source geometry is unchanged. The people case contains
three separate CesiumMan instances. Its `bind` capture uses the bind pose;
`posed` samples source clip 0 at 0.25, 0.5, and 0.75 seconds. Both use the
declared camera, LDR horizon environment, floor, and shadow-casting point light.

Independent images are optional review evidence from the official Khronos glTF
Sample Renderer and Blender Cycles. Install the Khronos web package and run the
reference command:

```sh
npm install --prefix applications/rendering_fidelity/reference_web --no-audit --no-fund
uv run krisp benchmarks fidelity render-references --output /absolute/path/to/references
uv run krisp benchmarks fidelity run --references /absolute/path/to/references --report
```

Cycles requires Blender (CPU rendering); Khronos requires Node/npm and the
Python Playwright dependencies, runs headless Chrome on the GPU's OpenGL driver,
and casts no shadows. Both consume each case's declared camera, instances, poses,
lights, floor, and LDR environment; jobs have a five-minute deadline. Verifying
existing references launches neither renderer.

The reference manifest records renderer versions, asset and image hashes,
effective settings, and renderer limitations. The report shows independent
renders in a separate review-only section. They are inspection aids, never
expected output: reference errors do not change capture verdicts, and
references are never promoted as baselines.

## Cases

The initial viewport is 640 by 480. Each capture records effective camera,
exposure, material, environment, light, shadow, and scene settings along with
the fixture and prepared-asset identity.

| Case | Capture IDs | Coverage |
| --- | --- | --- |
| `colour-presentation` | `exposure_m1`, `exposure_0`, `exposure_p1` | Unlit colour/texture patches, emissive region, bright lit HDR region, exposures -1/0/+1 EV |
| `pbr-factors` | `grid` | Metallic and roughness combinations under fixed direct lighting |
| `textured-normals` | `all_maps` | Base-colour, metallic/roughness, emissive and tangent-space normal textures |
| `environment-lighting` | `ibl_roughness` | Fixed environment with diffuse/specular IBL and roughness variation |
| `point-shadows` | `shadowed`, `unshadowed` | Multiple coloured lights and fixed caster/receiver geometry, with shadow variants |
| `visibility-alpha` | `depth_sidedness_alpha` | Depth overlap, sidedness, checker alpha mask and overlapping blends |
| `hierarchy-skinning` | `bind_pose`, `animated_pose` | Nested transforms and a two-bone strip, with a fixed 0.65 radian tip rotation in the animated pose |
| `textured-environment` | `sponza_atrium` | Fixed Sponza atrium view with textured materials and multiple shadow-casting lights |
| `reference-avocado` | `default` | Imported official Avocado asset with explicit 100× scene normalization |
| `reference-metal-rough` | `default` | Imported official textured metallic/roughness sphere scene |
| `reference-metal-rough-textureless` | `default` | Imported metallic/roughness factors without textures, with explicit 1000× scene normalization |
| `reference-normal-tangent` | `default` | Front-facing normal-mapping tangent-generation test and horizon reflections |
| `reference-normal-tangent-mirror` | `default` | Front-facing mirrored tangent-space test and horizon reflections |
| `reference-alpha-blend` | `default` | Imported alpha blend and mask material test |
| `reference-negative-scale` | `default` | Imported negative-scale and winding test |
| `reference-people` | `bind`, `posed` | Three independent CesiumMan actors with fixed bind and animated poses, floor, and shadows |

Small fixtures and their procedural worker source belong to this repository
and are hashed as fixture inputs. The Sponza case uses the declared
prepared opaque PBR material profile and verified files from
`build/benchmark-assets`; it does not claim support for source material features
removed by that profile. See [BENCHMARK_ASSETS.md](BENCHMARK_ASSETS.md) for the
recipe and attribution.

## Evidence and outcomes

Runs create unique evidence directories under
`$XDG_DATA_HOME/krisp-engine/rendering-fidelity` (falling back to
`~/.local/share/krisp-engine/rendering-fidelity`). The command prints the actual
path. Evidence includes captures from both processes, worker logs/manifests,
source provenance, effective environment/settings, and `run_manifest.json`.
Independent cases continue after failures; available evidence is preserved.

| Status | Meaning |
| --- | --- |
| `pass` | Complete, repeatable, compatible captures exactly match approved images |
| `mismatch` | At least one decoded channel or dimension differs |
| `nondeterministic` | Fresh-process captures or their effective settings disagree |
| `approval-required` | Valid captures have no approved baseline |
| `incompatible` | Approved evidence cannot be compared under the current profile/content |
| `error` | Capture, prerequisite, timeout, evidence, or execution failure |

Only a run in which every requested capture passes returns success. Missing
baselines never count as passing. GPU/driver, build class, validation state,
effective settings, formats, and fixture/asset identity participate in
compatibility. Source revisions and shader changes can differ: those are the
changes the suite is intended to detect. Provenance records the revision and
dirty source identity rather than using them to force a fresh baseline.

Checkout locations are not rendering inputs. Source-tree paths in capture
settings are stored relative to that checkout; absolute declared fixture files
are identified by their filename and verified content hash. Other external
paths remain unchanged. Moving a verified fixture into a detached worktree
therefore preserves its identity without ignoring file-content changes.

`--report` creates a local HTML comparison of reference, current, and difference
images, with changed-pixel counts and bounds. Amplified differences are labelled
diagnostics. Reports include missing-image explanations and repeatability
evidence. They require no external network resources and do not change image
verdicts or baseline files. A report-writing error is separate from a recorded
image comparison result.

## Reviewing and approving baselines

Normal runs never write approved baselines under
`test/rendering_fidelity/baselines`. This directory tracks approval pointers and
content-addressed JSON manifests, including approved decoded-pixel hashes,
rendering environment, fixture settings, and source provenance. PNGs live only
in the ignored `.cache/PROFILE/SET/` subdirectory. Reports and fresh-process
captures remain outside Git as run evidence. To prepare reviewable evidence:

```sh
uv run krisp benchmarks fidelity propose /absolute/path/to/run-directory
```

This writes a baseline proposal identifying exact cases, captures, image
digests, environment/profile, and expected existing baseline set. Preparing a
proposal does not approve it. Review the report and manifest before promotion:

To approve only specific cases from a run, repeat `--case CASE_ID` on `propose`.
Every selected case must have complete, repeatable captures; a selected failure
still blocks the proposal. The selection is included in the proposal digest
and checked again during promotion. Unselected failures remain in the original
run evidence and receive no approved baseline.

```sh
uv run krisp benchmarks fidelity promote /absolute/path/to/baseline-proposal.json
```

Promotion requires an interactive confirmation of the exact proposal digest.
There is no automatic accept/update-on-failure switch. Initial baselines and
intentional appearance changes both require explicit user approval. Agents must
present the concrete evidence and obtain that approval before executing
promotion; a request to implement or test the suite is not baseline approval.
A terminal or approval-looking file cannot independently prove who approved it;
the user approval requirement is also a workflow boundary.

Candidates must be complete and repeatable, but need not match the old baseline.
Promotion rechecks evidence and the expected destination state. If candidates,
settings, or existing baselines changed after review, generate a new proposal
and obtain fresh approval. A failed promotion must not activate a partial set.
Keep old sets for recovery and review baseline changes in version control.

## Regenerating baseline images

A missing image cache is a missing prerequisite, not permission to update the
approved pixels. Regenerate from the baseline's recorded source commit:

```sh
python3 -m applications.rendering_fidelity.baseline_cache --profile PROFILE_ID
```

The tool creates a temporary detached worktree, installs the committed Conan
dependencies, builds the committed fidelity worker, and captures each approved
view twice on private Xvfb displays. Every capture must match the approved
environment, fixture/settings identity, and decoded-pixel hash before any cache
or approval pointer is published. PNG compression may differ; pixels may not.
The active source checkout is not reset or switched. GPU access and the matching
driver, platform, toolchain, and prepared fixture assets are still required;
source control alone cannot reproduce an arbitrary rendering environment.
Use `--asset-cache PATH` and `--reference-assets PATH` to supply prepared assets
when needed. Regeneration does not download reference assets automatically.

Approvals made from a dirty tree, or before commits were recorded, have no
verified source commit. After committing the intended source, bind it:

```sh
python3 -m applications.rendering_fidelity.baseline_cache \
  --profile PROFILE_ID --commit COMMIT_SHA
```

Binding a commit still requires all approved hashes and environment checks to
pass. A mismatch leaves the active baseline unchanged; it never approves newly
rendered pixels.

## Test integration

CPU tests for capture coordination, image comparison, runner failures,
promotion integrity, and reporting are part of the normal Meson tests. GPU
fidelity is explicit:

```sh
meson compile -C build/debug -j 6 benchmarks_fidelity_gpu
```

That target runs the suite and returns nonzero when graphics, assets, or
approved baselines are unavailable. Ordinary unit tests do not require those
GPU prerequisites. Exact matching checks approved displayed appearance; it
does not establish physical correctness of the first reference or validate HDR
differences that disappear when the renderer produces final RGBA8 pixels.
