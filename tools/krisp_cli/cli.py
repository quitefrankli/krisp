"""The `krisp` command: every subcommand documents itself with --help."""

import functools
import os
import sys
from collections.abc import Callable

import click

from . import build_tree
from .build_tree import REPOSITORY_ROOT, build_directory

HELP = {"help_option_names": ["-h", "--help"]}
# Wrapper options come first; from the first other argument on, or after `--`,
# everything (including options and --help) is passed to the wrapped program.
FORWARDING = {**HELP, "ignore_unknown_options": True, "allow_interspersed_args": False}
# Applications with a dedicated command group instead of a top-level command.
DEDICATED_APPLICATIONS = {"benchmarks"}


def build_mode(default: str) -> Callable:
	"""--debug/--release flags; the command receives `mode`, defaulting to default."""
	def decorate(command: Callable) -> Callable:
		# wraps() also carries over parameters click decorators attached below.
		@functools.wraps(command)
		def decorated(*args, mode: str | None, **kwargs):
			return command(*args, mode=mode or default, **kwargs)

		for mode in reversed(build_tree.MODES):
			suffix = " (default)" if mode == default else ""
			decorated = click.option(f"--{mode}", "mode", flag_value=mode, default=None,
				help=f"Use the {mode.capitalize()} build tree, build/{mode}{suffix}.")(decorated)
		return decorated
	return decorate


forwarded_arguments = click.argument("arguments", nargs=-1, type=click.UNPROCESSED)


def application_names() -> list[str]:
	return sorted(manifest.parent.name for manifest in (REPOSITORY_ROOT / "applications").glob("*/meson.build")
		if manifest.parent.name not in DEDICATED_APPLICATIONS)


def application_command(name: str) -> click.Command:
	@click.command(name, context_settings=FORWARDING)
	@build_mode("debug")
	@forwarded_arguments
	def launch(mode, arguments):
		build_tree.compile_targets(mode, [name])
		build_tree.launch(mode, build_directory(mode) / "applications" / name / name, arguments,
			from_repository_root=True)

	launch.help = (f"Build the {name} application, then launch it from the repository root.\n\n"
		f"Options such as --release go before {name}'s ARGUMENTS, which start at the first other "
		f"argument or after `--`. Run `uv run krisp {name} -- --help` to list {name}'s own options.")
	launch.short_help = f"Build and launch {name}."
	return launch


APPLICATIONS = application_names()


class KrispGroup(click.Group):
	"""Lists applications separately from the other commands in --help."""

	def format_commands(self, ctx: click.Context, formatter: click.HelpFormatter) -> None:
		commands = [(name, self.get_command(ctx, name)) for name in self.list_commands(ctx)]
		limit = formatter.width - 6 - max(len(name) for name, _ in commands)
		for title, applications in (("Applications", True), ("Commands", False)):
			rows = [(name, command.get_short_help_str(limit)) for name, command in commands
				if (name in APPLICATIONS) == applications]
			with formatter.section(title):
				formatter.write_dl(rows)


@click.group(cls=KrispGroup, context_settings=HELP)
def cli():
	"""Build, run and test the Krisp engine and its tools.

	\b
	First time:   uv run krisp setup          (Debug; add --release for build/release)
	Everyday:     uv run krisp sandbox        (builds, then launches the application)
	              uv run krisp sandbox --release
	              uv run krisp test

	Commands that build something configure the build tree when needed. Run
	`uv run krisp COMMAND --help` for each command's options.
	"""


@cli.command(context_settings=HELP)
@build_mode("debug")
@click.option("--install-system-packages", is_flag=True,
	help="Let Conan install missing system packages (uses sudo).")
def setup(mode, install_system_packages):
	"""Install Conan dependencies and configure a build tree.

	Runs `conan install` with the mode's profile, then (re)configures
	build/<mode> with Krisp's Meson options. Third-party dependencies are
	always built in Release mode.
	"""
	build_tree.install_dependencies(mode, install_system_packages)
	build_tree.configure(mode, force=True)


@cli.command(context_settings=HELP)
@build_mode("debug")
@click.argument("targets", nargs=-1)
def build(mode, targets):
	"""Compile Meson TARGETS, or everything when none are given.

	\b
	Examples:
	  uv run krisp build sandbox
	  uv run krisp build --release asset_optimizer
	"""
	build_tree.compile_targets(mode, targets)


