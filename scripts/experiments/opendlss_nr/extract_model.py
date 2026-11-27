#!/usr/bin/env python3
"""Extract the pinned OpenDLSS-NR weights resource from its Windows DLL."""

from __future__ import annotations

import argparse
import hashlib
import json
import mmap
import os
import re
import shutil
import struct
import sys
import tempfile
from pathlib import Path


DLL_SIZE = 165_840_496
DLL_SHA256 = "e16bcf15e16e13f527491cdf7845b2fe6521a738d8f7c9c721866a8496e1fc8e"
RESOURCE_OFFSET = 18_129_248
RESOURCE_SIZE = 147_695_410
RESOURCE_SHA256 = "836f445d06ecd2e59bb9f17b84b91c143396fd76ccda1c9dc7fe81d5edd548f4"
EXPECTED_RECORDS = 153
BLOCK_COUNT = 71
NAME_PATTERN = re.compile(r"block([0-9]+)\.layer([0-9]+)\.([A-Za-z_][A-Za-z0-9_]*)\Z")


class ExtractionError(Exception):
    """Raised when the input DLL or its resource does not match expectations."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def sha256_region(data: mmap.mmap, offset: int, length: int) -> str:
    digest = hashlib.sha256()
    end = offset + length
    for start in range(offset, end, 1024 * 1024):
        digest.update(data[start : min(start + 1024 * 1024, end)])
    return digest.hexdigest()


def parse_resource(data: mmap.mmap) -> tuple[list[dict[str, int | str]], int]:
    if RESOURCE_OFFSET + 8 > len(data):
        raise ExtractionError("weights resource header lies outside the DLL")

    total_size = struct.unpack_from("<Q", data, RESOURCE_OFFSET)[0]
    if total_size != RESOURCE_SIZE:
        raise ExtractionError(f"weights resource size is {total_size}, expected {RESOURCE_SIZE}")
    resource_end = RESOURCE_OFFSET + total_size
    if resource_end > len(data):
        raise ExtractionError("weights resource extends beyond the DLL")

    offset = RESOURCE_OFFSET + 8
    records: list[dict[str, int | str]] = []
    names: set[str] = set()
    blocks: set[int] = set()
    packed_byte_length = 0

    while offset < resource_end:
        if resource_end - offset < 8:
            raise ExtractionError("truncated tensor name length")
        name_length = struct.unpack_from("<Q", data, offset)[0]
        offset += 8
        if name_length > resource_end - offset:
            raise ExtractionError("tensor name extends beyond the weights resource")
        try:
            name = data[offset : offset + name_length].decode("utf-8")
        except UnicodeDecodeError as error:
            raise ExtractionError("tensor name is not valid UTF-8") from error
        offset += name_length
        if resource_end - offset < 8:
            raise ExtractionError(f"missing record length for {name!r}")
        outer_length = struct.unpack_from("<Q", data, offset)[0]
        offset += 8
        record_start = offset
        record_end = record_start + outer_length
        if record_end > resource_end or outer_length < 40:
            raise ExtractionError(f"invalid record bounds for {name!r}")

        inner_length, payload_length, _device = struct.unpack_from("<QQI", data, record_start)
        if inner_length != outer_length:
            raise ExtractionError(f"inner and outer record lengths differ for {name!r}")
        payload_start = record_start + 20
        tail_start = payload_start + payload_length
        if tail_start > record_end or record_end - tail_start < 16:
            raise ExtractionError(f"payload or metadata extends beyond record {name!r}")
        # The two u32 metadata fields precede rank and the u32 dimension array.
        rank = struct.unpack_from("<Q", data, tail_start + 8)[0]
        dimensions_start = tail_start + 16
        if rank > (record_end - dimensions_start) // 4:
            raise ExtractionError(f"dimension array extends beyond record {name!r}")
        if dimensions_start + rank * 4 != record_end:
            raise ExtractionError(f"unexpected trailing bytes in record {name!r}")

        match = NAME_PATTERN.fullmatch(name)
        if match is None:
            raise ExtractionError(f"tensor name does not match blockN.layerM.PARAM: {name!r}")
        if name in names:
            raise ExtractionError(f"duplicate tensor name: {name}")
        block = int(match.group(1))
        if block >= BLOCK_COUNT:
            raise ExtractionError(f"tensor block is outside 0..{BLOCK_COUNT - 1}: {name}")
        names.add(name)
        blocks.add(block)
        records.append(
            {
                "name": name,
                "block": block,
                "layer": int(match.group(2)),
                "parameter": match.group(3),
                "payload_start": payload_start,
                "byte_length": payload_length,
                "stage_offset": packed_byte_length,
            }
        )
        packed_byte_length += payload_length
        offset = record_end

    if offset != resource_end:
        raise ExtractionError("weights resource record boundary mismatch")
    if len(records) != EXPECTED_RECORDS:
        raise ExtractionError(f"found {len(records)} tensors, expected {EXPECTED_RECORDS}")
    if blocks != set(range(BLOCK_COUNT)):
        raise ExtractionError("tensor blocks do not cover exactly 0..70")
    return records, packed_byte_length


def write_output(source: mmap.mmap, records: list[dict[str, int | str]], packed_byte_length: int,
                 output: Path, stage_sha256: str) -> None:
    parent = output.parent
    if not parent.is_dir():
        raise ExtractionError(f"output parent directory does not exist: {parent}")

    temporary = Path(tempfile.mkdtemp(prefix=f".{output.name}.", dir=parent))
    try:
        model_dir = temporary / "model"
        model_dir.mkdir()
        stage_path = model_dir / "weights.bin"
        with stage_path.open("wb") as stage:
            for record in records:
                start = int(record["payload_start"])
                length = int(record["byte_length"])
                stage.write(source[start : start + length])
        if stage_path.stat().st_size != packed_byte_length:
            raise ExtractionError("written stage length does not match parsed payload total")

        manifest = {
            "totals": {"blockCount": BLOCK_COUNT},
            "stages": [
                {
                    "id": "weights",
                    "file": "weights.bin",
                    "packedByteLength": packed_byte_length,
                    "sha256": stage_sha256.upper(),
                }
            ],
            "tensors": [
                {
                    "name": record["name"],
                    "block": record["block"],
                    "layer": record["layer"],
                    "parameter": record["parameter"],
                    "stage": "weights",
                    "stageOffset": record["stage_offset"],
                    "byteLength": record["byte_length"],
                }
                for record in records
            ],
        }
        (temporary / "manifest.json").write_text(
            json.dumps(manifest, indent=2) + "\n", encoding="utf-8"
        )
        # Atomic publication prevents consumers from seeing a partial model.
        os.rename(temporary, output)
    except BaseException:
        shutil.rmtree(temporary, ignore_errors=True)
        raise


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dll", type=Path, help="pinned nvngx_dlssnr.dll input")
    parser.add_argument("output", type=Path, help="new output directory for the extracted model")
    args = parser.parse_args()

    output = args.output
    if output.exists() or output.is_symlink():
        parser.error(f"output directory must not already exist: {output}")
    if not args.dll.is_file():
        parser.error(f"input DLL is not a regular file: {args.dll}")
    if args.dll.stat().st_size != DLL_SIZE:
        parser.error(f"DLL size is {args.dll.stat().st_size}, expected {DLL_SIZE}")
    if sha256_file(args.dll) != DLL_SHA256:
        parser.error("DLL SHA-256 does not match the pinned input")

    try:
        with args.dll.open("rb") as source_file:
            with mmap.mmap(source_file.fileno(), 0, access=mmap.ACCESS_READ) as source:
                resource_sha256 = sha256_region(source, RESOURCE_OFFSET, RESOURCE_SIZE)
                if resource_sha256 != RESOURCE_SHA256:
                    raise ExtractionError("WEIGHTS_HT SHA-256 does not match the pinned resource")
                records, packed_byte_length = parse_resource(source)
                stage_digest = hashlib.sha256()
                for record in records:
                    start = int(record["payload_start"])
                    length = int(record["byte_length"])
                    stage_digest.update(source[start : start + length])
                write_output(source, records, packed_byte_length, output, stage_digest.hexdigest())
    except (OSError, ExtractionError, struct.error) as error:
        print(f"extract_model.py: error: {error}", file=sys.stderr)
        return 1

    print(f"Extracted {len(records)} tensors ({packed_byte_length} bytes) to {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
