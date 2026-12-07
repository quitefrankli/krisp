# OpenDLSS-NR Linux feasibility

Reproduction notes for building, acquiring and running OpenDLSS-NR on Linux.
The integrated engine pass is described in
[Experimental DLSS 5](../EXPERIMENTAL_DLSS5.md).

## Requirements

Source pinned at upstream [`9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1`](https://github.com/maanHimself/OpenDLSS-NR/tree/9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1). The network requires `VK_KHR_cooperative_matrix`, `VK_NV_cooperative_matrix2`, `VK_EXT_shader_float8`, and `VK_NV_cuda_kernel_launch`; all four are available on the RTX 5070 Ti with Linux driver 595.99.02, where context creation and full inference both run.

## Upstream behavior

- OpenDLSS-NR is a same-resolution neural renderer, not a super-resolution upscaler. The model weights are supplied separately and total 141 MiB. The upstream README documents a Windows-only build flow, while its GLSL reference path and PTX fast path are both present. See [upstream README](https://github.com/maanHimself/OpenDLSS-NR/blob/9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1/README.md#the-network), [build instructions](https://github.com/maanHimself/OpenDLSS-NR/blob/9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1/README.md#build-and-run), and [kernel inventory](https://github.com/maanHimself/OpenDLSS-NR/blob/9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1/README.md#what-is-here).
- The temporal path exists in the renderer demo, not the standalone one-frame tool. It consumes HDR color and packed per-pixel motion data, reprojects prior neural output, keeps two history images, and writes an RGBA8 result. See upstream [`demo/nr_pass.h`](https://github.com/maanHimself/OpenDLSS-NR/blob/9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1/demo/nr_pass.h#L52-L74) and [`demo/shaders/velocity_unpack.comp`](https://github.com/maanHimself/OpenDLSS-NR/blob/9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1/demo/shaders/velocity_unpack.comp).

## Remaining work

- Temporal history. Krisp does not keep sampleable depth, motion vectors, or
  previous-frame transforms, camera matrices and skeleton poses. Because the
  graphics loop is latest-wins, motion must compare against the last frame
  actually rendered, not the previous published snapshot. History reset,
  resize and animated-geometry motion need explicit design.
- Visual quality, numerical parity with NVIDIA's runtime, and frame cost in
  Krisp are unverified.

## Reproducible Linux build

The standalone runner built successfully with GCC 13.3.0 and glslangValidator
16.1.0: all 13 GLSL compute shaders compiled, PTX generation completed, and
`build/dlss5vk` linked with `-O3 -DNDEBUG`. This is a build result, not an
inference result. The upstream toolchain specifies glslang 16.6.0; numerical
parity with our compiler version remains unverified.

Preserved experiment tools:

- [`build_linux.py`](../../scripts/experiments/opendlss_nr/build_linux.py)
  translates the pinned upstream PowerShell build for Linux.
- [`linux-portability.patch`](../../scripts/experiments/opendlss_nr/linux-portability.patch)
  adds missing `<cstring>` includes and gives the nested `Chain` structure an
  explicit default constructor for GCC, preserving its default values.
- [`context_smoke.cpp`](../../scripts/experiments/opendlss_nr/context_smoke.cpp)
  exercises upstream device requirements and an empty command submission without
  weights. It does not execute neural kernels.

The experiment checkout is `/tmp/krisp-opendlss-nr` and is temporary. To reproduce
from the repository root with network access:

```bash
git clone https://github.com/maanHimself/OpenDLSS-NR.git /tmp/krisp-opendlss-nr
git -C /tmp/krisp-opendlss-nr checkout 9d08f4184bbcb9d858e2fb7a7834ec0837a9d2f1
git clone --depth 1 --branch v1.4.363 https://github.com/KhronosGroup/Vulkan-Headers.git /tmp/krisp-opendlss-nr/tools/Vulkan-Headers
git clone --depth 1 --branch vulkan-sdk-1.4.357.0 https://github.com/zeux/volk.git /tmp/krisp-opendlss-nr/tools/volk
git -C /tmp/krisp-opendlss-nr apply "$PWD/scripts/experiments/opendlss_nr/linux-portability.patch"
python3 scripts/experiments/opendlss_nr/build_linux.py /tmp/krisp-opendlss-nr
```

Compile and run the context smoke test:

```bash
g++ -std=c++20 -O3 -DNDEBUG -DVK_ENABLE_BETA_EXTENSIONS \
  -I/tmp/krisp-opendlss-nr -I/tmp/krisp-opendlss-nr/tools/Vulkan-Headers/include \
  -I/tmp/krisp-opendlss-nr/tools/volk \
  scripts/experiments/opendlss_nr/context_smoke.cpp \
  /tmp/krisp-opendlss-nr/src/vk_context.cpp \
  /tmp/krisp-opendlss-nr/tools/volk/volk.c -ldl \
  -o /tmp/krisp-opendlss-nr/context_smoke
/tmp/krisp-opendlss-nr/context_smoke
```

The GPU needs to be accessible to the process; this session required running the
probe outside the sandbox. No driver changes were needed. Krisp engine build
configuration and rendering code were not changed.

## Runtime acquisition and static extraction

The community [310.8.0 release](https://github.com/RankFTW/rhi-repo/releases/tag/dlssnr-310.8.0)
provided `nvngx_dlssnr_310.8.0.zip` (109,425,288 bytes). Its SHA-256 matched
GitHub's asset digest:
`388c0a7912e15ec911b9c9e11a692142b11fe387ddf2b637d8c358138fffb3ac`.
This is a third-party distribution, not an official NVIDIA download.

Static inspection found exactly one DLL in the archive. It is 165,840,496 bytes
and its SHA-256 matches the [published reverse-engineering reference](https://huggingface.co/inarikami/dlss5-nr-reverse-engineering):
`e16bcf15e16e13f527491cdf7845b2fe6521a738d8f7c9c721866a8496e1fc8e`.
The resource at file offset 18,129,248 is 147,695,410 bytes, with SHA-256
`836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4`,
also matching that reference. The container holds 153 named records totalling
147,683,778 payload bytes. The DLL was read as data, never executed. These
checks establish agreement with the published reference hashes; Authenticode
signature validation was not performed.

The DLL is retained locally at
`build/experiments/opendlss_nr/source/nvngx_dlssnr.dll`. This is ignored build
data; neither it nor the model weights belong in source control.

The loader accepts any number of stages; its source uses the manifest's stage
IDs and offsets rather than requiring the eleven-stage grouping described in
the upstream documentation. A single stage can therefore concatenate the
unchanged payloads, with offsets recorded in the manifest. The loader's existing
matrix re-layout code remains responsible for interpreting packed weights.

The local extractor is pinned to the verified DLL and resource hashes; it
refuses other builds and an existing output directory. Once the DLL has been
obtained, reproduce extraction with:

```bash
python3 scripts/experiments/opendlss_nr/extract_model.py \
  build/experiments/opendlss_nr/source/nvngx_dlssnr.dll \
  build/experiments/opendlss_nr/model
```

The directory passed to `--model` is
`build/experiments/opendlss_nr/model`; its manifest references the nested
`model/weights.bin` payload. No unpacked float checkpoint is produced.

The [inference smoke probe](../../scripts/experiments/opendlss_nr/inference_smoke.cpp)
uses deterministic synthetic features at 256×256 valid dimensions. It verifies
the manifest's stage hashes during loading, executes the complete graph twice,
checks for chained-wait timeouts, and requires byte-identical, finite, nonzero
network heads. This checks execution and repeatability, not visual quality,
NVIDIA numerical parity, temporal behavior, or engine integration.

Build it against the patched checkout:

```bash
g++ -std=c++20 -O3 -DNDEBUG -DVK_ENABLE_BETA_EXTENSIONS \
  -I/tmp/krisp-opendlss-nr/src \
  -I/tmp/krisp-opendlss-nr/tools/Vulkan-Headers/include \
  -I/tmp/krisp-opendlss-nr/tools/volk \
  scripts/experiments/opendlss_nr/inference_smoke.cpp \
  /tmp/krisp-opendlss-nr/src/vk_context.cpp \
  /tmp/krisp-opendlss-nr/src/nr_model.cpp \
  /tmp/krisp-opendlss-nr/src/kernels.cpp \
  /tmp/krisp-opendlss-nr/src/nr_graph.cpp \
  /tmp/krisp-opendlss-nr/src/reference.cpp \
  /tmp/krisp-opendlss-nr/tools/volk/volk.c -ldl -o /tmp/inference_smoke
/tmp/inference_smoke "$PWD/build/experiments/opendlss_nr/model" \
  /tmp/krisp-opendlss-nr/build/shaders
```

The packed stage SHA-256 is
`37a293b5b781b9351a8b4b5fbeb2ff68fbd8a84891378950812ff3b99d161116`.
The upstream `sha256Hex` emits uppercase hexadecimal and the loader compares
strings case-sensitively, so the extractor writes uppercase stage digests in the
manifest. The first load attempt exposed that textual convention; independent
Python hashing confirmed the stage bytes were correct.

## Verified inference execution

On the RTX 5070 Ti / NVIDIA 595.99.02 Linux host, the optimized (`-O3 -DNDEBUG`)
smoke probe successfully executed all 71 network blocks twice at 256×256 valid
dimensions (320×320 padded field). The 1,638,400-byte head was finite, nonzero,
and byte-identical across the two submissions. Head SHA-256:
`8AE5658104328BBBB0AB7AE96F069FFBE37784B51512B1755B41D55BED695827`.
No chained-wait timeout was reported. This run did not enable the Vulkan
validation layer; it makes no validation-clean claim.

An independent comparison also verified all 153 manifest tensor slices against
the original resource payloads byte-for-byte. No DLL code was executed; the
inference used the source-built Vulkan/PTX implementation.

The model and executable artifacts are retained in ignored build storage:

- Model root: `build/experiments/opendlss_nr/model`
- Original DLL: `build/experiments/opendlss_nr/source/nvngx_dlssnr.dll`
- Standalone runner: `build/experiments/opendlss_nr/runtime/dlss5vk`
- Smoke probe: `build/experiments/opendlss_nr/runtime/inference_smoke`
- Compiled shaders and generated PTX: under that same `runtime/` directory

Re-run the probe from the repository root with GPU access:

```bash
build/experiments/opendlss_nr/runtime/inference_smoke \
  "$PWD/build/experiments/opendlss_nr/model" \
  "$PWD/build/experiments/opendlss_nr/runtime/shaders"
```

The synthetic feature input exercises the network only; it does not establish
that a real rendered frame looks correct.
