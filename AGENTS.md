* Use Luna subagents at high effort to assist with mechanical changes when work can be split
  into independent tasks. Give each agent explicit file ownership and integrate
  and verify their changes before completing the task.

* Prioritise simple, clear designs and clean, maintainable code. Do not knowingly
  introduce avoidable complexity, duplication, weak abstractions, shortcuts, or
  technical debt. If a requested change appears to require a material reduction
  in design or code quality, stop before making that compromise, explain the
  trade-off, and ask the user for explicit approval.

* Keep tool output high-signal:
  - Search narrowly (`rg -l` first, then inspect only relevant ranges).
  - Use small output limits for searches and successful builds; expand output only after a failure.
  - Prefer structured parsing over dumping binary or generated files.
  - Run successful test suites with concise output (for GoogleTest, use `--gtest_brief=1`); rerun only failures with full diagnostics.

* This repository is an application-agnostic engine. Never reference, or depend on external applications
* Describe consumers generically and use neutral test fixtures.
* Application-specific gameplay, rules, assets, UI, persistence, and integration
  instructions belong in the owning application repository. Expose reusable
  engine mechanisms without embedding application policy or dependencies.

* Do not repeat an identical successful check. Still inspect diffs and run tests proportionate to the change.

* Do not write superfluous tests. Prefer the lowest-level test that meaningfully verifies externally observable behaviour; use end-to-end tests for cross-component behaviour.

* Refer to `docs/` for additional documentation and design notes.

* Krisp is in early development; do not preserve legacy APIs, save formats, or backwards compatibility unless explicitly requested.

* Never commit changes without first consulting the user. Commit messages must use a descriptive imperative subject and, when the change is non-trivial, a wrapped body with summary of changes. Use one of the following appropriate commit title prefixes: [FEATURE], [BUGFIX], [REFACTOR], [OTHER]

* Preserve unrelated staged and unstaged changes. Never revert or overwrite user changes.

* Ray tracing is currently unsupported. Keep its C++ and shader build paths disabled unless the user explicitly asks to restore and repair it.

* When making materially performance-relevant changes, update the cost model or measured hotspots in `docs/PERFORMANCE.md` so it describes current behaviour. Replace outdated notes rather than appending history; put measurement evidence (run IDs, commands, raw numbers) in the commit message, not the docs. Ignore negligible constant-time bookkeeping and similarly insignificant performance effects.

* Docs describe the current design only. Delete or condense investigation write-ups once their findings ship; record unresolved work in `docs/TODO.md`. Do not reference ephemeral `build/` artifacts from docs.

# Building

* Build with `meson compile -C build/debug -j 6 sandbox`.
* Run tests with `meson test -C build/debug -j 6`.
* Run all performance benchmark suites in optimized Release mode with assertions
  disabled (`build/release`, `--buildtype=release -Db_ndebug=true`).
* If there are dependency or build-configuration changes, use the following
  sequence. Conan dependencies intentionally remain Release while Krisp is
  configured as Debug. Conan's generated native file deliberately omits
  Krisp's `buildtype` and `b_ndebug`; the Meson setup command owns those values.

```
conan install . -pr=conan_clang_profile --build=missing
meson setup build/debug --reconfigure --native-file build/debug/conan/conan_meson_native.ini --buildtype=debug -Db_ndebug=false -Dpkg_config_path="$PWD/build/debug/conan"
meson compile -C build/debug -j 6 sandbox
```

* When `build/debug` does not exist yet, use the setup command without
  `--reconfigure`.

* For Release dependency metadata use `conan_clang_release_profile`; generators
  live in `build/release/conan`. Debug uses `build/debug/conan`. Both profiles
  retain Release third-party dependencies. Resource loading is always optimized
  at level 3, including Debug builds.
