# Future rendering reference candidates

The fidelity suite already includes the Khronos reference assets (Avocado,
MetalRoughSpheres, normal/tangent tests, AlphaBlendModeTest, NegativeScaleTest,
CesiumMan); see [RENDERING_FIDELITY.md](../benchmarks/RENDERING_FIDELITY.md).
These remain candidates once Krisp gains the required features. Independent
renders are review evidence only; they never replace exact approved baselines.

| Candidate | Use | Blocker |
| --- | --- | --- |
| [glTF Asset Generator](https://github.com/KhronosGroup/glTF-Asset-Generator) (`Material_MetallicRoughness` cases 00, 02–06, 08–10; `Material_AlphaMask`, `Material_DoubleSided`, `Node_NegativeScale`) | Narrow importer/feature matrix | None; pick individual cases. MIT code; check per-asset notices |
| [Flight Helmet](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/FlightHelmet/README.md) (CC0) | Rich material close-ups | References must use the same prepared profile (AO removed, opaque lenses, BC3) |
| [Cornell Box data](https://bowers.cornell.edu/computer-graphics/data) | Measured physical lighting | Needs area lights and interreflection; reuse terms unverified |
| [ORCA Bistro](https://developer.nvidia.com/orca/amazon-lumberyard-bistro) (CC BY 4.0) or [PBRT `bistro/`](https://github.com/mmp/pbrt-v4-scenes) | Detailed interior/exterior scene | FBX/Falcor conversion, lighting and scale matching |
| [Blender Classroom](https://www.blender.org/download/demo-files/) (CC0) | Interior Cycles scene with native setup | glTF export audit; interior GI beyond point lights + IBL |

Notes:

- [DamagedHelmet](https://github.com/KhronosGroup/glTF-Sample-Assets/blob/main/Models/DamagedHelmet/README.md)
  includes CC BY-NC 4.0 material; it is not an unrestricted alternative.
- Khronos Sponza (Cryengine Limited License) is a different asset from the
  Intel Sponza used by the benchmarks.
- Before adding a case, pin asset, renderer, and environment revisions, and
  resolve camera, world scale, light units, environment orientation and range,
  colour spaces, exposure, tone mapping, and antialiasing. Krisp's LDR-derived
  IBL cannot reproduce an HDR-lit public image.
