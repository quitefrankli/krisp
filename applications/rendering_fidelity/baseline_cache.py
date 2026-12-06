"""Rebuild approved rendering captures from a committed source checkout."""

from __future__ import annotations

import argparse
import json
import shutil
import subprocess
import sys
import tempfile
import uuid
from pathlib import Path
from typing import Any, Callable, Sequence

if __package__ in (None, ""):
	import fidelity_runner as runner
else:
	from . import fidelity_runner as runner


def _git(repo: Path, *arguments: str) -> str:
	result = subprocess.run(["git", "-C", str(repo), *arguments], check=True,
		stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
	return result.stdout.strip()


def _resolve_commit(repo: Path, reference: str) -> str:
	try:
		return _git(repo, "rev-parse", "--verify", "--end-of-options", f"{reference}^{{commit}}")
	except subprocess.CalledProcessError as error:
		detail = error.stderr.strip()
		raise ValueError(f"reference {reference!r} does not resolve to a commit" + (f": {detail}" if detail else "")) from error


def _run(command: Sequence[str], *, cwd: Path, environment: dict[str, str] | None = None) -> None:
	try:
		subprocess.run(list(command), cwd=cwd, env=environment, check=True)
	except subprocess.CalledProcessError as error:
		raise RuntimeError(f"command failed ({error.returncode}): {' '.join(command)}") from error


def _build(worktree: Path, build_class: str) -> Path:
	if build_class not in {"debug", "release"}:
		raise ValueError(f"unsupported approved build class: {build_class!r}")
	profile = "conan_clang_profile" if build_class == "debug" else "conan_clang_release_profile"
	build_dir = worktree / "build" / build_class
	conan_dir = build_dir / "conan"
	_run(["conan", "install", ".", "-pr=" + profile, "--build=missing"], cwd=worktree)
	configuration = "debug" if build_class == "debug" else "release"
	ndebug = "false" if build_class == "debug" else "true"
	_run(["meson", "setup", str(build_dir), "--native-file", str(conan_dir / "conan_meson_native.ini"),
		"--buildtype=" + configuration, "-Db_ndebug=" + ndebug,
		"-Dpkg_config_path=" + str(conan_dir)], cwd=worktree)
	_run(["meson", "compile", "-C", str(build_dir), "-j", "6", "sandbox", "benchmarks"], cwd=worktree)
	return build_dir / "applications" / "benchmarks" / "benchmarks"


def _capture(executable: Path, worktree: Path, build_dir: Path, case_id: str, capture_id: str,
		output: Path, repetition: int, asset_cache: Path | None = None,
		reference_assets: Path | None = None) -> dict[str, Any]:
	output.mkdir(parents=True, exist_ok=True)
	command = runner._worker_command(str(executable), case_id, capture_id, output,
		asset_cache if case_id == "textured-environment" else None,
		reference_assets if case_id.startswith("reference-") else None)
	xvfb = shutil.which("xvfb-run")
	if not xvfb:
		raise RuntimeError("xvfb-run is required to regenerate captures on a private virtual display")
	command = [xvfb, "-a", "-s", "-screen 0 640x480x24 -nolisten tcp", *command]
	conan_env = build_dir / "conan" / "conanrun.sh"
	if not conan_env.is_file():
		raise RuntimeError(f"Conan runtime environment is missing: {conan_env}")
	# Fixed shell program; paths and worker arguments are passed as argv, never interpolated.
	command = ["env", "-u", "WAYLAND_DISPLAY", "KRISP_FIDELITY_VIRTUAL_DISPLAY=1",
		"bash", "-c", 'source "$1"; shift; exec "$@"', "baseline-cache", str(conan_env), *command]
	worker = runner._run_worker(command, output, runner.WORKER_TIMEOUT_SECONDS)
	manifest, image_path, error = runner._worker_evidence(worker, output, case_id, capture_id, worktree)
	if error or manifest is None or image_path is None:
		raise ValueError(f"{case_id}/{capture_id} repetition {repetition}: {error or 'missing evidence'}")
	return {"manifest": manifest, "image_path": image_path}


def regenerate(profile_id: str, *, commit: str | None = None, source_root: Path,
		baseline_root: Path, asset_cache: Path | None = None,
		reference_assets: Path | None = None, build: Callable[[Path, str], Path] = _build,
		capture: Callable[..., dict[str, Any]] = _capture) -> str:
	manifest, _, error = runner._load_baseline(baseline_root, profile_id)
	if error:
		raise ValueError(error)
	if manifest is None:
		raise ValueError(f"no approved baseline exists for profile {profile_id}")
	reference = commit or manifest.get("reference_commit")
	if not reference:
		raise ValueError("approved baseline has no reference_commit; dirty source is not committed and the old source revision is unknown. Supply --commit with the approved source commit")
	resolved = _resolve_commit(source_root, reference)
	case_ids = {entry.get("case_id") for entry in manifest.get("captures", [])}
	if "textured-environment" in case_ids:
		from applications.benchmarks.performance import benchmark_assets
		asset_cache = asset_cache or benchmark_assets.default_cache_path()
		lock_hash = benchmark_assets.sha256_file(benchmark_assets.LOCK_PATH)
		_, errors = benchmark_assets.verify_prepared_cache(asset_cache, lock_hash, benchmark_assets.LOCK_PATH)
		if errors:
			raise ValueError("prepared Sponza assets are unavailable or invalid; prepare them with `uv run krisp benchmarks performance prepare-assets`: " + "; ".join(errors))
	if any(isinstance(case_id, str) and case_id.startswith("reference-") for case_id in case_ids):
		reference_assets = reference_assets or source_root / "build" / "fidelity-assets"
		_, errors = runner._asset_tools().verify_cache(reference_assets)
		if errors:
			raise ValueError("prepared fidelity assets are unavailable or invalid; prepare them with `uv run krisp benchmarks fidelity prepare-assets`: " + "; ".join(errors))
	profile_path = baseline_root / profile_id
	approval_path = profile_path / "approved.json"
	old_pointer = runner._read_json(approval_path)
	old_digest = old_pointer.get("set_digest")
	old_reference = manifest.get("reference_commit")
	new_binding = old_reference != resolved
	target_manifest = json.loads(json.dumps(manifest))
	if new_binding:
		target_manifest["reference_commit"] = resolved
		target_manifest["previous_set_digest"] = old_digest
	target_digest = runner.digest_json(target_manifest)
	cache_root = baseline_root / ".cache" / profile_id / target_digest
	if not new_binding and _cache_matches(cache_root, manifest):
		return target_digest
	build_class = manifest.get("environment", {}).get("build_class")
	with tempfile.TemporaryDirectory(prefix="krisp-baseline-cache-") as temporary:
		temporary_path = Path(temporary)
		worktree = temporary_path / "source"
		_run(["git", "-C", str(source_root), "worktree", "add", "--detach", str(worktree), resolved], cwd=source_root)
		try:
			executable = build(worktree, build_class)
			new_manifest = json.loads(json.dumps(target_manifest))
			new_manifest["captures"] = []
			stage = temporary_path / "cache-stage"
			stage.mkdir()
			for entry in manifest["captures"]:
				case_id, capture_id = entry["case_id"], entry["capture_id"]
				results = [capture(executable, worktree, executable.parents[2], case_id, capture_id,
					temporary_path / f"capture-{uuid.uuid4().hex}", n, asset_cache, reference_assets) for n in (1, 2)]
				first, second = results
				if runner._profile_fields(first["manifest"]["environment"]) != manifest["environment"]:
					raise ValueError(f"{case_id}/{capture_id}: capture environment does not match approved profile")
				if runner._compatibility(first["manifest"]) != entry["compatibility"]:
					raise ValueError(f"{case_id}/{capture_id}: capture compatibility does not match approved baseline")
				if runner._compatibility(second["manifest"]) != entry["compatibility"]:
					raise ValueError(f"{case_id}/{capture_id}: repeated capture compatibility does not match approved baseline")
				pixel_digest = first["manifest"]["_decoded_pixel_sha256"]
				if pixel_digest != entry["pixel_sha256"] or second["manifest"]["_decoded_pixel_sha256"] != pixel_digest:
					raise ValueError(f"{case_id}/{capture_id}: pixels differ from the approved digest or are nondeterministic")
				if not runner.compare_pngs(first["image_path"], second["image_path"])["equal"]:
					raise ValueError(f"{case_id}/{capture_id}: repeated captures are not pixel-identical")
				image_name = entry["image"]
				shutil.copyfile(first["image_path"], stage / image_name)
				updated = dict(entry)
				new_manifest["captures"].append(updated)
			new_digest = target_digest
			if runner.digest_json(new_manifest) != new_digest:
				raise ValueError("regenerated manifest metadata changed during capture")
			sets_dir = profile_path / "sets"
			cache_stage = cache_root.with_name(new_digest + ".stage-" + uuid.uuid4().hex)
			cache_stage.parent.mkdir(parents=True, exist_ok=True)
			shutil.copytree(stage, cache_stage)
			set_stage = sets_dir / (new_digest + ".stage-" + uuid.uuid4().hex)
			set_stage.mkdir(parents=True)
			runner.atomic_json(set_stage / "manifest.json", new_manifest)
			sets_dir.mkdir(parents=True, exist_ok=True)
			published_set = sets_dir / new_digest
			published_cache = cache_root
			if published_set.exists():
				existing_manifest = runner._read_json(published_set / "manifest.json")
				if runner.digest_json(existing_manifest) != new_digest:
					raise ValueError(f"existing generated set is corrupt: {published_set}")
				shutil.rmtree(set_stage)
			else:
				set_stage.replace(published_set)
			if runner._current_set_digest(baseline_root, profile_id) != old_digest:
				raise ValueError("approved baseline changed during regeneration; generated cache and set were retained but not activated")
			cache_backup = cache_root.with_name(new_digest + ".backup-" + uuid.uuid4().hex)
			if published_cache.exists():
				published_cache.replace(cache_backup)
			try:
				cache_stage.replace(published_cache)
				if runner._current_set_digest(baseline_root, profile_id) != old_digest:
					raise ValueError("approved baseline changed during regeneration; generated cache and set were retained but not activated")
				if new_binding:
					runner.atomic_json(approval_path, {"set_digest": new_digest, "manifest_sha256": new_digest})
			except BaseException:
				if published_cache.exists():
					shutil.rmtree(published_cache)
				if cache_backup.exists():
					cache_backup.replace(published_cache)
				raise
			if cache_backup.exists():
				shutil.rmtree(cache_backup)
			return new_digest
		finally:
			_run(["git", "-C", str(source_root), "worktree", "remove", "--force", str(worktree)], cwd=source_root)


def _cache_matches(cache_root: Path, manifest: dict[str, Any]) -> bool:
	try:
		for entry in manifest["captures"]:
			if not runner._baseline_image_matches(entry, cache_root / entry["image"]):
				return False
		return bool(manifest.get("captures"))
	except (OSError, ValueError, KeyError, TypeError):
		return False


def _parser() -> argparse.ArgumentParser:
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument("--profile", required=True)
	parser.add_argument("--commit")
	parser.add_argument("--source-root", type=Path, default=Path(__file__).resolve().parents[2])
	parser.add_argument("--baseline-root", type=Path, default=Path(__file__).resolve().parents[2] / "test" / "rendering_fidelity" / "baselines")
	parser.add_argument("--asset-cache", type=Path, help="prepared pinned performance assets for textured-environment captures")
	parser.add_argument("--reference-assets", type=Path, help="prepared fidelity reference assets for reference captures")
	return parser


def main(argv: Sequence[str] | None = None) -> int:
	args = _parser().parse_args(argv)
	try:
		digest = regenerate(args.profile, commit=args.commit, source_root=args.source_root.resolve(),
			baseline_root=args.baseline_root.resolve(), asset_cache=args.asset_cache,
			reference_assets=args.reference_assets)
		print(f"Verified approved cache set {digest} for profile {args.profile}")
		return 0
	except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError, json.JSONDecodeError) as error:
		print(f"Could not regenerate baseline cache: {error}", file=sys.stderr)
		return 1


if __name__ == "__main__":
	raise SystemExit(main())
