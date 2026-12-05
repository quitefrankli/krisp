# material-occlusion Specification

## Purpose

Imports, stores and shades ambient-occlusion textures so that glTF materials
with occlusion render as authored, including occlusion packed with
metallic-roughness data and standalone single-channel occlusion maps.

## Requirements

### Requirement: glTF occlusion textures are imported
The engine SHALL import a glTF material's `occlusionTexture` with its `strength`
(default 1.0) instead of rejecting it. A non-finite strength, or one outside
[0, 1], SHALL fail import naming the material. The occlusion texture SHALL follow
the same image, sampler and texture-coordinate rules as the other material
textures.

#### Scenario: Packed ORM material imports
- **GIVEN** a material whose `occlusionTexture` and `metallicRoughnessTexture` reference the same image
- **WHEN** the model is imported
- **THEN** import succeeds and the material has both occlusion and metallic-roughness textures

#### Scenario: Strength is preserved
- **WHEN** a material declares `occlusionTexture` with strength 0.25
- **THEN** the imported material reports an occlusion strength of 0.25

#### Scenario: Invalid strength is rejected
- **WHEN** a material declares an occlusion strength of 1.5
- **THEN** import fails with an error naming the material and the occlusion strength

### Requirement: Occlusion attenuates only image-based lighting
Shading SHALL read occlusion from the red channel of the occlusion texture and
SHALL scale both the diffuse and specular image-based lighting terms by
`1 + strength * (occlusion - 1)`. Direct point-light contributions and emissive
light SHALL NOT be affected. Materials without an occlusion texture SHALL render
exactly as before.

#### Scenario: Fully occluded texel under environment light
- **GIVEN** a material with strength 1.0 whose occlusion texture is 0 in the red channel
- **WHEN** it is lit only by environment lighting
- **THEN** it receives no image-based light and shows only its emissive term

#### Scenario: Direct light ignores occlusion
- **GIVEN** a material whose occlusion texture is 0 in the red channel
- **WHEN** it is lit only by a point light, with environment lighting off
- **THEN** it renders the same as without the occlusion texture

#### Scenario: Strength zero disables occlusion
- **WHEN** a material has an occlusion texture with strength 0
- **THEN** it renders the same as without the occlusion texture

### Requirement: Packed occlusion shares GPU resources
An image bound both as occlusion and as metallic-roughness SHALL be decoded and
uploaded once. More generally, one source image used in several material slots
that read it the same way (sRGB colour, linear data, or normal map) SHALL share
one texture resource.

#### Scenario: ORM image uploaded once
- **GIVEN** a material whose occlusion and metallic-roughness textures reference the same image
- **WHEN** the material is rendered
- **THEN** exactly one GPU image exists for that source image

#### Scenario: Base colour and emissive share an image
- **GIVEN** a material whose base-colour and emissive textures reference the same image
- **WHEN** the material is rendered
- **THEN** exactly one GPU image exists for that source image

### Requirement: Engine loads BC4 occlusion maps
The engine SHALL load 2D BC4 DDS images with legacy `ATI1` or `BC4U` headers or a
DX10 `BC4_UNORM` header, keeping the supplied mip chain and sampling them as
linear data. BC4 SHALL be accepted only as an occlusion texture; a BC4 image in
any other slot SHALL fail import naming the material and slot.

#### Scenario: BC4 occlusion map loads
- **WHEN** a material's occlusion texture selects a BC4 DDS through `MSFT_texture_dds`
- **THEN** import succeeds and the occlusion texture keeps its mip chain

#### Scenario: BC4 base colour is rejected
- **WHEN** a material's base-colour texture selects a BC4 DDS
- **THEN** import fails naming the material and the base-colour slot

### Requirement: Occlusion persists in saved scenes
Saved scenes SHALL record a material's occlusion texture and strength, and BC4
texture data SHALL round-trip with its mip chain.

#### Scenario: Scene round trip keeps occlusion
- **GIVEN** a scene containing a material with an occlusion texture and strength 0.5
- **WHEN** the scene is saved and loaded
- **THEN** the loaded material has the same occlusion texture and strength 0.5
