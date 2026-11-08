# Vulkan 1.4 upgrade verification

Verified on 2026-11-08 with an NVIDIA GeForce RTX 5070 Ti and Linux driver
595.99.02. Conan's Release third-party dependencies remain separate from the
Debug engine build.

## Version and runtime changes

- Headers, loader, and validation layers are pinned to Conan `1.4.357.0`.
- The instance, physical-device minimum, VMA allocator, and ImGui setup now
  target Vulkan 1.4. Dynamic rendering and synchronization2 remain explicitly
  enabled through their Vulkan 1.3 feature structure.
- `./run` activates Conan's runtime environment. A probe in that environment
  reported loader 1.4.357 and validation layer 1.4.357. The GPU exposes Vulkan
  1.4.329, which satisfies the 1.4 requirement; SDK and driver patch versions
  need not match. The driver was not changed.
- Ray tracing remains disabled. No new optional rendering features were enabled.

## Issues exposed and corrected

The KHR swapchain-maintenance selection returned a pointer to an automatic
character array. Its lifetime ended before device creation, resulting in an
empty extension name. Selection now returns the SDK's static extension-name
constant; the newer SDK also supplies the surface-maintenance name constants.

The newer validation layer reported `NonWritable` violations for material and
bone storage buffers. Their 27 rasterization shader declarations now use
`readonly`, matching their existing read-only use. No shader calculations were
changed and no storage-write device features were enabled.

## Checks and limitations

- Conan installation and Meson Debug reconfiguration succeeded. Meson resolved
  all three Vulkan packages to 1.4.357.0.
- The Debug sandbox and GPU-check executables built successfully.
- All 10 Meson test suites passed after the dependency upgrade. The focused C++
  suite was also rerun after the device and shader corrections.
- The final fidelity run produced 18 valid captures, each repeated in two fresh
  processes. All 18 were exactly repeatable, and no validation messages appeared
  in worker stderr. All 18 also matched the preceding run on this GPU exactly,
  confirming that the `readonly` correction did not change those pixels. This
  is not a comparison against a pre-upgrade executable.
- The fidelity command still returns failure: the approved environment records
  an RTX 2070 and an older kernel, so this RTX 5070 Ti environment has no approved
  baseline. Three reference captures (`reference-alpha-blend`,
  `reference-normal-tangent`, and `reference-normal-tangent-mirror`) separately
  fail because their inputs use unsupported `occlusionTexture`. Those loader
  rejections are unrelated to Vulkan version selection. No baseline was changed.
- No performance benchmark or interactive resize/minimise test was run.

Final fidelity evidence:
`/home/ereh/.local/share/krisp-engine/rendering-fidelity/run-20261107T142647Z-fa6b76fd79/`.
Its `report.html` and `run_manifest.json` retain capture results and worker logs.
