<!-- doc-status: current | reviewed:2026-12-03 -->
# Contributing to MC2 Vulkan Remastered

Thanks for helping modernize MechCommander 2. This page covers the mechanics of
getting a change accepted: branch flow, the mandatory build configuration, the
smoke gate every change must pass, the coding-rule documents, and licensing.

## Branch / PR flow

- Fork the repo (or branch, if you have push access) and work on a topic branch
  named for the change, e.g. `fix/shadow-banding` or `feature/hud-scale`.
- Keep commits small and logical; one concern per commit. Reference GitHub
  issues in the commit body (`Fixes #42`) where applicable.
- Open a pull request against the default branch. Describe *what changed and
  how you verified it* — a PR that states its smoke/parity evidence reviews far
  faster than one that doesn't.
- Default-OFF gating: new renderer/gameplay features should ship behind an
  `MC2_*` env gate, default OFF, so stock behavior stays byte-identical. See
  the "Adding a new MC2_* gate" checklist at the top of
  [docs/tier1_env_vars.md](docs/tier1_env_vars.md).

## Build (mandatory configuration)

Requires Visual Studio 2022 Build Tools (MSVC v143), the Vulkan SDK, Python 3.10+
and CMake 3.25+. Third-party sources are in the tree; the first configure
provisions SDL3 through vcpkg. Dependency versions are in the table in
[README.md](README.md).

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build
py -3 scripts/ninja_build.py
```

**Always build `RelWithDebInfo`** (the scripts select it); Debug is too slow to
smoke. Output lands at `build64-ninja/mc2.exe`. Full details, including the
Visual Studio generator: [BUILD-WIN.md](BUILD-WIN.md). Native Linux:
[docs/linux-build.md](docs/linux-build.md).

## Smoke gate (must pass before a PR)

Every change must pass the tier-1 smoke:

```bash
py -3 scripts/run_smoke.py --tier tier1 --exe <install-dir>/mc2.exe --duration 30 --keep-logs
```

This boots a mission in the background, watches for crashes, Vulkan validation
or device errors and shader failures, and keeps logs for triage. `<install-dir>`
is a deployed install (see [BUILD-WIN.md](BUILD-WIN.md)). If your change adds an env gate, prove
both gate-ON and gate-OFF runs (see the gate checklist in
[docs/tier1_env_vars.md](docs/tier1_env_vars.md)).

## Coding rules (read before touching engine code)

- [docs/cxx17-coding-rules.md](docs/cxx17-coding-rules.md) — the C++23 feature
  and style rules this codebase holds to (the file name predates the C++23 default).
- [docs/critical_inline_rules.md](docs/critical_inline_rules.md) — hard rules
  whose violation causes real, known crashes/corruption (read this one first).
- [docs/disciplines.md](docs/disciplines.md) — process disciplines (evidence
  requirements, slice preflight, verification-before-completion).

## Env-gate checklist

Any new `MC2_*` environment variable is a row in the typed gate table
(`Gates/gate_table.cpp`) and is read through `gate::get<"MC2_X">()`; a name that
is not in the table does not compile. After adding a row run
`py -3 tools/gate_gen.py --write` and `py -3 tools/gate_gen.py --check`. See
[Gates/README.md](Gates/README.md) and the checklist at the top of
[docs/tier1_env_vars.md](docs/tier1_env_vars.md).

## Licensing

Per [LICENSES.md](LICENSES.md): the tree mixes Microsoft Shared Source
Limited Permissive code (original `code/`, `mclib/`, `gui/`, `GameOS/`),
GPLv3 port scaffolding from alariq/mc2, and MIT remaster code.

**New contributions are MIT** unless they modify a file from the Microsoft
Shared Source or GPL buckets, in which case the contribution inherits that
file's license. By submitting a PR you agree to license your contribution
accordingly.
