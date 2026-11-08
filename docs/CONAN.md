# Building Krisp with Conan

Krisp can be built as the static library package `krisp/0.1.0`. Apps consume it
with Conan 2 and Meson. The package contains headers, static libraries, and
runtime data under `share/krisp`; FFmpeg and Vulkan drivers remain system
requirements.

## Develop the engine with an editable package

Conan editable mode maps `krisp/0.1.0` to this checkout, so engine edits do
not require new cached packages:

```sh
conan editable add /path/to/krisp
cd /path/to/krisp
conan install . -pr conan_clang_profile --build=missing --no-remote
meson setup build/debug --reconfigure \
  --native-file build/debug/conan/conan_meson_native.ini \
  --buildtype=debug -Db_ndebug=false -Dpkg_config_path="$PWD/build/debug/conan"
meson compile -C build/debug -j 6 sandbox
```

Editable builds use the engine's compiled source/build paths directly; they do
not stage resources into a runtime directory. The default engine paths point to
`resources/default`, `build/<mode>/shaders`, `configs/default.yaml`, and
`build/<mode>/tools/default_environment.krisp-ibl` in the checkout. Reinstall
and reconfigure the engine when dependency metadata changes. Editable
registration applies to this package reference in the active Conan home.

The package exports the pkg-config variables `krisp_resources`,
`krisp_shaders`, `krisp_default_config`, and `krisp_environment_lighting`.
They expose the engine resource locations for inspection and explicit path
overrides. In a packaged install, they point into `share/krisp`; editable
installs point into the checkout's source/build tree. With development paths
disabled, a packaged library's default runtime lookup is `krisp-runtime` beside
the executable. Set explicit engine paths when a consumer uses another layout.

Remove the editable mapping with
`conan editable remove --refs=krisp/0.1.0` when a cached package is required.
Application setup and integration instructions belong in consumer repositories.

## Select Release without changing the editable mapping

Use `conan_clang_release_profile` for both the engine and its consumer when
selecting Release. This profile includes the Debug profile and overrides the
root and `krisp/*` build types; third-party dependencies remain Release:

```sh
conan install . -pr conan_clang_release_profile --build=missing --no-remote
meson setup build/release --native-file build/release/conan/conan_meson_native.ini \
  --buildtype=release -Db_ndebug=true -Dpkg_config_path="$PWD/build/release/conan"
meson compile -C build/release -j 6 krisp_libs third_party_libs
```

Debug and Release reuse the checkout's existing `build/debug` and
`build/release` directories respectively. Conan generators live in each tree's
`conan` directory, so installing one mode cannot overwrite the other mode's
metadata. Conan editable mode supplies paths only: build the selected engine
targets explicitly before linking a consumer. No cached engine package or
resource staging is needed. Source resources are shared directly; generated
shaders and lighting currently belong to their respective build trees.

For cached Release checkpoints, use the Release profile for the host in the
`conan create` command below. Resource loading always uses optimization level 3
in either mode, retaining Debug symbols and assertions in Debug builds.

## Create a checkpoint package

Build an intentional checkpoint when another developer needs an immutable
package. Package builds default to Debug and exclude the bundled app and tests:

```sh
conan create . -pr:h conan_clang_profile -pr:b conan_clang_profile \
  -o '&:build_applications=False' -o '&:build_tests=False' \
  --build=missing --no-remote
```

Consumers use the same `krisp/0.1.0` reference; Conan resolves it from the
editable checkout during co-development and from the cache when no editable is
registered. Create a new package only for a deliberate checkpoint. The package
version stays at `0.1.0` during this initial migration; record the source Git
revision alongside each checkpoint rather than assigning a version per edit.
For reproducible distribution, pin the checkpoint's Conan recipe/package
revisions in a consumer lockfile. Editable development intentionally follows the
working checkout instead.

## Dependencies and platform notes

Debug commands use the root `conan_clang_profile`. It selects Debug for
the root project and `krisp/*`, and Release for other dependencies. In
particular, Conan dependencies remain Release while Meson compiles the Krisp
checkout as Debug using the explicit setup command above. Meson's
`--buildtype=debug -Db_ndebug=false` options own the compiler configuration for
that checkout.

FFmpeg libraries (`avcodec`, `avformat`, `avutil`, and `swscale`) must be
installed by the system. Linux `dl` and `pthread` are linked by the package.
Vulkan headers, loader, and validation layers are pinned together at
`1.4.357.0` as Conan dependencies. The engine targets Vulkan 1.4; the host
driver must expose at least Vulkan 1.4, but need not match the SDK patch version.
The `./run` launcher activates Conan's runtime environment so the packaged
loader and validation-layer manifests take precedence over system copies.
For direct executable launches, source `build/debug/conan/conanrun.sh` first
(or the corresponding Release script).
GPU allocations use `vulkan-memory-allocator/3.3.0`, with its implementation
compiled once into the engine library.

The examples use `--no-remote` to reuse cached dependencies. Omit it when setting
up a machine that needs to download dependencies. Engine package builds
support Debug and Release on Linux with their respective profiles; the AVX2/SSE feature flags
match the existing Jolt build and are exported to consumers.

When migrating an existing Meson tree, pass `--reconfigure --clearcache` and
set `pkg_config_path` explicitly as above. Meson retains native-file settings
from its initial setup; the explicit path switches dependency discovery to the
mode-specific metadata without wiping compiled outputs.

## Verify editable metadata

After registering this checkout and caching the dependencies, run:

```sh
python3 test/test_conan_editable.py -q
```

This explicit integration check uses isolated temporary generator directories.
It verifies both profiles, editable selection, Release third-party dependencies,
library and resource paths, and the Debug macro. It never builds packages,
downloads dependencies, or changes the editable registration.
