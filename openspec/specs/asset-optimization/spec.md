# asset-optimization Specification

## Purpose

Converts source assets offline into load-optimised copies the engine can import
without runtime preparation work, through independent passes that can grow to
cover more features and asset kinds.

## Requirements

### Requirement: Optimiser writes a separate optimised copy
The optimiser SHALL read one source asset and write the optimised result to a separate output path. It SHALL never modify the source, and SHALL replace the output only after the whole optimisation succeeds.

#### Scenario: Source is left untouched
- **WHEN** a glTF or GLB model is optimised to a different output path
- **THEN** the source files are byte-identical afterwards and the output exists

#### Scenario: Failure leaves no partial output
- **GIVEN** an existing file at the output path
- **WHEN** optimisation fails part-way
- **THEN** the existing output file is unchanged and the optimiser exits with a non-zero status and an error message

### Requirement: Supported input and output kinds
The optimiser SHALL accept glTF, GLB, PNG and JPEG inputs. A GLB output SHALL embed all buffers and images. A glTF output SHALL write its buffers and images as files beside the document. An image input SHALL produce a DDS output.

#### Scenario: GLB output is self-contained
- **WHEN** a glTF model with external buffers and images is optimised to a `.glb` path
- **THEN** the output is a single GLB with no external URIs

#### Scenario: Standalone image is converted
- **WHEN** a PNG image is optimised to a `.dds` path
- **THEN** the output is a DDS image the engine loads as a standalone texture

#### Scenario: Unsupported input is rejected
- **WHEN** the input has an unsupported file type
- **THEN** the optimiser fails without writing output and names the unsupported type

### Requirement: Passes are selectable
The optimiser SHALL run every pass that applies to the input kind by default, and SHALL allow the user to restrict the run to named passes. A named pass that does not exist SHALL be rejected.

#### Scenario: Only the tangent pass runs
- **WHEN** a model is optimised with only the tangents pass selected
- **THEN** its tangents are written and its images keep their source encoding

#### Scenario: Unknown pass name
- **WHEN** an unknown pass name is requested
- **THEN** the optimiser fails before reading the input and lists the available passes

### Requirement: Tangent pass bakes valid tangents
For each normal-mapped primitive, the tangent pass SHALL keep valid authored tangents, generate missing ones, and repair invalid ones. It SHALL produce the same tangents the engine generates at load time for the same input, splitting vertices where needed while preserving all other vertex attributes.

#### Scenario: Missing tangents are generated
- **GIVEN** a normal-mapped primitive without TANGENT data
- **WHEN** the tangent pass runs
- **THEN** the output primitive has a TANGENT attribute and the engine loads it without generating tangents

#### Scenario: Tangents parallel to the normal are repaired
- **GIVEN** a primitive with tangents parallel to their normals
- **WHEN** the tangent pass runs
- **THEN** every output tangent is unit-length, orthogonal to its normal, and keeps its handedness

#### Scenario: Attributes follow vertex splits
- **GIVEN** a primitive with colours, UVs, joints and weights
- **WHEN** tangent generation splits vertices
- **THEN** every split vertex carries the same values for those attributes as its source vertex, and the rendered triangles are unchanged

#### Scenario: Morph targets are rejected
- **WHEN** a primitive that needs tangent generation has morph targets
- **THEN** the optimiser fails and names the primitive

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

### Requirement: Texture pass reports normal-map error
For every normal map it converts, the texture pass SHALL report the median and 95th-percentile angular error between the source normals and the decoded compressed base level.

#### Scenario: Error report printed
- **WHEN** a model with a normal map is optimised
- **THEN** the output report lists that image with its median and 95th-percentile angular error in degrees

### Requirement: Optimisation is idempotent
Optimising an already-optimised asset SHALL produce an equivalent asset. Valid tangents and existing DDS images SHALL pass through unchanged.

#### Scenario: Second run changes nothing
- **WHEN** the output of an optimisation is optimised again
- **THEN** its tangents and DDS image bytes are identical to the first output

### Requirement: Output is accepted by the engine
The optimiser SHALL fail rather than write an output the engine would reject, and every successful output SHALL import with the engine's resource loader.

#### Scenario: Optimised model loads
- **WHEN** a supported model is optimised
- **THEN** the engine imports the output without errors, and without generating tangents or decoding PNG or JPEG images
