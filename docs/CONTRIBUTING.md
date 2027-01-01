<!-- doc-status: current | reviewed:2026-12-04 -->
# Contributing to MC2 Vulkan Remastered

Thanks for helping modernize MechCommander 2. This page covers the mechanics of
getting a change accepted: branch flow, the mandatory build configuration, the
checks every change must pass before it merges, the coding-rule documents, and
licensing. The "Before you merge" section applies to everyone: human
contributors and every agent (Claude, Codex, GLM or any other model).

## Your first hour

Windows. Linux: [linux-build.md](linux-build.md). macOS: [macos-build.md](macos-build.md).

1. **Install before you clone** (versions: the table in [README.md](../README.md)): Visual Studio 2022 Build Tools (MSVC v143), the LunarG Vulkan SDK, Git with Git LFS, Python 3, CMake with Ninja. The first configure builds SDL3 through vcpkg, so it needs the network.
2. **Clone with LFS.** `git lfs install` once, then `git clone`. The third-party sources are in the tree.
3. **Build.** `py -3 scripts/configure_ninja.py --no-compile-cache --build` makes `build64-ninja/mc2.exe` and `mc2_asset_viewer.exe`. The editor is inside `mc2`, not a third program. A plain `cmake` configure leaves `MC2_IMGUI` OFF; use the script.
4. **Unit tests.**
   ```bat
   cmake -S tests/unit -B build64-tests -G "Visual Studio 17 2022" -A x64
   cmake --build build64-tests --config RelWithDebInfo --target check
   ```
5. **Install into your own folder.** Unpack a release there (`release/RELEASE_README.md`), then `cmake --install build64-ninja --component Game --prefix C:/Games/MC2R`. Never copy the exe or shaders by hand.
6. **Start a mission with a log.** In that folder: `set MC2_LOG=1`, then `mc2.exe -mission mc2_01 >stderr.log 2>&1`. Read `stderr.log` for errors.

### One change, from text to test

- **A label.** The co-op button reads `REFRESH` in `code/coop_page.cpp:493` (`mcButton("REFRESH", ...)`). It is compiled C++: rebuild, then step 5 again. A label has no unit test.
- **A rule limit.** The weapon range limit is `kRangeMin`/`kRangeMax` in `code/weapon_range_rules.h:24`; 0 means the stock window. The sliders in `code/gamerulesdialog.cpp:1318` (`kSliderMax`) have their own limits, so change both or the dialog stays capped. The cases are `weapon ranges:` in `tests/unit/test_game_rules.cpp` (the max is checked near line 1365); run step 4.

### What to write in the pull request

What changed, what you ran (the build, the test cases, the mission you played) and what the log showed. One concern per pull request. See "Before you merge" below.

### State of the code

- C++23 everywhere; Vulkan only, the OpenGL backend is gone.
- Frozen: the clean-up of old C++ idioms. `tools/cxx17_ratchet` only lets its counts go down, so new code adds none.
- Moving: co-op (experimental, ENet, `code/net`), the Mission Editor and UI Editor, the importers (`tools/mc2_import`, experimental).
- The old multiplayer layer (`code/multplyr*.cpp`) stays compiled out (`MC2_MULTIPLAYER` OFF).
- Mechs still load from the CSV tables (`compbas.csv`, a chassis `.csv`): [modding-guide.md](modding-guide.md).

## Which test for my change