@cli.command(context_settings=FORWARDING)
@build_mode("debug")
@forwarded_arguments
def test(mode, arguments):
	"""Build and run the test suites with `meson test`.

	ARGUMENTS go to `meson test`: name suites to run only those, or pass its
	options after `--`.

	\b
	Examples:
	  uv run krisp test
	  uv run krisp test krisp_tests asset_optimizer
	  uv run krisp test -- --list
	"""
	build_tree.test(mode, arguments)


def launch_benchmarks(mode: str, suite: str, arguments) -> None:
	build_tree.compile_targets(mode, ["benchmarks"])
	build_tree.launch(mode, build_directory(mode) / "applications" / "benchmarks" / "benchmarks",
		[suite, *arguments], from_repository_root=True)


@cli.group(context_settings=HELP)
def benchmarks():
	"""Run performance benchmarks and rendering fidelity checks.

	See docs/benchmarks/ for suites, assets and baselines.
	"""


@benchmarks.command(context_settings=FORWARDING)
@build_mode("release")
@forwarded_arguments
def performance(mode, arguments):
	"""Run the performance benchmark suites (Release build only).

	\b
	Commands:
	  run              Run a suite: --suite standard|smoke|asset-loading
	  prepare-assets   Download and verify pinned benchmark assets
	                   (`run` prepares them when missing)

	Run `uv run krisp benchmarks performance run --help` for a command's options.
	"""
	if mode != "release":
		raise click.UsageError("performance benchmarks require an optimized Release build; omit --debug")
	launch_benchmarks(mode, "performance", arguments)


@benchmarks.command(context_settings=FORWARDING)
@build_mode("debug")
@forwarded_arguments
def fidelity(mode, arguments):
	"""Run rendering fidelity checks against approved baselines.

	\b
	Commands:
	  run                 Run exact rendering comparisons
	  propose             Prepare a baseline proposal from run evidence
	  promote             Interactively approve and publish a proposal
	  prepare-assets      Download and verify pinned external reference models
	  render-references   Generate independent renderer review images

	Run `uv run krisp benchmarks fidelity COMMAND --help` for a command's options.
	"""
	launch_benchmarks(mode, "fidelity", arguments)


def launch_tool(mode: str, target: str, arguments) -> None:
	build_tree.compile_targets(mode, [target])
	build_tree.launch(mode, build_directory(mode) / "tools" / target, arguments, from_repository_root=False)


@cli.command("asset-optimizer", context_settings=FORWARDING)
@build_mode("release")
@forwarded_arguments
def asset_optimizer(mode, arguments):
	"""Write a load-optimised copy of a glTF, GLB, PNG or JPEG asset.

	\b
	ARGUMENTS: INPUT [OUTPUT] [--only PASS[,PASS...]] [--report PATH] [--quiet]

	Without OUTPUT it writes <stem>.optimized.<ext> beside INPUT. Run
	`uv run krisp asset-optimizer -- --help` for the passes and options, and see
	docs/ASSETS.md for details.
	"""
	launch_tool(mode, "asset_optimizer", arguments)


@cli.command("environment-map-precompute", context_settings=FORWARDING)
@build_mode("release")
@forwarded_arguments
def environment_map_precompute(mode, arguments):
	"""Precompute image-based lighting from six cube-map faces.

	\b
	ARGUMENTS: OUTPUT +X -X +Y -Y +Z -Z

	Writes a .krisp-ibl file. The build already generates the engine's default
	lighting this way.
	"""
	launch_tool(mode, "environment_map_precompute", arguments)


@cli.command("pack-kasset", context_settings=FORWARDING)
@forwarded_arguments
def pack_kasset(arguments):
	"""Pack a source asset or JSON recipe into a deterministic .kasset container.

	\b
	ARGUMENTS: INPUT OUTPUT

	INPUT is a glTF/GLB model, a PNG/JPG/JPEG/DDS image or a JSON package
	recipe. Run `uv run krisp pack-kasset -- --help` for the recipe format.
	"""
	script = REPOSITORY_ROOT / "tools" / "pack_kasset.py"
	os.execv(sys.executable, [sys.executable, str(script), *arguments])


for _application in APPLICATIONS:
	if _application in cli.commands:
		raise RuntimeError(f"application '{_application}' clashes with the krisp command of that name")
	cli.add_command(application_command(_application))
