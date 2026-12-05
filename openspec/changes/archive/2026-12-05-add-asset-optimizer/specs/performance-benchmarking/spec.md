# Spec Delta

## ADDED Requirements

### Requirement: Benchmark preparation uses the asset optimiser
Benchmark asset preparation SHALL apply its pinned material recipe, then derive runtime tangents and textures with the engine's asset optimiser. It SHALL NOT use a separate encoder or pinned tangent corrections. Prepared output SHALL be byte-identical whether the optimiser comes from a Debug or a Release build.

#### Scenario: Optimiser is unavailable
- **WHEN** preparation is needed and no built asset optimiser is found for the selected build
- **THEN** preparation fails before writing to the cache and gives the build command that produces the optimiser

#### Scenario: Invalid source tangents are repaired generally
- **WHEN** Sponza is prepared from its pinned sources
- **THEN** the prepared assets contain no tangent parallel to its normal
- **AND** `prepared.json` records how many tangents were repaired per mesh

#### Scenario: Debug and Release builds agree
- **WHEN** the same pinned sources are prepared with a Debug-built and a Release-built optimiser
- **THEN** the prepared runtime files have identical hashes

## MODIFIED Requirements

### Requirement: Honest preflight and result status
Preflight SHALL check graphics availability, output writability, requested settings, and measurement capabilities without changing machine-wide power, driver, or display configuration. Reports SHALL distinguish complete, partial, invalid, and failed cases. A valid CPU-only run SHALL be partial when GPU timing is unsupported; missing samples despite supported measurement SHALL invalidate the affected metric.

#### Scenario: Debug build is used
- **WHEN** the runner measures a Debug or validation-enabled build
- **THEN** the report prominently identifies that configuration and does not compare it with an optimised validation-disabled baseline

#### Scenario: Preflight cannot start graphics
- **WHEN** no usable graphics device or window system is available
- **THEN** the run exits nonzero with a diagnostic result rather than requiring interactive recovery

### Requirement: Loading asset preparation and cache identity
Asset preparation and checksum verification SHALL finish before any loading timing begins. Loading results SHALL identify the prepared assets and cache policy, and comparisons SHALL require compatible machine, driver, build, workload, protocol, asset identity, and timing boundaries.

#### Scenario: Prepared assets are missing or present
- **WHEN** a loading run starts without its verified prepared cache
- **THEN** the runner prepares the pinned assets before worker launch and timing
- **AND** when the cache is present it verifies checksums before worker launch

#### Scenario: Previous valid PNG cache is migrated
- **WHEN** preparation finds a valid cache for a known previous profile: the PNG profile or an earlier BC3 DDS profile
- **THEN** it verifies the cached sources and builds the current-profile result in a sibling staging directory
- **AND** it retains the old cache until the complete new cache has validated
- **AND** publication preserves a backup of the old cache

#### Scenario: Cache cannot be safely migrated
- **WHEN** the current cache is corrupt or a previous cache has an unknown profile or converter
- **THEN** preparation fails closed without replacing the existing cache

#### Scenario: Cache state is reported
- **WHEN** a loading worker runs after preflight verification
- **THEN** result metadata states that the worker uses a fresh process while operating-system file-cache state is uncontrolled
- **AND** the result makes no cold-cache claim and does not attempt to flush caches

#### Scenario: Loading baseline is compatible
- **WHEN** a baseline is selected for loading results
- **THEN** the runner compares only results with matching machine, driver, build class, workload, protocol, prepared asset identity, cache policy, and timing boundaries
- **AND** it reports independent repetition medians, range, median absolute deviation, and the existing bootstrap interval when at least two repetitions exist on each side

### Requirement: GPU-ready derived benchmark textures
The benchmark SHALL identify prepared DDS texture assets by profile, converter, and exact hashes, and use only required DDS runtime images.

#### Scenario: Current DDS profile is prepared
- **WHEN** the asset preparer converts the pinned PNG inputs for the benchmark
- **THEN** it writes BC5 DDS images with complete renormalised mip chains for normal-map uses, and BC3 DDS images with complete mip chains for all other uses, using profile `engine-pbr-opaque-bc3-bc5n-mips-v1` and converter `krisp-benchmark-assets/5`
- **AND** images shared between normal and other slots get separate variants
- **AND** it preserves image dimensions, material bindings, geometry, and the original PNG source files
- **AND** runtime glTF uses a required `MSFT_texture_dds` source without a PNG fallback
- **AND** `prepared.json` records the profile, converter version, exact hashes of the derived runtime files, and the median and 95th-percentile angular error of each normal map

#### Scenario: Lossy preparation is described accurately
- **WHEN** the benchmark profile or its results are documented
- **THEN** the documentation identifies BC3 and BC5 as lossy and reports the recorded normal-map angular error
- **AND** it makes no asset-loading speed claim without profiling evidence

#### Scenario: New DDS assets are prepared offline
- **WHEN** local pinned source files are used to prepare derived DDS assets without downloading
- **THEN** preparation needs only the Python standard library and a built asset optimiser
- **AND** the optimiser is required only when deriving new runtime files, not when reusing a valid current cache
