<!-- doc-status: current | reviewed:2026-12-04 -->
# Contributing to MC2 Vulkan Remastered

Thanks for helping modernize MechCommander 2. This page covers the mechanics of
getting a change accepted: branch flow, the mandatory build configuration, the
checks every change must pass before it merges, the coding-rule documents, and
licensing. The "Before you merge" section applies to everyone: human
contributors and every agent (Claude, Codex, GLM or any other model).

## Branch / PR flow

- Fork the repo (or branch, if you have push access) and work on a topic branch
  named for the change, e.g. `fix/shadow-banding` or `feature/hud-scale`.
- Keep commits small and logical; one concern per commit. Reference GitHub
  issues in the commit body (`Fixes #42`) where applicable.
- Open a pull request against the default branch. Describe *what changed and
  how you verified it* — a PR that states its smoke/parity evidence reviews far
  faster than one that doesn't.
- Features ship ON or not at all. A heavy visual feature ships ON with a
  player-facing graphics option, not behind an env gate. An `MC2_*` env gate is
  only a temporary kill-switch for a risky change, never a place to park
  unfinished work (see the env-gate checklist below).

## Build (mandatory configuration)

Requires Visual Studio 2022 Build Tools (MSVC v143), the Vulkan SDK, Python 3.14+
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

## Before you merge

A change merges only when all of the following pass at its final commit.
Running them is the author's job, not the merge gate's: the gate is the last
line of defence, and a red found there costs a whole gate run.

### 1. Offline checks (every code, tooling or test change)

Run these at the final commit, with a clean tree:

1. Build every shipped target, not only the game: `mc2`, `mc2_asset_viewer`,
   `mc2_tests`, `mc2_authored_order_seam`, `EditRel` (Mission Editor) and the
   standalone `build-cc-tgdump` importer tree.
2. Run the full Python suite: `py -3 -B -m pytest scripts/tests -n 3 -p no:cacheprovider`.
3. Run the contract board: `bash scripts/check-contracts.sh`.

On the maintainer machine one command runs all three and writes a receipt for
the commit:

```bash
py -3 scripts/lane_finish_check.py
```

It must end `lane_finish_check: PASS`. A failure that is equally red at the
merge base is reported as INHERITED and does not block. Name it in your
hand-off instead of fixing it in an unrelated change.

**Stale tests are yours.** If your change makes an existing test wrong,
update that test in the same change and say why in the commit message. Never
weaken a test that guards real behaviour just to turn it green. If the
behaviour itself was intentionally changed, the test follows it. Otherwise
the test is right and your change is wrong.

### 2. Runtime check (changes that affect the running game)

Deploy your build to your own install, never the owner's play install, and run
one smoke-lite. It covers a night and a day mission, Vulkan validation and
device errors, shader failures, and a deploy-fingerprint check that the exe
matches your commit:

```bash
py -3 scripts/run_smoke.py --lite --keep-logs --exe <install-dir>/mc2.exe
```

Docs-, tests-, tools- and scripts-only changes skip this step. A change that
alters pixels also needs the visual proof its area requires (see
[docs/disciplines.md](docs/disciplines.md)).

### 3. Merge gate (maintainers, before a build is published)

Merged work reaches the owner's install only through the merge gate:

```bash
py -3 scripts/merge_gate.py --base <play tip> --keep-going --install <gate install>
```

It runs, among others, the contracts, harnesses, deploy, mission-load, tier1,
playpath, determinism and save/load stages. It writes
`build64-ninja/gate-verdict.json`. `scripts/deploy_payload.py --target game`
refuses to publish unless that verdict is PASS for the exact exe being
deployed. Commits after the verdict may only touch tests. The full stage list
and the nightly and weekly tiers are in
[docs/merge-queue-v2.md](docs/merge-queue-v2.md).

## Coding rules (read before touching engine code)

- [docs/cxx17-coding-rules.md](docs/cxx17-coding-rules.md) — the C++23 feature
  and style rules this codebase holds to (the file name predates the C++23 default).
- [docs/critical_inline_rules.md](docs/critical_inline_rules.md) — hard rules
  whose violation causes real, known crashes/corruption (read this one first).
- [docs/disciplines.md](docs/disciplines.md) — process disciplines (evidence
  requirements, slice preflight, verification-before-completion).

## Env-gate checklist

Any new `MC2_*` environment variable (a temporary kill-switch, see above) is a row in the typed gate table
(`Gates/gate_table.cpp`) and is read through `gate::get<"MC2_X">()`; a name that
is not in the table does not compile. After adding a row run
`py -3 tools/gate_gen.py --sync-verified`, then `py -3 tools/gate_gen.py --check`. See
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
