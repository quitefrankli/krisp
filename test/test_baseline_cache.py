import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest import mock

from PIL import Image

from applications.rendering_fidelity import baseline_cache, fidelity_runner


def _approved_pixels() -> str:
	return fidelity_runner.pixel_sha256((2, 2), bytes((1, 2, 3, 255)) * 4)


def _repository(path: Path) -> str:
	path.mkdir()
	subprocess.run(["git", "init", "-q", str(path)], check=True)
	subprocess.run(["git", "-C", str(path), "config", "user.email", "test@example.invalid"], check=True)
	subprocess.run(["git", "-C", str(path), "config", "user.name", "Test"], check=True)
	(path / "source.txt").write_text("committed source\n", encoding="utf-8")
	subprocess.run(["git", "-C", str(path), "add", "source.txt"], check=True)
	subprocess.run(["git", "-C", str(path), "commit", "-qm", "source"], check=True)
	return subprocess.run(["git", "-C", str(path), "rev-parse", "HEAD"], check=True,
		stdout=subprocess.PIPE, text=True).stdout.strip()


def _approved(root: Path, reference_commit: str | None = None) -> tuple[str, Path, dict]:
	profile = "profile-1"
	baseline_root = root / "baselines"
	set_dir = baseline_root / profile / "sets" / "old-set"
	set_dir.mkdir(parents=True)
	manifest = {
		"profile_id": profile,
		"environment": {"build_class": "debug", "device": "neutral-gpu"},
		"approval": {"approved_utc": "old", "proposal_digest": "approval-id"},
		"captures": [{
			"case_id": "neutral-case", "capture_id": "frame", "image": "frame.png",
			"pixel_sha256": _approved_pixels(), "file_sha256": "old-file-digest",
			"effective_settings": {"mode": "fixed"}, "case_version": 1,
			"fixture_hashes": {"fixture.json": "fixture-digest"},
			"compatibility": {"environment": {"build_class": "debug", "device": "neutral-gpu"},
				"effective_settings": {"mode": "fixed"}, "case_version": 1,
				"fixture_hashes": {"fixture.json": "fixture-digest"}},
		}],
	}
	if reference_commit is not None:
		manifest["reference_commit"] = reference_commit
	set_digest = fidelity_runner.digest_json(manifest)
	set_dir.rmdir()
	set_dir = set_dir.parent / set_digest
	set_dir.mkdir()
	(set_dir / "manifest.json").write_text(json.dumps(manifest), encoding="utf-8")
	profile_dir = baseline_root / profile
	(profile_dir / "approved.json").write_text(json.dumps({"set_digest": set_digest, "manifest_sha256": set_digest}), encoding="utf-8")
	return profile, baseline_root, manifest


