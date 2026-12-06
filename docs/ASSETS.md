# Assets and resources

## Paths

`ResourcePaths` resolves engine and application resources and configuration;
application resources, configuration, and shaders take precedence over engine
defaults. `RuntimePaths` combines `app_resources`, `app_config`,
`EnginePaths engine`, and `writable_data`. Call `Config::init(app_name)` before
creating the engine for default paths, or pass custom `RuntimePaths`.

- **Engine paths** (`EnginePaths`) are compiled into the library: resources,
  shaders, default config, and precomputed environment lighting. In local and
  editable builds they point into the checkout (`resources/default`,
  `build/<mode>/shaders`, `configs/default.yaml`,
  `build/<mode>/tools/default_environment.krisp-ibl`). Packaged builds use
  `share/krisp`, or `krisp-runtime` beside the executable when development paths
  are disabled. Nothing is staged or copied. See [CONAN.md](CONAN.md).
- **Application resources** default beside the executable; bundled apps use
  `resources/<app_name>`.
- **Writable data** (saves, logs, recordings, screenshots) lives under
  `$XDG_DATA_HOME/krisp/<app_name>/`; configuration under
  `$XDG_CONFIG_HOME/<app_name>/`. `ResourcePaths::paths_for_executable`
  computes these independently of the working directory. The configuration
  directory also holds per-user workspace state: `imgui.ini` (dock layout and
  panel visibility) and `window.yaml` (restored window position, size and
  maximised state). Runs that set an explicit window width or height neither
  read nor write `window.yaml`; deleting either file restores the defaults.

Resource names are resource-relative and must not contain `..`. A bare filename
uses the split layout: models under `meshes/`, images under `textures/`,
packages under `kassets/`. A category prefix (`animations/motion.glb`) selects
the directory explicitly.

## Asset registry

Each engine session owns an `AssetRegistry` holding registered names and lazy
CPU decode caches. Filesystem paths are used only to register (or restore) a
source; afterwards callers use returned typed descriptors or explicit aliases.

```cpp
auto assets = engine.assets().load_asset("meshes/scene.glb");
const auto assembly = AssetRegistry::default_assembly(assets);
auto model = engine.assets().instantiate_model(ecs, assembly);
```

- **Loose sources** (glTF/GLB documents and images) need no names.
  `AssetLoadOptions::exports` optionally aliases selected document parts;
  `AssetLoadOptions::name` aliases a loose image. `describe_source` enumerates
  selectors. `contains(name)` reports explicit aliases only.
- **`.kasset` packages** require an authored name for every importable part,
  including dependency images.
- **Repeated registration** of a source with the same options returns its
  existing exports without rereading; different aliases or options are rejected
  until the source is unloaded. Names are unique within a registry.
- **Lazy by default.** `AssetLoadOptions::eager` decodes at registration
  instead. Neither mode creates GPU resources: acquired or instantiated
  resources are adopted into engine stores, and graphics uploads them when used.
- **Selectors are source indices**, not runtime IDs. A mesh selects
  scene/node/primitive; an assembly selects a scene; a skeleton selects a skin;
  an animation selects a clip and the skins its channels target.
- **Lifetime.** The registry survives ECS resets; entities and skeletal state do
  not, so instantiate again after a reset. `unload_asset(source)` drops names
  and cache ownership; acquired handles keep shared payloads alive.

Decoding a document (fastgltf) caches the parsed asset with every buffer and
encoded image resident, plus meshopt-decoded copies of compressed buffer views
(`EXT_meshopt_compression`, `KHR_meshopt_compression`); quantized attributes
(`KHR_mesh_quantization`) are dequantized when read. Selecting one primitive
therefore retains the full document's CPU data. Images are decoded into pixels
only when a texture is first built from them. Decoded meshes and materials are immutable and adopted by shared
ownership without copying. Texture handles are per source image *and* semantic,
which is how texels are read: `COLOR` (sRGB: base colour, emissive), `LINEAR`
(metallic-roughness, occlusion) or `NORMAL`. A packed occlusion-roughness-metallic
image is therefore one texture. Slots that read one image the same way share
one texture; different semantics share the decoded source.

