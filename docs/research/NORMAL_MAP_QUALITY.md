# Normal-map quality: open findings

Close-up Sponza walls under grazing direct-only light (no environment cubemap)
show harsh near-black patches. Two contributors were found; no sRGB,
coordinate-conversion, or tangent-handedness defect was found in the import or
shading path.

1. **Authored normal detail under grazing light.** At ~7.5° above the surface,
   modest normal-map slopes face away from the light, and with no ambient or
   indirect term they go black. Geometric normals remove the patches entirely.
2. **Compression error in the benchmark normal maps.** With BC3, angular error
   was material-dependent: median 2.2° (95th percentile 22.9°) for
   `brickwall_01`, 19.1° (60.4°) for `arch_stone_wall_01`, and original PNG
   normals roughly halved the near-black area in the tested view
   (11.4% → 6.6%). The benchmark profile now uses BC5: 0.46° (2.8°) for
   `brickwall_01` and 2.7° (5.9°) for `arch_stone_wall_01`, measured with Z
   rebuilt from X and Y on both sides, as shading does. The BC3 measurement
   method is not recorded, so treat the comparison as indicative. The
   near-black area has not been re-measured with BC5.

## Recommendations

- Re-measure the near-black area in the tested view with the BC5 profile.
- For less harsh scenes, use environment lighting or deliberate scene lighting.
  Do not add an artificial ambient term, flip normal signs, or reduce normal
  strength globally: that would hide compression errors and alter authored
  materials.
