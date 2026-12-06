"""Checks the `krisp` command line's help, build modes and argument forwarding."""

import json
import os
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import click
from click.testing import CliRunner

from krisp_cli import build_tree, cli


def commands(group: click.Group, path=()):
	for name, command in group.commands.items():
		yield (*path, name), command
		if isinstance(command, click.Group):
			yield from commands(command, (*path, name))


class KrispCliTest(unittest.TestCase):
	def setUp(self):
		self.runner = CliRunner()
		self.compiled = []
		self.launched = []
		patches = [
			mock.patch.object(build_tree, "compile_targets", lambda mode, targets: self.compiled.append((mode, list(targets)))),
			mock.patch.object(build_tree, "launch", lambda mode, executable, arguments, from_repository_root:
				self.launched.append((mode, Path(executable).name, list(arguments)))),
		]
		for patch in patches:
			patch.start()
			self.addCleanup(patch.stop)

	def invoke(self, *arguments):
		result = self.runner.invoke(cli.cli, arguments, prog_name="krisp", catch_exceptions=False)
		self.assertEqual(result.exit_code, 0, result.output)
		return result

	def test_every_command_describes_itself(self):
		for path, command in commands(cli.cli):
			with self.subTest(command=" ".join(path)):
				self.assertTrue(command.help, "missing help text")
				self.assertIn("Usage: krisp " + " ".join(path), self.invoke(*path, "--help").output)

	def test_applications_default_to_debug_and_forward_arguments_after_options(self):
		self.invoke("sandbox", "--release", "scene", "--debug", "--help")
		self.assertEqual(self.compiled, [("release", ["sandbox"])])
		self.assertEqual(self.launched, [("release", "sandbox", ["scene", "--debug", "--help"])])

		self.invoke("tetris", "--", "--release")
		self.assertEqual(self.launched[-1], ("debug", "tetris", ["--release"]))

	def test_suites_and_tools_use_their_build_modes(self):
		self.invoke("benchmarks", "performance", "run", "--suite", "smoke")
		self.invoke("benchmarks", "fidelity", "run")
		self.invoke("asset-optimizer", "model.glb")
		self.assertEqual(self.launched, [
			("release", "benchmarks", ["performance", "run", "--suite", "smoke"]),
			("debug", "benchmarks", ["fidelity", "run"]),
			("release", "asset_optimizer", ["model.glb"]),
		])
		result = self.runner.invoke(cli.cli, ["benchmarks", "performance", "--debug", "run"])
		self.assertEqual(result.exit_code, 2)
		self.assertIn("require an optimized Release build", result.output)
		self.assertEqual(len(self.launched), 3)


class BuildTreeTest(unittest.TestCase):
	def write_tree(self, root: Path, mode: str, **overrides):
		info = root / "build" / mode / "meson-info"
		info.mkdir(parents=True)
		release = mode == "release"
		options = {"buildtype": mode, "b_ndebug": str(release).lower(), "optimization": "3" if release else "0",
			"debug": not release, "pkg_config_path": [str(root / "build" / mode / "conan")],
			"build_applications": True, **overrides}
		(info / "intro-buildoptions.json").write_text(json.dumps([{"name": k, "value": v} for k, v in options.items()]))
		(info / "intro-targets.json").write_text(json.dumps([{"name": "sandbox"}]))

	def test_host_environment_drops_the_uv_virtual_environment(self):
		environment = {"VIRTUAL_ENV": "/repo/.venv", "PATH": os.pathsep.join(["/repo/.venv/bin", "/usr/bin"])}
		with mock.patch.dict(os.environ, environment, clear=True):
			self.assertEqual(build_tree.host_environment(), {"PATH": "/usr/bin"})

	def test_tree_is_configured_only_with_matching_options_and_targets(self):
		with tempfile.TemporaryDirectory() as directory, \
				mock.patch.object(build_tree, "REPOSITORY_ROOT", Path(directory)):
			root = Path(directory)
			self.write_tree(root, "release")
			self.write_tree(root, "debug", optimization="2")
			self.assertTrue(build_tree.is_configured("release", ["sandbox"]))
			self.assertFalse(build_tree.is_configured("release", ["chess"]))
			self.assertFalse(build_tree.is_configured("debug"))


if __name__ == "__main__":
	unittest.main()