The registry records alias choices and importer settings in one immutable
registration descriptor, shared by provenance records and saved in scenes (see
[SERIALIZATION.md](SERIALIZATION.md)). GUI texture previews acquire handles on
the game side; graphics never accesses the registry.

## Kasset packages

`.kasset` is a read-only container for existing formats (glTF/GLB, images, and
their dependencies). It defines no new mesh, material, scene, or ECS format.

Layout: a 24-byte little-endian header (`KASSET\0\0`, `uint32` version `1`,
`uint32` flags `0`, `uint64` index length), a UTF-8 JSON index, then
uncompressed payloads at absolute offsets. Unknown flags are rejected.

```json
{
  "files": [
    {"path": "model/scene.glb", "offset": 512, "size": 4096}
  ],
  "exports": [
    {"name": "scene.assembly", "kind": "assembly", "file": "model/scene.glb",
     "selector": {"scene": 0}},
    {"name": "scene.material.0", "kind": "material", "file": "model/scene.glb",
     "selector": {"material": 0}}
  ]
}
```

Member paths are canonical, slash-separated, and relative. Dependencies resolve
only inside the package: absolute paths, network URIs, and escaping paths are
rejected, with no loose-file fallback. Members may be shared between documents.
Nested packages and compression are unsupported.

Pack with `tools/pack_kasset.py`:

```sh
python3 tools/pack_kasset.py SOURCE.gltf OUTPUT.kasset   # single source, generated names
python3 tools/pack_kasset.py RECIPE.json OUTPUT.kasset   # custom names / multiple sources
```

Direct inputs may be glTF, GLB, PNG, JPEG, or DDS. Generated names are
`<stem>.<kind>.<indices>[.<authored name>]`, e.g. `asset.assembly.0`,
`asset.material.0.Steel`, `asset.texture`. A recipe uses the index shape above
with `{"path", "source"}` file entries (sources relative to the recipe) and must
export every importable part. The packer gathers external buffer and image
dependencies, writes deterministic output, and replaces the target only on
success. Its checks run as the `pack_kasset` Meson test.

## Asset optimizer

`tools/asset_optimizer` writes a load-optimised copy of a source asset, doing
offline the preparation work the loader would otherwise repeat on every load. It
never modifies the source and replaces the output only on success. Package the
result with `pack_kasset.py` if needed.

```sh
build/<mode>/tools/asset_optimizer INPUT [OUTPUT] [--only PASS[,PASS...]] [--report PATH] [--quiet]
```

Inputs are glTF, GLB, PNG or JPEG. A `.glb` output embeds everything; a `.gltf`
output writes `<stem>.bin` and `<stem>_image<N>.<ext>` beside the document; an
image becomes a `.dds`. Without OUTPUT it writes `<stem>.optimized.<ext>` beside
the input, keeping a model's extension and using `.dds` for an image. Exit
status is 0 on success, 1 on a processing error and 2 on a usage error. All applicable passes run by default:

- **`tangents`** first replaces zero-length or non-finite authored normals
  (with a warning) by the area-weighted normal of their triangles, or, where
  those cancel out as on back-to-back duplicate triangles, by their first
  triangle's normal. It then keeps valid authored tangents, repairs invalid
  ones in place, and generates missing ones for normal-mapped primitives with
  the loader's own MikkTSpace path, so baked and runtime tangents are bit-identical. Generation
  splits vertices and remaps every attribute; primitives with morph targets are
  rejected.
- **`textures`** converts PNG/JPEG images to DDS with complete mip chains: base
  colour and emissive to BC3 (sRGB-aware downsampling), metallic-roughness to
  BC3 (linear), normal maps to BC5 (renormalised). Occlusion packed into a
  metallic-roughness image keeps that one linear BC3 image; occlusion-only
  images become BC4 (red channel, linear). An image used in several roles gets
  one variant per role. Textures reference the DDS through
  `MSFT_texture_dds`, marked required, and the PNG/JPEG sources are dropped.

Meshopt-compressed views are written uncompressed; documents using any other
extension than `KHR_mesh_quantization` or `MSFT_texture_dds` are rejected,
because the writer would drop them. Re-optimising an output changes nothing.
The report lists tangent results and vertex counts per primitive, and format,
mip count and BC5 angular error (median and 95th percentile) per image;
`--report` writes it as JSON (`schema_version` 1). Warnings about input defects
the optimizer worked around go to stderr, even with `--quiet`, and to the
report's `warnings`. Debug and Release builds
produce byte-identical output. Tests run as the `asset_optimizer` Meson test.

