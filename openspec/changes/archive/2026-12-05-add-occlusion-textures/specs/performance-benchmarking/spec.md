## MODIFIED Requirements

### Requirement: Explicit material compatibility profiles
Prepared assets SHALL preserve intended geometry and supported base-colour, normal, metallic/roughness, occlusion and emissive textures. Any material adaptation SHALL be explicit, versioned and included in result identity. Unsupported features outside the preparation recipe SHALL fail preparation. Reports SHALL identify the derived profile rather than claim full source-material fidelity.

#### Scenario: Flight Helmet requires unsupported materials
- **WHEN** its pinned source contains transmission or alpha-blended materials unsupported by the profile
- **THEN** a documented opaque PBR profile records the removed bindings and material changes while retaining geometry, supported texture maps and occlusion bindings
- **AND** the importer is not permitted to silently discard features during benchmark loading

#### Scenario: Pinned Sponza emissive rounding is normalised
- **WHEN** the pinned Sponza light_bulb material has emissiveFactor [1.0, 0.99999994, 1.00000012]
- **THEN** preparation changes only the last component to 1.0 and records that exact adjustment
- **AND** the original source is preserved and any other out-of-range material value fails preparation

### Requirement: GPU-ready derived benchmark textures
The benchmark SHALL identify prepared DDS texture assets by profile, converter, and exact hashes, and use only required DDS runtime images.

#### Scenario: Current DDS profile is prepared
- **WHEN** the asset preparer converts the pinned PNG inputs for the benchmark
- **THEN** it writes BC5 DDS images with complete renormalised mip chains for normal-map uses, BC4 DDS images for occlusion-only uses, and BC3 DDS images with complete mip chains for all other uses, including packed occlusion-roughness-metallic images, using profile `engine-pbr-opaque-orm-bc3-bc5n-mips-v1` and converter `krisp-benchmark-assets/6`
- **AND** images shared between normal and other slots get separate variants
- **AND** it preserves image dimensions, material bindings, geometry, and the original PNG source files
- **AND** runtime glTF uses a required `MSFT_texture_dds` source without a PNG fallback
- **AND** `prepared.json` records the profile, converter version, exact hashes of the derived runtime files, and the median and 95th-percentile angular error of each normal map

#### Scenario: Lossy preparation is described accurately
- **WHEN** the benchmark profile or its results are documented
- **THEN** the documentation identifies BC3, BC4 and BC5 as lossy and reports the recorded normal-map angular error
- **AND** it makes no asset-loading speed claim without profiling evidence

#### Scenario: New DDS assets are prepared offline
- **WHEN** local pinned source files are used to prepare derived DDS assets without downloading
- **THEN** preparation needs only the Python standard library and a built asset optimiser
- **AND** the optimiser is required only when deriving new runtime files, not when reusing a valid current cache