class BaselineCacheTests(unittest.TestCase):
	def setUp(self) -> None:
		self.temporary = tempfile.TemporaryDirectory()
		self.root = Path(self.temporary.name)
		self.addCleanup(self.temporary.cleanup)

	def test_missing_reference_commit_fails_actionably_without_touching_cache(self) -> None:
		profile, baseline_root, _ = _approved(self.root)
		cache = baseline_root / ".cache" / profile / "preserve-me"
		cache.mkdir(parents=True)
		(cache / "frame.png").write_bytes(b"existing")
		with self.assertRaisesRegex(ValueError, "dirty source is not committed.*--commit"):
			baseline_cache.regenerate(profile, source_root=self.root, baseline_root=baseline_root)
		self.assertEqual((cache / "frame.png").read_bytes(), b"existing")

	def test_tampered_approved_manifest_is_rejected(self) -> None:
		profile, baseline_root, _ = _approved(self.root, "deadbeef")
		manifest_path = next((baseline_root / profile / "sets").glob("*/manifest.json"))
		manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
		manifest["captures"][0]["pixel_sha256"] = "tampered"
		manifest_path.write_text(json.dumps(manifest), encoding="utf-8")
		with self.assertRaisesRegex(ValueError, "corrupt-baseline"):
			baseline_cache.regenerate(profile, source_root=self.root, baseline_root=baseline_root)

	def test_unresolvable_explicit_commit_is_rejected(self) -> None:
		profile, baseline_root, _ = _approved(self.root)
		repo = self.root / "repo"
		_repository(repo)
		with self.assertRaisesRegex(ValueError, "does not resolve to a commit"):
			baseline_cache.regenerate(profile, commit="not-a-commit", source_root=repo,
				baseline_root=baseline_root)

	def test_capture_failure_preserves_approved_pointer_and_existing_cache(self) -> None:
		repo = self.root / "repo"
		commit = _repository(repo)
		profile, baseline_root, _ = _approved(self.root, commit)
		pointer_path = baseline_root / profile / "approved.json"
		old_pointer = pointer_path.read_bytes()
		set_digest = json.loads(old_pointer)["set_digest"]
		cache = baseline_root / ".cache" / profile / set_digest
		cache.mkdir(parents=True)
		(cache / "frame.png").write_bytes(b"preserve")
		def fail_capture(*_args):
			raise ValueError("simulated rendering failure")
		with self.assertRaisesRegex(ValueError, "simulated rendering failure"):
			baseline_cache.regenerate(profile, source_root=repo, baseline_root=baseline_root,
				build=lambda *_args: self.root / "fake" / "sandbox", capture=fail_capture)
		self.assertEqual(pointer_path.read_bytes(), old_pointer)
		self.assertEqual((cache / "frame.png").read_bytes(), b"preserve")

	def test_success_reuses_approved_pixels_and_records_source_metadata(self) -> None:
		repo = self.root / "repo"
		commit = _repository(repo)
		profile, baseline_root, approved_manifest = _approved(self.root)
		def build(_worktree: Path, _build_class: str) -> Path:
			return self.root / "fake" / "build" / "debug" / "applications" / "benchmarks" / "benchmarks"
		def capture(_executable: Path, _worktree: Path, _build_dir: Path, _case_id: str,
				capture_id: str, output: Path, _repetition: int, _assets, _reference_assets) -> dict:
			output.mkdir(parents=True)
			image_path = output / f"{capture_id}.png"
			Image.new("RGBA", (2, 2), (1, 2, 3, 255)).save(image_path)
			worker_manifest = {"environment": {"build_class": "debug", "device": "neutral-gpu", "source_revision": commit},
				"effective_settings": {"mode": "fixed"}, "case_version": 1,
				"fixture_hashes": {"fixture.json": "fixture-digest"}, "_decoded_pixel_sha256": _approved_pixels()}
			return {"manifest": worker_manifest, "image_path": image_path}
		new_digest = baseline_cache.regenerate(profile, commit=commit, source_root=repo,
			baseline_root=baseline_root, build=build, capture=capture)
		pointer = json.loads((baseline_root / profile / "approved.json").read_text(encoding="utf-8"))
		self.assertEqual(pointer["set_digest"], new_digest)
		new_manifest = json.loads((baseline_root / profile / "sets" / new_digest / "manifest.json").read_text(encoding="utf-8"))
		self.assertEqual(new_manifest["reference_commit"], commit)
		self.assertEqual(new_manifest["previous_set_digest"], fidelity_runner.digest_json(approved_manifest))
		self.assertEqual(new_manifest["approval"], approved_manifest["approval"])
		self.assertEqual(new_manifest["captures"][0]["pixel_sha256"], _approved_pixels())
		cache = baseline_root / ".cache" / profile / new_digest
		self.assertTrue((cache / "frame.png").is_file())
		self.assertEqual(baseline_cache.regenerate(profile, source_root=repo,
			baseline_root=baseline_root, build=lambda *_args: self.fail("valid cache should be reused")), new_digest)
		shutil.rmtree(cache)
		restored_digest = baseline_cache.regenerate(profile, source_root=repo,
			baseline_root=baseline_root, build=build, capture=capture)
		self.assertEqual(restored_digest, new_digest)
		self.assertEqual(json.loads((baseline_root / profile / "approved.json").read_text(encoding="utf-8"))["set_digest"], new_digest)
		self.assertTrue((cache / "frame.png").is_file())

	def test_build_uses_benchmarks_executable_and_compiles_required_targets(self) -> None:
		commands = []
		with mock.patch.object(baseline_cache, "_run", side_effect=lambda command, **_kwargs: commands.append(command)):
			executable = baseline_cache._build(self.root, "debug")
		self.assertEqual(executable, self.root / "build" / "debug" / "applications" / "benchmarks" / "benchmarks")
		self.assertEqual(commands[-1][-2:], ["sandbox", "benchmarks"])

	def test_capture_uses_ordered_virtual_display_environment_and_asset_flags(self) -> None:
		observed = {}
		with mock.patch.object(baseline_cache.shutil, "which", return_value="/usr/bin/xvfb-run"), \
			mock.patch.object(baseline_cache.runner, "_run_worker", side_effect=lambda command, *_args: observed.setdefault("command", command)), \
			mock.patch.object(baseline_cache.runner, "_worker_evidence", return_value=({"ok": True}, self.root / "frame.png", None)):
			conan = self.root / "build" / "debug" / "conan"
			conan.mkdir(parents=True)
			(conan / "conanrun.sh").write_text(":\n", encoding="utf-8")
			assets = self.root / "assets"
			baseline_cache._capture(self.root / "benchmarks", self.root, self.root / "build" / "debug",
				"reference-neutral", "frame", self.root / "out", 1, assets, assets)
		command = observed["command"]
		self.assertEqual(command[:4], ["env", "-u", "WAYLAND_DISPLAY", "KRISP_FIDELITY_VIRTUAL_DISPLAY=1"])
		self.assertIn("--reference-assets", command)

	def test_cache_match_rejects_wrong_image_dimensions(self) -> None:
		profile, baseline_root, manifest = _approved(self.root, "bound-commit")
		cache = baseline_root / ".cache" / profile / "set"
		cache.mkdir(parents=True)
		Image.new("RGBA", (1, 1), (1, 2, 3, 255)).save(cache / "frame.png")
		self.assertFalse(baseline_cache._cache_matches(cache, manifest))


if __name__ == "__main__":
	unittest.main()
