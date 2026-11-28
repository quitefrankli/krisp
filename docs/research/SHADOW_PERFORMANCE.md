# Point-light shadow performance: open options

Measured costs are in [PERFORMANCE.md](../PERFORMANCE.md#measured-hotspots).
Shadow generation is geometry-bound: every caster goes through a geometry shader
that emits it to all six cube faces of every light, every frame. Clip-volume face
rejection shipped; resolution, radial depth, `glslc -O`, and six-invocation
geometry shaders did not help.

## Untested options

1. **Per-face caster culling or indexed per-face draws without a geometry
   shader.** Removes the six-fold amplification before vertex processing. Keep
   off-camera casters that can shadow visible surfaces: camera-frustum culling
   is not a valid shadow-caster filter.
2. **Light-range culling** of casters per light. There is none today.
3. **Shadow-map caching** for static lights and geometry, with explicit
   invalidation. Benchmark cached-static and forced-update cases separately and
   keep the uncached case as a stress test.
4. **`gl_FragDepth` radial-depth output** may limit early depth rejection;
   measured as a minor factor so far.

## Published context

There is no matched published figure for Intel New Sponza with eight 1024²
point-light cubemaps. These are order-of-magnitude context only (different
scenes, GPUs, and paths):

- [MJP, bindless deferred](https://therealmjp.github.io/posts/bindless-texturing-for-deferred-rendering-and-decals/):
  GTX 970, Crytek Sponza, 20 spotlights at 1024²: 1.04 ms total shadow-map
  rendering.
- [Finn, VCT evaluation](https://www.diva-portal.org/smash/get/diva2:1637733/FULLTEXT01.pdf):
  laptop RTX 2060, Crytek Sponza, one point light, six 1024² raster passes:
  3.3–3.6 ms.
- [Hannes, single-pass omnidirectional shadows](https://hannosprogrammingblog.blogspot.com/2015/10/):
  GTX 770, one 512² layered geometry-shader cubemap: ~8.3 ms, versus ~1.5 ms for
  dual-paraboloid. Shows how sensitive the geometry-shader path is.

Production engines avoid the full per-frame redraw: Unity HDRP offers cached
point-light shadow update modes, and UE5 Virtual Shadow Maps cache pages and
cull per page.
