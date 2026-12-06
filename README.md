# Krisp

A high-performance C++/Vulkan game engine.

# Requirements

* conan2: package manager `mamba: conan`
* meson: build system `install meson`
* cmake: c++ build system `install cmake`
* ninja: c++ build system `install ninja` or `install ninja-build`
* clang: c++ compiler `install clang-17` + `clang-tools-17`
* glslc: shader compiler `mamba: shaderc`
* vulkan: graphics api + sdk -> check if it's available via `vulkaninfo`
* validation layers: `install vulkan-validationlayers`
* FFmpeg development libraries: `avcodec`, `avformat`, `avutil`, and `swscale`
  (for example, Debian/Ubuntu packages `libavcodec-dev`, `libavformat-dev`,
  `libavutil-dev`, and `libswscale-dev`)

Video recording additionally requires an FFmpeg installation with the
`libx264` encoder enabled.

## Building

Install Conan dependencies before using the run helper. They are built in
Release mode and shared by the separate Debug and Release Krisp build trees:

```bash
conan install . -pr=conan_clang_profile --build=missing
# Install once for the Release tree when needed:
conan install . -pr=conan_clang_release_profile --build=missing
```

From the repository root, `./run [application] [--debug|--release] [-- application arguments...]` configures the selected build tree when needed (first use, changed build settings, or a missing application target), builds the
selected application with six jobs, then launches it from the repository root.
The defaults are `sandbox` and Debug:

```bash
./run
./run sandbox --release
./run chess --debug
```

Arguments after `--` are passed unchanged to the application, including flags and quoted values.

Conan's native file supplies compilers and dependency paths but deliberately
does not set Krisp's build type. To configure build trees manually, use:

```bash
meson setup build/debug --native-file build/debug/conan/conan_meson_native.ini --buildtype=debug -Db_ndebug=false -Dpkg_config_path="$PWD/build/debug/conan"
meson setup build/release --native-file build/release/conan/conan_meson_native.ini --buildtype=release -Db_ndebug=true -Dpkg_config_path="$PWD/build/release/conan"
```

After changing dependencies or build configuration, rerun `conan install` when
needed and reconfigure the affected tree by adding `--reconfigure` to the
corresponding `meson setup` command.

If Conan must install missing system packages during initial setup, use:

```bash
conan install . -pr=conan_clang_profile --build=missing -c tools.system.package_manager:mode=install -c tools.system.package_manager:sudo=True
```

## Testing

```bash
meson compile -C build/debug -j 6 krisp_tests
meson test -C build/debug -j 6
```

## Tools

The asset optimizer writes a load-optimised copy of a glTF, GLB, PNG or JPEG
asset. Build it in a configured Release tree and run it:

```bash
meson compile -C build/release -j 6 asset_optimizer
build/release/tools/asset_optimizer INPUT [OUTPUT]
```

Without `OUTPUT`, it writes `<stem>.optimized.<ext>` beside the input.

See [`docs/ASSETS.md`](docs/ASSETS.md#asset-optimizer) for passes, options and
output formats.

## Documentation

Additional documentation and design notes are available in [`docs/`](docs/).
