# Performance benchmark

```sh
uv run krisp benchmarks performance run                     # standard suite
uv run krisp benchmarks performance run --suite smoke
uv run krisp benchmarks performance run --suite asset-loading
uv run krisp benchmarks performance prepare-assets          # optional; run prepares when missing
```

Every suite, including `smoke`, requires optimized Release with assertions
disabled; Debug is rejected before workers launch. `krisp` builds and
selects Release automatically. To configure it manually, see the Release setup
in the [README](../../README.md#building), then
`build/release/applications/benchmarks/benchmarks performance run`.

`run` prepares the pinned Flight Helmet and Sponza cache (`build/benchmark-assets`)
when it is missing, before any worker starts; existing caches must pass
integrity checks. Pass `--source-directory DIR` for offline preparation. See
[BENCHMARK_ASSETS.md](BENCHMARK_ASSETS.md).

## Suites and workloads

Modes: **throughput** removes render sleep and requests IMMEDIATE presentation;
**paced** targets 60 Hz and prefers MAILBOX. Simulation always runs at 60 Hz with
a fixed step. Unsupported presentation modes fall back and are recorded. Driver
and compositor throttling can still limit throughput.

| Suite | Default workloads | Repetitions / warm-up / measure |
| --- | --- | --- |
| `standard` | `moving-transforms-500`, `point-shadows-500` (throughput); `textured-environment-atrium-shadows` (both modes) | 2 / 2 s / 10 s, 8 launches |
| `smoke` | `static-objects-100`, `textured-objects-1`, `textured-environment-atrium` (both modes) | 1 / 0.2 s / 0.5 s |
| `asset-loading` | `textured-objects-1` (Flight Helmet), `textured-environment-atrium` (Sponza) | 2 / — / — |

Optional `standard` workloads (both modes): `textured-environment-atrium`
(unshadowed), `-atrium-shadows-environment` (adds the default skybox and IBL),
`-atrium-shadows-4-lights`, `-atrium-shadows-8-lights`, `-corridor`, and
`-material-closeup` (all prefixed `textured-environment`). The shadowed and
multi-light atrium workloads can also be selected in `smoke`.

Multi-light variants use prefixes of one fixed eight-position list (the original
light first) and split a total intensity of 800 equally. All shadowed workloads
use 1024² cubemaps and the renderer's 16-tap PCF. Actual light definitions and
counts are recorded and participate in baseline identity, so every variant has
its own baselines.

Smoke is a lifecycle check; its measurements are not performance evidence.

`--workload CASE_ID` selects one case from the chosen suite; unknown cases and
cases belonging only to the other suite are rejected during preflight. `--interactive` with
`--workload` opens that scene once in the editor, paced at 60 Hz, without
measurement:

```sh
uv run krisp benchmarks performance run --suite standard --workload textured-environment-material-closeup --interactive
```

## Asset-loading suite

Each worker is a fresh process that exits when the application observes the
initial scene's first presentation. Preparation and checksum verification happen
before timing, so OS file-cache state is uncontrolled and results are not
cold-cache. It accepts only `--workload` and `--repetitions`. Startup limits are
120 s for Flight Helmet and 300 s for Sponza.

Reported durations (schema 2, monotonic ns): engine initialization, asset
registration (`load_asset`), instantiation (`instantiate_model`, including
decode and ECS adoption), scene setup, presentation readiness (scene end through
publication, incremental upload, first present, and game-thread observation),
asset-to-ready, and engine-to-ready. No GPU queries or frame telemetry run.

Instantiation is further split into exclusive spans that sum exactly to
`asset_instantiation_ns`: dependency reads, image decode, document processing,
mesh conversion, material construction, ECS adoption, and `other_ns`. They are
written to `instantiation_trace.jsonl` and `asset_loading.instantiation_breakdown`.
With prepared DDS textures, `image_decode_ns` measures copying compressed
payloads, not PNG decompression.

## Options and output

```text
uv run krisp benchmarks performance run [--suite standard|smoke|asset-loading]
    [--workload CASE_ID] [--baseline RUN_MANIFEST_OR_DIRECTORY]
    [--source-directory DIRECTORY] [--warmup SECONDS] [--measure SECONDS]
    [--repetitions COUNT] [--interactive]
```

Timing and repetition overrides become part of the compatibility key. Each run
creates a unique directory under `$XDG_DATA_HOME/krisp-engine/benchmarks/performance`
containing `run_manifest.json` (written atomically as workers finish),
`report.md`, and per-worker logs, metadata, and raw JSONL records. A baseline is
read-only and never promoted automatically.

Preflight failures, worker failures, invalid observations, watchdog timeouts, and
interruption return nonzero while preserving completed evidence. Advisory
regressions do not affect the exit code. Results are partial when GPU timestamps
are unsupported; missing timestamps on a device that supports them invalidate
the repetition. Workers time out 300 s (Sponza) or 120 s (others) after launch
if not ready, then get the requested warm-up and measurement, 30 s for final GPU
collection, and a 10 s shutdown margin.

## Reading results

Per repetition, reports give successful ticks, submissions, and present calls
over the measurement window, plus nearest-rank median, p95 and p99 for each
sample type (see [RUNTIME_OBSERVATION.md](../RUNTIME_OBSERVATION.md) for
boundaries). Intervals touching the window edge are excluded and counted.
Graphics active work subtracts the union of nested waits, calls, and sleeps.
Deadline output counts misses with a 1 ms tolerance, including skipped slots;
repeated and skipped snapshots are counted from successful submissions.
Present-call intervals are API cadence, not scanout.

Baseline comparison first requires exact compatibility: machine, GPU, driver,
build class, workload, protocol, effective settings (including the overlay),
asset identity, environment-lighting hash, and fingerprints of the Python
coordinator, statistics, asset validator, provenance tool, and asset lock. The
runner refuses to launch if those runtime files differ from their build-time
fingerprints. Unknown values fail closed. Source revision and SPIR-V hashes are
recorded but need not match.

For each primary metric the report shows repetition values, median, range,
MAD, absolute and relative difference, and a 10,000-resample bootstrap 95%
interval. At least two repetitions per side are required; a direction is
reported only when the interval excludes zero. There is no combined score or
regression gate, and matching metadata does not remove thermal or host-load
effects (see [PERFORMANCE.md](../PERFORMANCE.md#measuring)).

Workers enable the FPS/TPS overlay; its cost is part of measured work and the
setting participates in compatibility. They request focus once at readiness;
losing focus during measurement invalidates the result. Where the desktop steals
focus, run inside an isolated X server and keep that setup identical across
compared runs. It still uses the hardware GPU but says nothing about physical
display pacing:

```sh
xvfb-run -a uv run krisp benchmarks performance run --suite smoke
```
