## MODIFIED Requirements

### Requirement: Texture pass converts images to GPU-compressed DDS
The texture pass SHALL convert PNG and JPEG material images to DDS images referenced through a used and required `MSFT_texture_dds`, each with a complete mip chain: normal maps to BC5, occlusion-only images to BC4, and all other images to BC3. Linear-data images SHALL be downsampled without colour-space conversion.

#### Scenario: Colour texture becomes BC3 with mips
- **WHEN** a base-colour PNG is converted
- **THEN** the output references a BC3 DDS with a complete mip chain and no PNG fallback

#### Scenario: Normal map becomes BC5 with renormalised mips
- **WHEN** a normal-map image is converted
- **THEN** the output references a BC5 DDS whose decoded mip texels are unit-length tangent-space normals

#### Scenario: Image shared between normal and other slots
- **GIVEN** one image referenced both as a normal map and as a base colour
- **WHEN** the texture pass runs
- **THEN** the output has separate BC5 and BC3 images for those uses

#### Scenario: Packed ORM image stays one BC3 image
- **GIVEN** one image referenced as both the occlusion and the metallic-roughness texture
- **WHEN** the texture pass runs
- **THEN** both slots reference the same linear BC3 DDS image

#### Scenario: Standalone occlusion map becomes BC4
- **GIVEN** an image referenced only as an occlusion texture
- **WHEN** the texture pass runs
- **THEN** the output references a BC4 DDS with a complete mip chain holding the source red channel
