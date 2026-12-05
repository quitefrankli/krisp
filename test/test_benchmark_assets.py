import hashlib
import json
import stat
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest.mock import patch

from applications.benchmarks.performance import benchmark_assets as assets


def _write_png_header(path: Path, width: int, height: int) -> None:
	path.write_bytes(assets.PNG_SIGNATURE + struct.pack(">I", 13) + b"IHDR" + struct.pack(">II", width, height))


def _write_dds(path: Path, width: int, height: int, *, bc5: bool = False, levels: int | None = None) -> None:
	levels = levels or max(width, height).bit_length()
	sizes = [max(1, (max(1, width >> level) + 3) // 4) * max(1, (max(1, height >> level) + 3) // 4) * 16
		for level in range(levels)]
	header = bytearray(assets.DDS_HEADER_SIZE)
	header[:4] = assets.DDS_MAGIC
	struct.pack_into("<7I", header, 4, 124, 0x81007 | (0x20000 if levels > 1 else 0), height, width, sizes[0], 0, levels)
	struct.pack_into("<II4s", header, 76, 32, 0x4, b"DX10" if bc5 else b"DXT5")
	struct.pack_into("<I", header, 108, 0x1000 | (0x400008 if levels > 1 else 0))
	if bc5:
		header += struct.pack("<5I", assets.DXGI_FORMAT_BC5_UNORM, 3, 0, 1, 0)
	path.write_bytes(bytes(header) + bytes(sum(sizes)))


def _stub_optimizer(root: Path, *, fail: bool = False) -> Path:
	"""Write an executable stand-in for asset_optimizer that copies its input and writes a report."""
	path = root / ("failing_optimizer" if fail else "stub_optimizer")
	path.write_text(f"""#!{sys.executable}
import shutil, sys
if {fail!r}:
	sys.exit("fixture failure")
source, output, _, report = sys.argv[1:5]
shutil.copyfile(source, output)
open(report, "w").write('{{"schema_version": 1, "primitives": [], "images": []}}')
""")
	path.chmod(0o755)
	return path


class BenchmarkAssetPreparationTests(unittest.TestCase):
	def test_default_cache_is_shared_under_checkout_build_directory(self):
		expected = Path(assets.__file__).resolve().parents[3] / "build" / "benchmark-assets"
		self.assertEqual(assets.default_cache_path(), expected)
		self.assertEqual(assets.build_parser().parse_args([]).default_asset_cache, expected)

	def test_source_hash_mismatch_fails_closed(self):
		with tempfile.TemporaryDirectory() as temporary:
			path = Path(temporary) / "pinned.bin"
			path.write_bytes(b"fixture")
			with self.assertRaisesRegex(assets.AssetPreparationError, "SHA256 mismatch"):
				assets._checked_source_file(path, hashlib.sha256(b"other").hexdigest(), "fixture")

	def test_asset_paths_reject_traversal_and_encoded_traversal(self):
		for path in ("../outside", "%2e%2e/outside", "/absolute/file", "folder\\file"):
			with self.subTest(path=path), self.assertRaises(assets.AssetPreparationError):
				assets._safe_relative_path(path)
		self.assertEqual(assets._safe_relative_path("textures/base.png"), Path("textures/base.png"))

	def _texture_fixture(self, root: Path) -> tuple[dict, Path, dict, Path]:
		source_gltf = root / "source" / "model.gltf"
		runtime_gltf = root / "runtime" / "model.gltf"
		source_gltf.parent.mkdir()
		runtime_gltf.parent.mkdir()
		_write_png_header(source_gltf.parent / "base.png", 8, 4)
		_write_png_header(source_gltf.parent / "normal.png", 8, 4)
		_write_dds(runtime_gltf.parent / "base.dds", 8, 4)
		_write_dds(runtime_gltf.parent / "normal.dds", 8, 4, bc5=True)
		materials = [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}, "normalTexture": {"index": 1}}]
		source = {"materials": materials, "textures": [{"source": 0}, {"source": 1}],
			"images": [{"uri": "base.png"}, {"uri": "normal.png"}]}
		runtime = {"materials": json.loads(json.dumps(materials)),
			"textures": [{"extensions": {"MSFT_texture_dds": {"source": index}}} for index in (0, 1)],
			"images": [{"uri": "base.dds", "mimeType": "image/vnd-ms.dds"},
				{"uri": "normal.dds", "mimeType": "image/vnd-ms.dds"}]}
		return source, source_gltf, runtime, runtime_gltf

	def test_texture_audit_records_bc3_and_bc5_full_chains(self):
		with tempfile.TemporaryDirectory() as temporary:
			source, source_gltf, runtime, runtime_gltf = self._texture_fixture(Path(temporary))
			metadata = {}
			assets._add_texture_memory(metadata, source, source_gltf, runtime, runtime_gltf)
			memory = metadata["texture_memory"]
			self.assertEqual([(image["format"], image["mip_levels"]) for image in memory["images"]], [("BC3", 4), ("BC5", 4)])
			# Each 8x4 chain stores 8x4, 4x2, 2x1 and 1x1 levels: 2 + 1 + 1 + 1 blocks of 16 bytes.
			self.assertEqual(memory["runtime_payload_bytes_by_format"], {"BC3": 80, "BC5": 80})
			self.assertEqual(memory["images"][1]["runtime_file_bytes"], assets.DDS_DX10_HEADER_SIZE + 80)

	def test_texture_audit_rejects_wrong_format_size_chain_or_shared_slots(self):
		for damage, message in (
			(lambda root, runtime: _write_dds(root / "normal.dds", 8, 4), "expected BC5"),
			(lambda root, runtime: _write_dds(root / "base.dds", 4, 4), "dimensions differ"),
			(lambda root, runtime: _write_dds(root / "base.dds", 8, 4, levels=1), "incomplete mip chain"),
			(lambda root, runtime: runtime["materials"][0]["normalTexture"].update(index=0), "incompatible texture slots"),
			(lambda root, runtime: runtime["materials"][0].pop("normalTexture"), "bindings differ"),
		):
			with self.subTest(message=message), tempfile.TemporaryDirectory() as temporary:
				source, source_gltf, runtime, runtime_gltf = self._texture_fixture(Path(temporary))
				damage(runtime_gltf.parent, runtime)
				with self.assertRaisesRegex(assets.AssetPreparationError, message):
					assets._add_texture_memory({}, source, source_gltf, runtime, runtime_gltf)

	def test_corrupt_dds_header_format_and_mip_chain_are_rejected(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			valid = root / "valid.dds"
			_write_dds(valid, 4, 4, bc5=True)
			original = valid.read_bytes()
			self.assertEqual(assets._dds_chain_info(valid)["format"], "BC5")
			for name, damaged in (
				("header", b"bad!" + original[4:]),
				("format", original[:84] + b"DXT1" + original[88:]),
				("dxgi", original[:128] + struct.pack("<I", 84) + original[132:]),
				("mips", original[:28] + struct.pack("<I", 4) + original[32:]),
				("cubemap", original[:112] + struct.pack("<I", 0x200) + original[116:]),
				("payload", original[:-1]),
			):
				with self.subTest(name=name):
					path = root / f"{name}.dds"
					path.write_bytes(damaged)
					with self.assertRaises(assets.AssetPreparationError):
						assets._dds_chain_info(path)

	def test_optimizer_receives_recipe_model_and_returns_its_report(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			source_gltf = root / "source" / "model.gltf"
			source_gltf.parent.mkdir()
			runtime_gltf = root / "runtime" / "model.gltf"
			model = {"asset": {"version": "2.0"}, "materials": [{"name": "recipe-adjusted"}]}
			report = assets._run_optimizer(_stub_optimizer(root), model, source_gltf, runtime_gltf)
			self.assertEqual(json.loads(runtime_gltf.read_text()), model)
			self.assertEqual(report["schema_version"], 1)
			self.assertEqual(list(source_gltf.parent.iterdir()), [], "recipe input and report are removed")
			with self.assertRaisesRegex(assets.AssetPreparationError, "exit code 1: fixture failure"):
				assets._run_optimizer(_stub_optimizer(root, fail=True), model, source_gltf, runtime_gltf)

	def test_optimizer_summary_records_mesh_repairs_and_normal_map_error(self):
		primitive = {"mesh_name": "wall", "vertices_before": 4, "vertices_after": 4, "generated_normals": False}
		summary = assets._optimizer_summary({"schema_version": 1, "primitives": [
			{**primitive, "mesh": 3, "primitive": 0, "tangents": "repaired", "repaired_tangents": 2},
			{**primitive, "mesh": 3, "primitive": 1, "tangents": "repaired", "repaired_tangents": 1},
			{**primitive, "mesh": 1, "primitive": 0, "tangents": "generated", "repaired_tangents": 0},
		], "images": [
			{"name": "image 1 (normal)", "format": "bc5", "angular_error": {"median_degrees": 1.5, "p95_degrees": 4.0}},
			{"name": "wall (color)", "format": "bc3"},
		]}, {"images": [{"name": "wall", "uri": "wall.png"}, {"uri": "wall_normal.png"}]})
		self.assertEqual(summary, {
			"repaired_tangents": 3,
			"tangent_repairs_by_mesh": [{"mesh": 3, "mesh_name": "wall", "repaired_tangents": 3}],
			"generated_tangent_primitives": 1,
			"generated_normal_primitives": 0,
			"normal_map_angular_error": [{"source_image": "wall_normal.png", "median_degrees": 1.5, "p95_degrees": 4.0}],
		})

	def test_missing_optimizer_fails_before_staging_with_build_command(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			lock = root / "assets.lock.json"
			lock.write_text(json.dumps({"schema_version": 1, "profile": assets.PROFILE}))
			missing = root / "build" / "release" / "tools" / "asset_optimizer"
			with patch.object(assets, "_copy_pinned_sources", side_effect=AssertionError("must not stage")), \
				self.assertRaisesRegex(assets.AssetPreparationError, f"meson compile -C {root / 'build' / 'release'} asset_optimizer"):
				assets.prepare_assets(root / "cache", optimizer=missing, lock_path=lock)
			self.assertEqual(sorted(path.name for path in root.iterdir()), ["assets.lock.json"])

	def test_default_optimizer_prefers_release_then_debug_build(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			release, debug = (root / "build" / mode / "tools" / "asset_optimizer" for mode in ("release", "debug"))
			with patch.object(assets, "REPOSITORY_ROOT", root):
				self.assertEqual(assets.default_optimizer_path(), release)
				debug.parent.mkdir(parents=True)
				debug.touch()
				self.assertEqual(assets.default_optimizer_path(), debug)
				release.parent.mkdir(parents=True)
				release.touch()
				self.assertEqual(assets.default_optimizer_path(), release)
				self.assertEqual(assets.build_parser().parse_args([]).optimizer, release)

	def test_sponza_zero_lights_are_removed_with_their_declarations(self):
		model = {
			"extensionsUsed": ["KHR_lights_punctual"],
			"extensions": {"KHR_lights_punctual": {"lights": [{"type": "point", "intensity": 0.0}]}},
			"nodes": [{"extensions": {"KHR_lights_punctual": {"light": 0}}}, {"mesh": 0}],
		}
		assets._validate_zero_lights(model, "fixture")
		self.assertEqual(assets._remove_zero_lights(model), 1)
		self.assertEqual(model, {"nodes": [{}, {"mesh": 0}]})

	def test_zip_index_rejects_traversal_and_symlinks(self):
		for member in ("../../outside", "linked-file"):
			with tempfile.TemporaryDirectory() as temporary:
				path = Path(temporary) / "fixture.zip"
				with zipfile.ZipFile(path, "w") as archive:
					info = zipfile.ZipInfo(member)
					if member == "linked-file":
						info.external_attr = (stat.S_IFLNK | 0o777) << 16
					archive.writestr(info, "target")
				with zipfile.ZipFile(path) as archive, self.subTest(member=member):
					with self.assertRaises(assets.AssetPreparationError):
						assets._safe_zip_index(archive)

	def test_flight_recipe_changes_only_allowed_material_fields(self):
		model = {
			"asset": {"version": "2.0"},
			"extensionsUsed": ["KHR_materials_transmission"],
			"extensionsRequired": ["KHR_materials_transmission"],
			"materials": [
				{
					"name": "LensesMat", "alphaMode": "BLEND", "occlusionTexture": {"index": 1},
					"extensions": {"KHR_materials_transmission": {"transmissionFactor": 1.0}},
					"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
				},
			],
			"textures": [{"source": 0}, {"source": 0}],
			"images": [{}],
			"meshes": [],
		}
		assets._validate_gltf_basics(model, "fixture")
		deltas = assets._apply_flight_recipe(model)
		self.assertEqual(model["materials"][0]["alphaMode"], "OPAQUE")
		self.assertNotIn("occlusionTexture", model["materials"][0])
		self.assertEqual(model["materials"][0]["pbrMetallicRoughness"]["baseColorTexture"], {"index": 0})
		self.assertNotIn("KHR_materials_transmission", model.get("extensionsUsed", []))
		self.assertNotIn("KHR_materials_transmission", model.get("extensionsRequired", []))
		self.assertEqual(deltas, {
			"removed_occlusion_bindings": 1,
			"opaque_materials": ["LensesMat"],
			"removed_transmission_extensions": 1,
		})

	def test_unknown_material_extension_is_rejected(self):
		model = {
			"asset": {"version": "2.0"}, "materials": [{
				"extensions": {"KHR_materials_pbrSpecularGlossiness": {}},
			}], "meshes": [],
		}
		with self.assertRaisesRegex(assets.AssetPreparationError, "has unsupported extensions"):
			assets._validate_gltf_basics(model, "fixture")

	def test_white_vertex_colours_must_remain_exactly_white(self):
		buffer = struct.pack("<8f", *(1.0 for _ in range(8)))
		model = {
			"accessors": [{"bufferView": 0, "componentType": 5126, "count": 2, "type": "VEC4"}],
			"bufferViews": [{"buffer": 0, "byteLength": len(buffer)}],
			"meshes": [{"primitives": [{"attributes": {"COLOR_0": 0}}]}],
		}
		self.assertEqual(assets._validate_white_vertex_colours(model, [buffer]), 2)
		changed = struct.pack("<8f", 1.0, 1.0, 0.5, 1.0, 1.0, 1.0, 1.0, 1.0)
		with self.assertRaisesRegex(assets.AssetPreparationError, "non-white"):
			assets._validate_white_vertex_colours(model, [changed])

	def test_sponza_light_bulb_emissive_roundoff_is_exactly_pinned(self):
		model = {
			"asset": {"version": "2.0"},
			"materials": [{
				"name": "light_bulb",
				"emissiveFactor": [1.0, 0.99999994, 1.00000012],
			}],
			"meshes": [],
		}
		with self.assertRaisesRegex(assets.AssetPreparationError, "invalid emissiveFactor"):
			assets._validate_gltf_basics(model, "fixture")
		assets._validate_gltf_basics(model, "fixture", allow_sponza_light_bulb_roundoff=True)
		delta = assets._normalize_sponza_light_bulb_emissive(model)
		self.assertEqual(model["materials"][0]["emissiveFactor"], [1.0, 0.99999994, 1.0])
		self.assertEqual(delta["normalized_component"], 2)
		assets._validate_gltf_basics(model, "prepared fixture")
		model["materials"][0]["emissiveFactor"][2] = 1.0000001
		with self.assertRaisesRegex(assets.AssetPreparationError, "differs from the approved source vector"):
			assets._normalize_sponza_light_bulb_emissive(model)

	def test_prepared_file_map_is_checked_against_lock_not_self_claimed(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			cache = root / "cache"
			(cache / "meshes").mkdir(parents=True)
			gltf = cache / "meshes" / "model.gltf"
			gltf.write_text("{}\n", encoding="utf-8")
			expected = hashlib.sha256(gltf.read_bytes()).hexdigest()
			lock = root / "assets.lock.json"
			lock.write_text(json.dumps({
				"schema_version": 1,
				"profile": assets.PROFILE,
				"expected": {},
				"expected_runtime_files": {"meshes/model.gltf": expected},
			}), encoding="utf-8")
			manifest = {
				"schema_version": 1,
				"profile": assets.PROFILE,
				"converter_version": assets.CONVERTER_VERSION,
				"lock_sha256": assets.sha256_file(lock),
				"assets": {
					"flight_helmet": {"gltf": "meshes/model.gltf"},
					"sponza": {"gltf": "meshes/model.gltf"},
				},
				"files": {"meshes/model.gltf": expected},
			}
			(cache / "prepared.json").write_text(json.dumps(manifest), encoding="utf-8")
			_, errors = assets.verify_prepared_cache(cache, lock_path=lock)
			self.assertEqual(errors, [])
			manifest["files"] = {"meshes/model.gltf": hashlib.sha256(b"forged").hexdigest()}
			(cache / "prepared.json").write_text(json.dumps(manifest), encoding="utf-8")
			_, errors = assets.verify_prepared_cache(cache, lock_path=lock)
			self.assertIn("prepared asset file map does not match pinned runtime file hashes", errors)

	def _legacy_cache_fixture(self, root: Path, profile: str = "engine-pbr-opaque-bc3-normal-mips-v1",
		converter: str = "krisp-benchmark-assets/4") -> tuple[Path, Path]:
		cache = root / "benchmark-assets"
		(cache / "source" / "flight_helmet").mkdir(parents=True)
		(cache / "source" / "sponza").mkdir(parents=True)
		(cache / "source" / "sponza" / "main_sponza.zip").write_bytes(b"pinned source archive")
		(cache / "user-data.txt").write_text("preserve me")
		(cache / "prepared.json").write_text(json.dumps({
			"schema_version": 1,
			"profile": profile,
			"converter_version": converter,
		}))
		lock = root / "assets.lock.json"
		lock.write_text(json.dumps({"schema_version": 1, "profile": assets.PROFILE,
			"expected": {"sponza_views": []}, "sources": {}}))
		return cache, lock

	def _mock_preparation_pipeline(self, cache: Path, lock: Path):
		def copy_sources(lock_value, stage, source_directory):
			self.assertEqual(source_directory, cache / "source")
			return stage / "source" / "flight_helmet", stage / "source" / "sponza" / "main_sponza.zip", {
				"flight_helmet": {"source_files": {}}, "sponza": {"source_files": {}}
			}
		return (
			patch.object(assets, "_copy_pinned_sources", side_effect=copy_sources),
			patch.object(assets, "_prepare_flight_helmet", return_value=({}, {"deltas": {}})),
			patch.object(assets, "_extract_sponza_inputs", return_value=(Path("source.gltf"), {}, {})),
			patch.object(assets, "_prepare_sponza", return_value=({}, {})),
			patch.object(assets, "_prepared_file_hashes", return_value={"meshes/fixture.dds": "derived-hash"}),
			patch.object(assets, "verify_prepared_cache", return_value=({}, [])),
		)

	def test_recognized_legacy_cache_is_rebuilt_from_cached_sources_and_backed_up(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			cache, lock = self._legacy_cache_fixture(root)
			self.assertTrue(assets.needs_preparation(cache))
			pipeline = self._mock_preparation_pipeline(cache, lock)
			with pipeline[0], pipeline[1], pipeline[2], pipeline[3], pipeline[4], pipeline[5]:
				assets.prepare_assets(cache, optimizer=_stub_optimizer(root), lock_path=lock)
			self.assertEqual(assets.needs_preparation(cache), False)
			manifest = json.loads((cache / "prepared.json").read_text())
			self.assertEqual(manifest["profile"], assets.PROFILE)
			self.assertEqual(manifest["converter_version"], assets.CONVERTER_VERSION)
			backups = list(root.glob(".benchmark-assets.backup-*"))
			self.assertEqual(len(backups), 1)
			self.assertEqual((backups[0] / "user-data.txt").read_text(), "preserve me")

	def test_legacy_cache_publication_failure_restores_original_cache(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			cache, lock = self._legacy_cache_fixture(root)
			pipeline = self._mock_preparation_pipeline(cache, lock)
			real_replace = assets.os.replace
			replacements = 0
			def fail_stage_publish(source, destination):
				nonlocal replacements
				replacements += 1
				if replacements == 2:
					raise OSError("fixture publish failure")
				real_replace(source, destination)
			with pipeline[0], pipeline[1], pipeline[2], pipeline[3], pipeline[4], pipeline[5], \
				patch.object(assets.os, "replace", side_effect=fail_stage_publish):
				with self.assertRaisesRegex(OSError, "fixture publish failure"):
					assets.prepare_assets(cache, optimizer=_stub_optimizer(root), lock_path=lock)
			self.assertEqual(json.loads((cache / "prepared.json").read_text())["profile"], "engine-pbr-opaque-bc3-normal-mips-v1")
			self.assertEqual((cache / "user-data.txt").read_text(), "preserve me")
			self.assertEqual(list(root.glob(".benchmark-assets.backup-*")), [])

	def test_current_cache_is_not_migrated_and_unknown_cache_identity_is_refused(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			cache = root / "current"
			cache.mkdir()
			(cache / "prepared.json").write_text(json.dumps({
				"profile": assets.PROFILE, "converter_version": assets.CONVERTER_VERSION,
			}))
			self.assertFalse(assets.needs_preparation(cache))
			unknown = root / "unknown"
			unknown.mkdir()
			(unknown / "prepared.json").write_text(json.dumps({
				"profile": "unrecognized-profile", "converter_version": "unrecognized-converter",
			}))
			with self.assertRaisesRegex(assets.AssetPreparationError, "unrecognized recipe"):
				assets.needs_preparation(unknown)

	def test_cached_source_layout_is_reused_and_revalidated_during_migration(self):
		with tempfile.TemporaryDirectory() as temporary:
			root = Path(temporary)
			sources = root / "cache-source"
			flight_file = sources / "flight_helmet" / "glTF" / "fixture.bin"
			flight_file.parent.mkdir(parents=True)
			flight_file.write_bytes(b"pinned flight input")
			archive = sources / "sponza" / "main_sponza.zip"
			archive.parent.mkdir()
			archive.write_bytes(b"pinned sponza input")
			lock = {
				"sources": {
					"flight_helmet": {"repository": "fixture", "revision": "pinned", "license": "fixture",
						"files": [{"path": "glTF/fixture.bin", "sha256": assets.sha256_file(flight_file)}]},
					"sponza": {"filename": archive.name, "sha256": assets.sha256_file(archive),
						"size_bytes": archive.stat().st_size, "url": "fixture://unused", "license": "fixture"},
				},
			}
			stage = root / "stage"
			with patch.object(assets, "_download", side_effect=AssertionError("migration must use cached pinned sources")):
				flight_root, copied_archive, source_metadata = assets._copy_pinned_sources(lock, stage, sources)
			self.assertEqual((flight_root / "glTF" / "fixture.bin").read_bytes(), flight_file.read_bytes())
			self.assertEqual(copied_archive.read_bytes(), archive.read_bytes())
			self.assertEqual(source_metadata["flight_helmet"]["source_files"]["glTF/fixture.bin"], assets.sha256_file(flight_file))


if __name__ == "__main__":
	unittest.main()