- `check` runs `mc2_tests` only. `mc2_authored_order_seam` (movement-save padding, brain-save policy, co-op roster tests) is a separate executable outside the default build.
- A new `test_*.cpp` must be listed in `target_sources(mc2_tests ...)` in `tests/unit/CMakeLists.txt`, or it never runs.
- One file: configure with `-DMC2_UNIT_ONLY_SOURCES=test_game_rules.cpp`, build `mc2_tests_selected`, run it. The name must be in the full list, or CMake stops.
- One case: `mc2_tests.exe -tc="weapon ranges*"` (doctest filter).
- The unit target links no renderer, SDL window or file I/O: put the rule in a function in a header or leaf file and test that.
- Unit tests cannot show: pixels, shaders and GPU records, a menu layout, sound, a mission loading, or two machines in step. Those need a run of the game; say which mission you played.
- A save or network change needs its own test that fails without the fix; a struct written raw to a save keeps its size and field order.
- A stale test is yours: update it in the same change and say why.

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
[README.md](../README.md).

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build
```

**Always build `RelWithDebInfo`** (the scripts select it); Debug is too slow to
smoke. Output lands at `build64-ninja/mc2.exe`. Full details, including the
Visual Studio generator: [BUILD-WIN.md](BUILD-WIN.md). Native Linux:
[docs/linux-build.md](linux-build.md). macOS on Apple Silicon:
[docs/macos-build.md](macos-build.md).

## Before you merge

Build your change and run the one cheapest check that shows it works, at the
final commit with a clean tree. Say in the pull request what you ran.

The maintainers' merge, smoke and contract tools are not in this repository
(see [tools/TOOLKIT](../tools/TOOLKIT)); you do not need them.

### 1. What you run and what the merge runs

- You: one build, plus the unit tests that cover your change. The command is
  under "Offline checks" in [README.md](../README.md).
- Merge (maintainers): one build of the merged changes, one start of the game
  and the tests of each change.

**Stale tests are yours.** If your change makes an existing test wrong,
update that test in the same change and say why in the commit message. Never
weaken a test that guards real behaviour just to turn it green. If the
behaviour itself was intentionally changed, the test follows it. Otherwise
the test is right and your change is wrong.

### 2. Runtime check (changes that affect the running game)

Install your build into a folder of your own that you can throw away
(`cmake --install build64-ninja --component Game --prefix <folder>`, step 5 of
"Your first hour"). Start the game, play the part you changed and read the log
for errors. Say in the pull
request which mission you played. Maintainers run their own smoke test on it.

Docs-, tests-, tools- and scripts-only changes skip this step. A change that
alters pixels also needs the visual proof its area requires (see
[docs/disciplines.md](disciplines.md)).

### 3. Merge gate (maintainers, before a build is published)

Maintainers check the merged build before a release is published. Those tools
are not in this repository, and contributors do not run them.

## Coding rules (read before touching engine code)

- Before you change behaviour in a file listed in `release/notices/microsoft-files.txt`, run `git show 305ad8746b:<path>`. If the code is
  the same there, it is how the 2001 game behaves and every shipped script and map was made against it. Name one shipped script or map
  that is wrong today, or leave it. A real fix goes into the function that is wrong, with the other call sites (one rg) in the commit message.
- [docs/cxx17-coding-rules.md](cxx17-coding-rules.md) — the C++23 feature
  and style rules this codebase holds to (the file name predates the C++23 default).
- [docs/disciplines.md](disciplines.md) — process disciplines (evidence
  requirements, slice preflight, verification-before-completion).

## Env-gate checklist

Any new `MC2_*` environment variable (a temporary kill-switch, see above) is a row in the typed gate table
(`Gates/gate_table.cpp`) and is read through `gate::get<"MC2_X">()`; a name that
is not in the table does not compile. Maintainers then update the generated lists
with their own tool. See
[Gates/README.md](../Gates/README.md) and the checklist at the top of
[docs/tier1_env_vars.md](tier1_env_vars.md).

## Licensing

Per [LICENSES.md](../release/notices/LICENSES.md): the tree mixes Microsoft Shared Source
Limited Permissive code (the files in `release/notices/microsoft-files.txt`)
and our own code, which is MIT ([LICENSE](../LICENSE)).

**New contributions are MIT** unless they modify a file from the Microsoft
Shared Source list, in which case the contribution inherits that
file's license. By submitting a PR you agree to license your contribution
accordingly.
