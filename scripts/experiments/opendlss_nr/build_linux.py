#!/usr/bin/env python3
"""Build the standalone Vulkan runner on Linux.

Requires tools/Vulkan-Headers and tools/volk, Python 3, and glslangValidator.
The shader compiler can be selected with --glslang or GLSLANG_VALIDATOR.
"""

from __future__ import annotations

import argparse
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys


ROOT = Path(__file__).resolve().parent.parent
SCRIPT_DIR = Path(__file__).resolve().parent
ENGINE_ROOT = SCRIPT_DIR.parents[2]


def run(command: list[str]) -> None:
    print("+", shlex.join(command), flush=True)
    subprocess.run(command, cwd=ROOT, check=True)


def build_ptx(output: Path) -> None:
    generators = ROOT / "scripts" / "ptx"

    def emit(script: str, *args: object) -> None:
        run([sys.executable, str(generators / script), *(str(arg) for arg in args)])

    for k in (64, 128, 256):
        emit("mlp_e4m3.py", k, output / f"mlp_e4m3_K{k}.ptx", 3, 1, 1)
    for c in (64, 128, 256, 512):
        emit("qkv_e4m3.py", c, output / f"qkv_e4m3_K{c}.ptx", 80)
    for k in (32, 64, 128, 256, 512, 1024):
        for f in (5, 13, 4, 8, 6):
            emit("gemm2_e4m3.py", k, f, output / f"gemm2_e4m3_K{k}_f{f}.ptx")
    for c, r, shared in ((64, 4, 0), (128, 4, 0), (256, 3, 80), (256, 4, 64)):
        emit("ffn_e4m3.py", c, r, output / f"ffn_e4m3_C{c}_R{r}.ptx", shared)
        emit("ffn_e4m3.py", c, r, output / f"ffn_e4m3_C{c}_R{r}_proj.ptx", shared, 1)
    for k, f, p, stages in (
        (4096, 1, 32, 4), (1024, 0, 16, 2), (1024, 1, 8, 4), (1024, 0, 8, 4)
    ):
        emit("gemmt_e4m3.py", k, f, p, stages, output / f"gemmt_e4m3_K{k}_f{f}_p{p}_s{stages}.ptx")
    for stages, f in ((4, 4), (2, 8), (4, 8)):
        emit("reduce_e4m3.py", stages, f, output / f"reduce_e4m3_s{stages}_f{f}.ptx")
    for k, f, stages in ((1024, 6, 1), (4096, 5, 4), (1024, 8, 2), (1024, 5, 4)):
        emit("gemmv_e4m3.py", k, f, stages, output / f"gemmv_e4m3_K{k}_f{f}_s{stages}.ptx")
        emit("gemmv_e4m3.py", k, f, stages, output / f"gemmv_e4m3_K{k}_f{f}_s{stages}_m96.ptx", 4, 6, 0, 0, 0, 96)
    for padded in (64, 128, 192, 256):
        emit("global_attention_e4m3.py", padded, output / f"global_attention_e4m3_p{padded}.ptx")
    emit("global_attention_stream_e4m3.py", "normalize", output / "global_normalize_e4m3.ptx")
    emit("global_attention_stream_e4m3.py", "attention", output / "global_attention_stream_e4m3.ptx", 4)
    for k, f in ((512, 4), (512, 5), (512, 13), (256, 5), (4096, 5), (1024, 8), (1024, 5)):
        emit("gemmv_e4m3.py", k, f, 1, output / f"gemmv_e4m3_K{k}_f{f}_s1_m96.ptx", 4, 6, 0, 0, 0, 96)
    for f in (2, 66, 74, 130, 48):
        emit("block32_e4m3.py", f, output / f"block32_e4m3_f{f}.ptx")