## glTF models

Models must be `.gltf` or `.glb` (`.glb` preferred). An assembly selects one
scene (default: the document's default scene, else scene 0) and returns one mesh
group per mesh node. Embedded animations are ignored by assembly decoding. Import
converts glTF's right-handed basis to Krisp's left-handed one, including
winding, transforms, skins, and animation; UVs and pixels keep glTF orientation.

Unsupported features reachable from the selected scene fail import with a
specific error; unused unsupported parts warn (error in strict mode, which
promotes all loader warnings).

**Geometry.** `POSITION` is required, with matching attribute counts. Missing
normals are generated unless generation is disabled. Strips and fans are
triangulated; other modes are rejected. Textured primitives need `TEXCOORD_0`.
Normal mapping needs tangents: valid float `TANGENT` data is kept, otherwise
MikkTSpace generates them; invalid authored tangents are rejected.

**Materials.** Core metallic-roughness with glTF defaults for all factors,
`alphaMode`, `alphaCutoff` (0.5), and `doubleSided`; maps: `baseColorTexture`,
`metallicRoughnessTexture`, `normalTexture`, `emissiveTexture`, and
`occlusionTexture` with `strength` (in [0, 1]). See
[RENDERING.md](RENDERING.md) for shading behaviour. Rejected: non-zero `texCoord`, and all material/texture extensions except
`MSFT_texture_dds` (including `KHR_materials_emissive_strength`).

**Images.** PNG or JPEG via URI, data URI, or GLB buffer view, decoded to RGBA8.
`MSFT_texture_dds` may select a 2D BC3, BC4 or BC5 DDS image; it must be in
`extensionsUsed`, and a PNG/JPEG fallback is required unless it is also in
`extensionsRequired`. Accepted DDS headers: legacy `DXT5` (BC3), `ATI1` and
`BC4U` (BC4), `ATI2` and `BC5U` (BC5), and DX10 `BC3_UNORM`, `BC3_UNORM_SRGB`
(both BC3; colour space follows the slot), `BC4_UNORM` and `BC5_UNORM`. Other
formats, cubemaps, volumes, and arrays are rejected, naming the format. BC4 is
accepted only as an occlusion map and BC5 only as a normal map; elsewhere import
fails naming the material and slot. Standalone textures resolve from
`textures/` under the same rules.

**Mipmaps.** DDS files keep their supplied (possibly partial) chain. PNG/JPEG
images loaded with the `NORMAL` semantic get a full CPU-generated chain: vectors
are read as shading reads them (X and Y, Z rebuilt), area-filtered and
renormalised, with a positive-Z fallback when they cancel. All other decoded
images are single-level.

**Samplers.** Linear texel filtering only; repeat or clamp-to-edge, identical on
both axes. `LINEAR`, `LINEAR_MIPMAP_NEAREST`, and `LINEAR_MIPMAP_LINEAR`
minification (default when omitted). Nearest filtering and mirrored or
mixed-axis addressing are rejected.

## Skinning

A mesh node is skinned when it references a non-empty skin. Inverse-bind
matrices must be float `MAT4`, one per joint. Skinned primitives need `JOINTS_0`
and `WEIGHTS_0` (four influences; extra sets are rejected).

Instantiation creates skeletal state and returns its `SkeletonID`; the caller
binds it to each renderable attachment, and several attachments may share one.
Passing a target `SkeletonID` reuses an existing rig for additional skinned
meshes: the source skin must have the same named hierarchy and inverse-bind
poses, and `JOINTS_0` is remapped if joint order differs. Attach such meshes to
the same object and skeleton.

## Animations

An animation export selects a clip and a skin compatible with the target
skeleton: same joint count, unique non-empty names, and the same named parent
hierarchy (order may differ; non-joint helper nodes are ignored). Translation,
rotation, and scale channels support linear, step, and cubic-spline
interpolation. Channels outside the skin are ignored; clips without usable
channels are skipped, and loading fails if none remain.

Tracks map by joint name only. Bind poses, bone lengths, and proportions are not
compared, and there is no retargeting.
