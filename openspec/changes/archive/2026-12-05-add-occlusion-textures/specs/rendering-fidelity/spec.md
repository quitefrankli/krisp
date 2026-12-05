## ADDED Requirements

### Requirement: Render optimised reference assets
Rendering-fidelity preparation SHALL keep each pinned external reference source and derive an optimised copy with the engine's asset optimiser. Krisp workers SHALL render the optimised copy, and independent renderers SHALL render the source. The asset lock SHALL pin the optimised file hashes, and preparation SHALL fail when the optimiser output differs from them unless the maintainer explicitly records new hashes.

#### Scenario: Reference cases use optimised assets
- **WHEN** a reference case runs against a verified prepared cache
- **THEN** the worker imports the optimised glTF with baked tangents and DDS textures, and records its files as fixture inputs

#### Scenario: Independent references keep the source
- **WHEN** independent references are rendered or verified
- **THEN** they use the pinned source files, unchanged by optimisation

#### Scenario: Optimiser output drifts
- **WHEN** preparation produces optimised files whose hashes differ from the lock
- **THEN** preparation fails naming the changed files and leaves any existing cache in place

#### Scenario: Maintainer records an intentional optimiser change
- **WHEN** preparation runs with `--update-lock`
- **THEN** the lock records the new optimised hashes and the prepared cache verifies against it