def main() -> int:
    global ROOT
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "source_root",
        type=Path,
        help="OpenDLSS-NR source checkout",
    )
    parser.add_argument(
        "--glslang",
        default=os.environ.get("GLSLANG_VALIDATOR") or shutil.which("glslangValidator"),
        help="path to glslangValidator (default: GLSLANG_VALIDATOR or PATH)",
    )
    parser.add_argument(
        "--backend",
        nargs="?",
        const=SCRIPT_DIR / "backend.cpp",
        type=Path,
        help="build a shared engine backend from backend.cpp (optionally provide its path)",
    )
    args = parser.parse_args()
    ROOT = args.source_root.resolve()
    if not args.glslang:
        parser.error("glslangValidator not found; pass --glslang or set GLSLANG_VALIDATOR")

    vulkan_headers = ROOT / "tools" / "Vulkan-Headers" / "include"
    volk_include = ROOT / "tools" / "volk"
    volk_source = volk_include / "volk.c"
    for path in (vulkan_headers, volk_include, volk_source):
        if not path.exists():
            parser.error(f"required dependency is missing: {path}")

    shader_dir = ROOT / "build" / "shaders"
    ptx_dir = ROOT / "build" / "ptx"
    shader_dir.mkdir(parents=True, exist_ok=True)
    ptx_dir.mkdir(parents=True, exist_ok=True)
    for shader in sorted((ROOT / "shaders").glob("*.comp")):
        run([
            args.glslang,
            "-V",
            "--target-env",
            "vulkan1.3",
            f"-I{ROOT / 'shaders'}",
            str(shader),
            "-o",
            str(shader_dir / f"{shader.stem}.spv"),
        ])

    for shader in ("krisp_nr_preprocess", "krisp_nr_composite"):
        run([
            args.glslang,
            "-V",
            "--target-env",
            "vulkan1.3",
            f"-I{SCRIPT_DIR}",
            str(SCRIPT_DIR / f"{shader}.comp"),
            "-o",
            str(shader_dir / f"{shader}.spv"),
        ])

    build_ptx(ptx_dir)

    sources = sorted(
        source for source in (ROOT / "src").glob("*.cpp")
        if source.stem not in {"main", "verify"}
    ) if args.backend else sorted((ROOT / "src").glob("*.cpp"))
    if not sources:
        parser.error("no C++ sources found under src/")
    compiler = os.environ.get("CXX", "g++")
    common_command = [
        "-std=c++20",
        "-O3",
        "-DNDEBUG",
        "-DVK_ENABLE_BETA_EXTENSIONS",
        f"-I{vulkan_headers}",
        f"-I{volk_include}",
        f"-I{ROOT / 'src'}",
    ]
    if args.backend:
        backend = args.backend.resolve()
        if not backend.is_file():
            parser.error(f"backend source is missing: {backend}")
        export_map = ROOT / "build" / "krisp_nr_backend.map"
        export_map.write_text("{ global: krisp_nr_get_api; local: *; };\n", encoding="utf-8")
        run([
            compiler,
            *common_command,
            "-fvisibility=hidden",
            "-fvisibility-inlines-hidden",
            "-Wl,-Bsymbolic",
            f"-Wl,--version-script={export_map}",
            "-shared",
            "-fPIC",
            "-DVK_NO_PROTOTYPES",
            f"-I{ENGINE_ROOT / 'src' / 'graphics_engine'}",
            *(str(source) for source in sources),
            str(backend),
            str(volk_source),
            "-ldl",
            "-o",
            str(ROOT / "build" / "libkrisp_nr_backend.so"),
        ])
        print(f"built {ROOT / 'build' / 'libkrisp_nr_backend.so'}")
        return 0

    executable = ROOT / "build" / "dlss5vk"
    run([
        compiler,
        *common_command,
        *(str(source) for source in sources),
        str(volk_source),
        "-ldl",
        "-o",
        str(executable),
    ])
    print(f"built {executable}")
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except subprocess.CalledProcessError as error:
        raise SystemExit(error.returncode)
