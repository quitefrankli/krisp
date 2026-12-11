# Rendering

Rasterized output only; ray tracing is unsupported. Asset-side material import
rules are in [ASSETS.md](ASSETS.md); performance costs are in
[PERFORMANCE.md](PERFORMANCE.md).

## Colour pipeline

Scene geometry, transparency, overlays, and particles render in linear HDR
(RGBA16F, multisampled, resolved to one sample). Material shaders output
unclamped scene-linear colour. The presentation pass applies manual exposure in
EV stops, then an ACES-inspired fitted curve (Stephen Hill's fit, as popularised
by Krzysztof Narkowicz), and writes sRGB to the swap-chain image. Editor GUI is
composed afterwards, so exposure does not affect it.

This is **ACES-inspired tone mapping**, not ACES compliance: there are no ACES
input/output transforms or ACES working space.

Exposure is scene-authored (`render_settings` in saves). `0 EV` is neutral; the
editor allows `-10` to `+10 EV` in `0.1` steps.

## Lit shading

Lit renderables use the glTF metallic-roughness BRDF (GGX with correlated Smith
visibility), summing:

- **Direct light** from up to eight point lights, with inverse-square
  attenuation. Lights that are disabled, zero-intensity, or black are skipped. A
  light contributes only when both the base surface normal and the normal-mapped
  shading normal face it; this stops normal maps admitting light through the
  back of a surface. The BRDF uses the shading normal; shadow bias uses the base
  normal.
- **Image-based light** from the active skybox: diffuse irradiance, a
  roughness-prefiltered specular cubemap, and a split-sum BRDF LUT. There is no
  constant ambient term. A scene without an environment cubemap gets black IBL.
  Ambient occlusion scales both IBL terms by `1 + strength * (occlusion - 1)`;
  it never affects direct or emitted light, as glTF specifies.
- **Emission**, which is self-illumination only: it does not light other
  objects and has no bloom.

Textures modulate their factors: base colour (sRGB), metallic-roughness (linear,
roughness in G, metallic in B), tangent-space normal (linear), emissive
(sRGB), and occlusion (linear, R; often the same image as metallic-roughness). Normal maps of every format supply only X and Y (R and G); Z is rebuilt
as `sqrt(max(1 - dot(xy, xy), 0))` and the result normalised, so stored Z is
ignored. `scale` then applies to XY. Missing maps bind shared neutral images and are
skipped by flags. Factor-only and textured meshes use separate pipelines, so
factor-only meshes keep a compact vertex layout.

Alpha modes are `OPAQUE`, `MASK` (discard below cutoff), and `BLEND`
(straight-alpha source-over, sorted back-to-front per renderable, not per
triangle). Double-sided materials disable culling and flip the shading normal on
back faces.

## Point-light shadows

Each enabled shadow-casting light with nonzero radiance gets a slot in a
per-swap-chain-image cube array (six 1024² `D32_SFLOAT` faces per light). The
shadow pass renders every eligible caster into all six faces through a geometry
shader, excluding the light's own object. Triangles entirely outside a face's
clip volume are rejected before emission. `MASK` materials cast cutout shadows;
`BLEND` and unlit renderables do not cast.

Lit fragments filter shadowed contributions with 16-tap Poisson PCF using
receiver-plane depth correction. Full occlusion removes that light's direct
contribution only; environment light is never shadowed.

Cube-array capacity grows to the next power of two when needed and is retained
until shutdown. Before shadows are first needed a frame binds a 1×1 placeholder.
The Graphics Settings `Shadows` checkbox (or `GameEngine::set_shadows_enabled()`)
disables all shadow rendering and sampling while preserving per-light
`casts_shadow` settings.

## Unlit rendering

An unlit renderable shows its base-colour factor × optional base-colour texture
and opacity. It ignores lights, metallic-roughness, normal maps, and shadows,
and never casts. Output is still scene-linear, so exposure and tone mapping
apply. Shading policy (`Lit`/`Unlit`) is independent of pass modifiers such as
selection stencil and wireframe; both are part of pipeline identity.

Editor helpers (gizmos, physics-shape and camera helpers, light handles) are always
unlit. Gizmos render on top; light handles are depth tested. The global
**Unlit Base Color** debug mode applies unlit shading to all scene geometry.

## Environment lighting

`GameEngine::spawn_cubemap()` loads six single-level RGBA8 faces in `right`,
`left`, `top`, `bottom`, `front`, `back` order (`+X`…`-Z`). Exactly one active
cubemap provides environment lighting. The engine-default skybox ships with a
precomputed `.krisp-ibl` asset, built by a Meson target and validated against
the decoded faces and processor settings at load. Other cubemaps are processed
synchronously on the CPU. The default skybox is LDR, so derived lighting never
exceeds linear `[0, 1]` radiance.

## Base-colour overlays

The Material Editor, or `GameEngine::composite_renderable_base_color()`, appends
texture overlays to a PBR base-colour texture on a mesh with UVs. Each overlay
has a UV centre, scale, rotation, linear RGB tint, and opacity. A recipe is an
immutable flat stack of at most 64 layers including the base; appending creates
a new recipe.

The compositor renders premultiplied source-over in linear colour into a
single-mip sRGB texture at the base texture's size, once, when the material
first becomes live. The base sampler is kept; other material properties are
unchanged; overlay alpha feeds masked and blended alpha. Replacing or clearing
the base texture removes the stack. Saves retain recipes and source references.

## Visual verification

The [rendering fidelity suite](benchmarks/RENDERING_FIDELITY.md) is the visual
reference. It compares exact pixels against approved baselines.
