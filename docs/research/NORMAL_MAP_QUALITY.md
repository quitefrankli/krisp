# Normal-map quality: open findings

Close-up Sponza walls under grazing direct-only light (no environment cubemap)
show harsh near-black patches. Two contributors were found; no sRGB,
coordinate-conversion, or tangent-handedness defect was found in the import or
shading path.

1. **Authored normal detail under grazing light.** At ~7.5° above the surface,
   modest normal-map slopes face away from the light, and with no ambient or
   indirect term they go black. Geometric normals remove the patches entirely.
2. **BC3 compression error in the benchmark asset recipe.** It is
   material-dependent: median angular error is 2.2° (95th percentile 22.9°) for
   `brickwall_01`, but 19.1° (60.4°) for `arch_stone_wall_01`. Original PNG
   normals roughly halve the near-black area in the tested view (11.4% → 6.6%).

## Recommendations

- Add an angular-error check to benchmark normal-map preparation and compare
  other encoders/formats against the PNG source. BC5 needs loader, upload, and
  shader support for Z reconstruction, plus measured memory cost.
- For less harsh scenes, use environment lighting or deliberate scene lighting.
  Do not add an artificial ambient term, flip normal signs, or reduce normal
  strength globally: that would hide compression errors and alter authored
  materials.
- Base-colour and other non-normal textures still have no generated mip chains.
