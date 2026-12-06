# Krisp

A high-performance C++/Vulkan game engine.

# Requirements

* uv: Python project manager for the `krisp` command line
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

The `krisp` developer command line drives building, running, testing and the
engine's tools. It needs [uv](https://docs.astral.sh/uv/); every command and
subcommand explains itself with `--help`:

```bash
uv run krisp --help
uv run krisp sandbox --help
```

Install the Conan dependencies and configure a build tree once per build mode.
Dependencies are always built in Release mode and shared by the separate Debug
(`build/debug`) and Release (`build/release`) trees:

```bash
uv run krisp setup              # Debug
uv run krisp setup --release    # Release, when needed
uv run krisp setup --install-system-packages   # let Conan install system packages
```

Commands that build something reconfigure the tree when its settings are out of
date, then compile with six jobs. `krisp <application>` builds an application
and launches it from the repository root inside Conan's runtime environment.
`--debug`/`--release` go before the application's arguments, which start at
the first other argument or after `--`:

```bash
uv run krisp sandbox
uv run krisp sandbox --release
uv run krisp chess -- --help
uv run krisp build sandbox      # compile without launching
```

Conan's native file supplies compilers and dependency paths but deliberately
does not set Krisp's build type; `krisp setup` passes the Meson options. To
configure a tree manually, use:

```bash
meson setup build/debug --native-file build/debug/conan/conan_meson_native.ini --buildtype=debug -Db_ndebug=false -Dpkg_config_path="$PWD/build/debug/conan"
meson setup build/release --native-file build/release/conan/conan_meson_native.ini --buildtype=release -Db_ndebug=true -Dpkg_config_path="$PWD/build/release/conan"
```

## Testing

```bash
uv run krisp test                         # every suite
uv run krisp test krisp_tests             # selected suites
```

## Tools

```bash
uv run krisp asset-optimizer INPUT [OUTPUT]   # load-optimised copy of a model or image
uv run krisp pack-kasset INPUT OUTPUT         # package an asset as a .kasset
uv run krisp environment-map-precompute OUTPUT +X -X +Y -Y +Z -Z
uv run krisp benchmarks performance run       # see docs/benchmarks/
uv run krisp benchmarks fidelity run
```

Without `OUTPUT`, the asset optimizer writes `<stem>.optimized.<ext>` beside the
input. See [`docs/ASSETS.md`](docs/ASSETS.md#asset-optimizer) for its passes,
options and output formats.

## Documentation

Additional documentation and design notes are available in [`docs/`](docs/).
