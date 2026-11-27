# Experimental DLSS 5 neural rendering

The `experimental/dlss5` branch contains an opt-in, history-free rendering pass
using the recovered 310.8 network from OpenDLSS-NR. It runs after rasterization
and before Krisp's existing exposure, tone mapping, and UI composition. It is
same-resolution neural rendering; it does not implement super resolution or
frame generation.

## Run the prepared experiment

From this checkout, with the backend and model already prepared:

```bash
./run sandbox -- \
  --nr-backend "$PWD/build/experiments/opendlss_nr/upstream/build/libkrisp_nr_backend.so" \
  --nr-model "$PWD/build/experiments/opendlss_nr/model" \
  --nr-kernels "$PWD/build/experiments/opendlss_nr/upstream/build/shaders" \
  --nr-strength 0.5
```

Strength ranges from zero to one. Zero produces a pixel-preserving bypass;
changing the strength currently requires restarting. The Graphics Settings
checkbox **DLSS 5 (experimental)** switches the prepared backend on and off
without restarting. It is available only when launched with backend options.
Disabling uses the exact bypass and skips network execution, retaining its GPU
allocations so it can be re-enabled immediately. Launch without these
options to use the normal renderer and its normal device requirements.

The backend requires the cooperative-matrix, float8, CUDA-launch, and supporting
device features checked at initialization. The tested host is an RTX 5070 Ti
with Linux NVIDIA driver 595.99.02. Krisp still requires Vulkan 1.4.

## Explore the textured head in sandbox

With the downloaded head and prepared backend in this checkout:

```bash
bash scripts/experiments/opendlss_nr/run_head.sh on
# Restart with the ordinary renderer:
bash scripts/experiments/opendlss_nr/run_head.sh off
```

Drag with the middle mouse button to orbit, scroll to zoom, and use WASD
to pan the camera. Keep the pointer outside UI panels for camera input.
The Lighting panel edits the two portrait lights. Sandbox uses its usual
environment; it is not an exact recreation of the fidelity capture background.

The launcher selects the corrected, textured Lee Perry-Smith head in ignored
`build/experiments/opendlss_nr/head-assets`. The scan and color/normal maps are
by Lee Perry-Smith / Infinite Realities, [CC BY 3.0](https://creativecommons.org/licenses/by/3.0/),
from the [three.js distribution](https://github.com/mrdoob/three.js/tree/r169/examples/models/gltf/LeePerrySmith).
These downloaded assets are not tracked in Git. Their license is retained next
to the model. For another local model, sandbox accepts
`--assets ROOT --model PATH`, where PATH is relative to `ROOT/meshes`.

## Rebuild the backend

The backend is an isolated shared library. Its C interface passes raw Vulkan
handles and opaque pass ownership; its private Vulkan loader and C++ types do
not enter the engine's linkage. The library exports only `krisp_nr_get_api`.
All rendering uses Krisp's existing device and graphics queue.

Prepared source is under `build/experiments/opendlss_nr/upstream`, pinned to
`9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1`, with the local
`scripts/experiments/opendlss_nr/linux-portability.patch` applied. Its private
tool dependencies are Vulkan-Headers `v1.4.363` in `tools/Vulkan-Headers` and
volk `vulkan-sdk-1.4.357.0` in `tools/volk`. See the
[initial feasibility notes](research/DLSS5_LINUX_FEASIBILITY.md) for acquisition
and model extraction details. Model files and third-party build trees remain
ignored build data.

```bash
python3 scripts/experiments/opendlss_nr/build_linux.py \
  build/experiments/opendlss_nr/upstream --backend
```

This builds optimized backend code with assertions disabled, the upstream
GLSL/PTX kernels, and the local preprocessing/composition shaders. The normal
Meson build compiles the engine wrapper; it does not download third-party source
or package proprietary weights.

## Implementation and limits

- Scene input and output are linear RGBA16F. Exposure affects the model proxy
  and is restored before the normal presentation shader, avoiding double tone
  mapping or sRGB encoding.
- Scene descriptors and network commands are retained. Scratch buffers and the
  output image are shared across ordered graphics-queue submissions, with
  explicit memory dependencies. Counter chaining is disabled for this path.
- One Vulkan device is supported per loaded backend library. A second device
  is rejected explicitly.
- Pass resources are rebuilt on resize. Extents below 33 pixels in either
  dimension use ordinary raster presentation until resized to a supported size.
- Temporal reprojection, motion vectors, and history management are absent.
  Animated output may shimmer; these remain separate future work.
- Initial model loading and resize rebuilds can stall. No engine performance
  benchmark has been completed; see [performance notes](PERFORMANCE.md).

## Verified behavior

The Debug engine builds and its 11 test suites pass. Integrated GPU captures
verify exact bypass pixels on the material grid and at +1 EV exposure. With
strength one, the complete network changes the material-grid output and two
fresh-process captures match exactly. A textured-scene capture also completes
without standard Vulkan validation messages. An enabled run with
`VK_LAYER_VALIDATE_SYNC=1` is also clean and reproduces the same output.
Captures are retained under
`build/experiments/opendlss_nr/captures/` and do not update approved fidelity
baselines.

These checks establish the experimental rendering path, not numerical parity
with NVIDIA's runtime or production temporal quality.
