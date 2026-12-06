"""Install, configure, compile and launch from Krisp's Meson build trees.

Each build mode has its own tree, build/<mode>, with Conan's generated files in
build/<mode>/conan. Conan dependencies are always Release; the Meson options
below own Krisp's build type.
"""

import json
import os
import subprocess
from collections.abc import Sequence
from pathlib import Path

import click

REPOSITORY_ROOT = Path(__file__).resolve().parents[2]
MODES = ("debug", "release")
JOBS = "6"


def build_directory(mode: str) -> Path:
	return REPOSITORY_ROOT / "build" / mode


def conan_profile(mode: str) -> str:
	return "conan_clang_release_profile" if mode == "release" else "conan_clang_profile"


def meson_options(mode: str) -> list[str]:
	release = mode == "release"
	return [
		f"--buildtype={mode}",
		f"-Db_ndebug={str(release).lower()}",
		"-Dbuild_applications=true",
		f"-Dpkg_config_path={build_directory(mode) / 'conan'}",
		f"-Doptimization={3 if release else 0}",
		f"-Ddebug={str(not release).lower()}",
	]


def is_configured(mode: str, targets: Sequence[str] = ()) -> bool:
	"""True when build/<mode> uses meson_options(mode) and defines every target."""
	info = build_directory(mode) / "meson-info"
	release = mode == "release"
	try:
		options = {item["name"]: item["value"] for item in json.loads((info / "intro-buildoptions.json").read_text())}
		defined = {target["name"] for target in json.loads((info / "intro-targets.json").read_text())}
		return (options.get("buildtype") == mode
			and str(options.get("b_ndebug")).lower() == str(release).lower()
			and options.get("optimization") == ("3" if release else "0")
			and options.get("debug") is (not release)
			and options.get("pkg_config_path") == [str(build_directory(mode) / "conan")]
			and options.get("build_applications") is True
			and set(targets) <= defined)
	except (OSError, ValueError, KeyError, TypeError):
		return False


def host_environment() -> dict[str, str]:
	"""os.environ without the virtual environment `uv run` activates for krisp.

	Meson, Conan and the programs they build must find the system Python and its
	packages, not krisp's own environment.
	"""
	environment = dict(os.environ)
	virtual_env = environment.pop("VIRTUAL_ENV", None)
	if virtual_env:
		virtual_bin = str(Path(virtual_env) / "bin")
		environment["PATH"] = os.pathsep.join(
			entry for entry in environment.get("PATH", "").split(os.pathsep) if entry != virtual_bin)
	return environment


def run(command: Sequence[str]) -> None:
	"""Runs a command from the repository root, exiting with its status on failure."""
	try:
		status = subprocess.run(command, cwd=REPOSITORY_ROOT, env=host_environment()).returncode
	except FileNotFoundError as error:
		raise click.ClickException(f"{command[0]} is not installed or not on PATH") from error
	if status != 0:
		raise click.exceptions.Exit(status)


def install_dependencies(mode: str, install_system_packages: bool) -> None:
	command = ["conan", "install", ".", f"-pr={conan_profile(mode)}", "--build=missing"]
	if install_system_packages:
		command += ["-c", "tools.system.package_manager:mode=install",
			"-c", "tools.system.package_manager:sudo=True"]
	run(command)


def configure(mode: str, targets: Sequence[str] = (), force: bool = False) -> None:
	"""Configures build/<mode> unless it already matches meson_options(mode)."""
	if not force and is_configured(mode, targets):
		return
	directory = build_directory(mode)
	if (directory / "meson-private" / "coredata.dat").is_file():
		arguments = ["--reconfigure"]
	else:
		native_file = directory / "conan" / "conan_meson_native.ini"
		if not native_file.is_file():
			raise click.ClickException(
				f"{mode} dependencies are not installed; run `uv run krisp setup --{mode}` first")
		arguments = ["--native-file", str(native_file)]
	run(["meson", "setup", str(directory), *arguments, *meson_options(mode)])


def compile_targets(mode: str, targets: Sequence[str] = ()) -> None:
	"""Configures build/<mode> if needed and compiles targets (everything when empty)."""
	configure(mode, targets)
	run(["meson", "compile", "-C", str(build_directory(mode)), "-j", JOBS, *targets])


def test(mode: str, arguments: Sequence[str]) -> None:
	configure(mode)
	run(["meson", "test", "-C", str(build_directory(mode)), "-j", JOBS, *arguments])


def launch(mode: str, executable: Path, arguments: Sequence[str], from_repository_root: bool) -> None:
	"""Replaces this process with executable inside Conan's runtime environment.

	Applications start from the repository root; tools keep the caller's working
	directory so relative paths resolve as typed. Conan's activation script
	permits unset variables, hence `set +u`.
	"""
	if from_repository_root:
		os.chdir(REPOSITORY_ROOT)
	conan_run = build_directory(mode) / "conan" / "conanrun.sh"
	os.execvpe("bash", ["bash", "-c", 'set +u; source "$1"; shift; exec "$@"', "krisp",
		str(conan_run), str(executable), *arguments], host_environment())
