# compressed-normal-textures Specification

## Purpose

Lets materials use two-channel BC5 normal maps, which keep unit-vector
precision far better than colour block formats, and defines how the engine
loads, validates and shades them.

## Requirements

### Requirement: Engine loads BC5 DDS images
The engine SHALL load 2D BC5 DDS images, including partial mip chains, whether they are identified by a DX10 header with an unsigned-normalised BC5 format or by the legacy `ATI2` or `BC5U` FourCC. Other DX10 formats SHALL be rejected.

#### Scenario: DX10 BC5 image loads
- **WHEN** a glTF normal texture selects a DX10-header BC5 DDS image through `MSFT_texture_dds`
- **THEN** the texture loads as BC5 with every mip level the file supplies

#### Scenario: Legacy BC5 FourCC loads
- **WHEN** a normal texture selects a DDS image with the `ATI2` or `BC5U` FourCC
- **THEN** it loads as BC5

#### Scenario: Unsupported DX10 format
- **WHEN** a DDS image declares a DX10 format other than unsigned BC5 or BC3
- **THEN** import fails with an error that names the unsupported format

### Requirement: BC5 is restricted to normal maps
The engine SHALL accept a BC5 image only in a material's normal slot. A BC5 image used in any other slot SHALL fail import.

#### Scenario: BC5 base colour rejected
- **WHEN** a material uses a BC5 image as its base-colour texture
- **THEN** import fails with an error naming the material and slot

### Requirement: BC5 normal maps are sampled as linear data
BC5 textures SHALL be sampled as linear, unsigned-normalised data.

#### Scenario: BC5 texture is not colour-converted
- **WHEN** a BC5 normal map is uploaded
- **THEN** the decoded X and Y values equal the encoded values without sRGB conversion

### Requirement: Shading reconstructs normal-map Z
Shading SHALL derive the tangent-space normal from the X and Y channels of the normal map, reconstructing Z as the non-negative value that makes the vector unit-length. This SHALL hold for every normal-map format, and stored Z values SHALL be ignored.

#### Scenario: Same normals from BC5 and RGBA8
- **GIVEN** the same unit-length normal map stored as BC5 and as RGBA8
- **WHEN** both are rendered with identical geometry and lighting
- **THEN** the shading differs only by compression error

#### Scenario: XY outside the unit disc
- **WHEN** a sampled X and Y have a combined length greater than one
- **THEN** Z is zero and the normal is renormalised, producing no invalid values

### Requirement: BC5 textures persist in saved scenes
Saved scene resources SHALL record BC5 textures with their mip metadata and restore them as BC5.

#### Scenario: Scene round-trip
- **WHEN** a scene using a BC5 normal map is saved and loaded again
- **THEN** the restored texture is BC5 with the same mip levels
