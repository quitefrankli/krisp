# Scene serialization

`GameEngine::save_scene` stores each save as a directory:

```text
<saves>/<name>/
  scene.yaml
  mesh_<id>.dat
  texture_<id>.dat
```

`scene.yaml` holds engine, render settings (currently exposure), camera, object,
ECS, and resource metadata. The game scene and ECS are the source of truth;
graphics state is rebuilt on load. The schema is unversioned during early
development: saves must match the current schema and older saves are
unsupported.

## Resources

Resources are classified by `ImportedResourceProvenance`. Each ECS owns a
`ResourceProvenance` registry (`ecs.provenance()`) recording the stable source
identity of every external resource it adopted, so separate ECS instances never
see each other's identities. Resetting the scene replaces the registry.

- **Imported** resources store references, never payloads.
  `resources.asset_sources` lists each source once (`id`, `path`, optional
  `registration` descriptor holding aliases, package export names, and importer
  settings); each mesh, material, skeleton, animation, and texture record points
  to it by `source_id` and keeps its own package `member` and selector. The
  registry must agree with the saved descriptor before selectors are restored.
  Texture identity is source image plus semantic (`color`, `linear` or
  `normal`); the sampler (address mode and mip mode) belongs to the material
  slot.
- **Imported-material edits** are sparse overrides against the source glTF
  material. Only changed factor, normal-scale, or texture-slot fields are
  stored, so other fields follow source updates. Each texture slot is
  inherited, replaced, or explicitly cleared. The material editor applies an
  override to the selected renderable only; Clear stores the cleared state.
  Texture edits are rejected when the mesh lacks required UVs or tangents.
- **Generated** resources (no provenance) store meshes and texture payloads
  once as `.dat` files; PBR materials are written inline (glTF-native factors,
  optional base-colour, metallic-roughness, normal and emissive texture
  references, `normal_scale`, emissive factor, alpha and double-sided policy).
  Texture payloads keep their mip levels and sRGB/linear semantic.

Mesh files contain a magic value, format version, vertex layout, counts,
little-endian vertex fields, and `uint32` indices. Texture files contain the raw
payload described by their YAML dimensions, format, semantic, and mip sizes.
Resource files must be direct `.dat` children of the save directory.

The skybox renderable and its six face references are scene data; derived IBL
images are rebuilt by graphics and never saved.

Implementation: [`scene_resources.cpp`](../src/serialization/scene_resources.cpp),
[`resource_provenance.hpp`](../src/serialization/resource_provenance.hpp).

## Identity and ownership

`ObjectID`s persist. `RenderableID`s and `SkeletonID`s are reissued on load,
because graphics may already have observed the old identities; saved-to-runtime
maps resolve skeleton bindings, animations, bone attachments, and equipment.

Objects hold grouping metadata. ECS systems own transforms, physics bodies
(mesh shapes reference saved meshes), renderable attachments, skeletons, animations, and equipment. Skinned
renderables must reference a skeleton; non-skinned ones must not. Renderables
store `shading_mode` (lit/unlit) and `casts_shadow` independently; unlit
renderables never cast at runtime. Transient editor state is omitted.

Applications implement `IApplication::serialize_scene` / `deserialize_scene` for
gameplay state, storing object references as `ObjectID`s (display names are
editable labels). `deserialize_scene` runs after engine/ECS restoration; then
`on_scene_loaded` refreshes transient input and UI state.

## Save and load

Saving writes to a staging directory (`scene.yaml.tmp` renamed to
`scene.yaml`), then atomically exchanges it with the previous save, restoring
the previous directory on failure where possible. Saving does not change the
live scene: a persistent transform whose parent is transient (such as an object
held by the editor gizmo) is stored relative to its nearest persistent ancestor.

Loading first reads the engine, render and camera state, then restores the whole
scene into a dry-run ECS (`ECS::make_scene_dry_run`) that shares the asset
registry and holds copies of the transient transformations. Only when that
succeeds does it reset the scene and restore it for real:

1. imports each referenced model once and rebuilds generated resources;
2. restores objects and ECS systems in dependency order;
3. remaps renderable and skeleton relationships to fresh runtime IDs;
4. restores engine/camera state and publishes the next render snapshot.

Malformed YAML, unsafe paths, corrupt binary data, missing sources or package
members, invalid relationships, unknown enum values, object IDs that collide
with transient engine objects, and unsupported types raise `SerializationError`
before the current scene is touched. Application scene state is restored last
and cannot be checked in advance; a failure there leaves the engine scene
loaded without it.

## Physics state

Persistent rigid bodies save their definition, enabled/active state, linear and
angular velocity, and pair-specific contact restitution. Bodies are rebuilt from
restored entity transforms before application state. Transient bodies are
excluded.

**Static triangle meshes** (shape tag `3`) store `vertices` (maps of `x`, `y`,
`z`) and `indices` (`uint32` triangle triplets), body-local, counter-clockwise,
single-sided. Only static bodies accept them. ECS visual scale is not applied;
supply collision geometry at the required scale. Empty meshes, incomplete
triplets, invalid indices, non-finite vertices, and degenerate triangles are
rejected. Load re-cooks the Jolt shape and preserves existing physics state if
restoration fails.

**Virtual capsule controllers** save their definition and motion state. The
entity transform is the feet position; dimensions are engine units and the
maximum slope is in radians. A controller owns its inner kinematic body and
cannot share an entity with a rigid body. Restore stages controllers in the
replacement world before installing it; vertical velocity survives a mid-air
restore, and support contacts are recomputed rather than saved.

Controller movement is planar in the Y-up basis. A launch applies positive
upward speed only while supported, and is rejected until support returns. The
standard character support maps Space to a grounded jump in normal mode; jump
speed comes from `PlayerDefinition`.

## Extending the format

`Serializer` builds mapping and sequence views over one YAML document;
`Deserializer` validates node kinds and numeric ranges and reports paths such as
`$.ecs.renderable_system[3]`. Common math types live in
`serialization_helpers.hpp`.

Serialize new state in its owning ECS subsystem and keep dependency order in
`ECS::serialize`/`deserialize`. Give imported resources stable provenance rather
than persisting runtime IDs. Add the lowest-level round-trip or rejection test
that demonstrates the behaviour.
