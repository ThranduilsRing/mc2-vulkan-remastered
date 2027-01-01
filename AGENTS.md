# AGENTS.md: first page for AI helpers

Read this page, then [docs/SOURCE-MAP.md](docs/SOURCE-MAP.md). That is all you need before you open code.
`CLAUDE.md` points here, so every model starts from the same page. People may read it too: it is short on purpose.

## What this is

MechCommander 2 (2001) rebuilt as a C++23 engine with a Vulkan-only renderer. It plays the stock campaign and
community campaigns, loads mods, has a mission editor inside the game and a two-player mode where both computers
run the same simulation. Windows is the main platform; Linux and macOS (Apple Silicon) build and ship too.

About half of the engine code came from Microsoft's source release and stays under Microsoft's licence
(`release/notices/microsoft-files.txt` lists the files). Everything else is ours and MIT.

## Build, test, run

These commands need only what is in this repository.

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build
```
Windows. Output: mc2.exe in the folder `build64-ninja`, always RelWithDebInfo. Run the same command again after a change.
What to install first: [docs/BUILD-WIN.md](docs/BUILD-WIN.md). Linux: `bash scripts/ci_linux.sh`
([docs/linux-build.md](docs/linux-build.md)). macOS: [docs/macos-build.md](docs/macos-build.md).

```bat
cmake -S tests/unit -B build64-tests -G "Visual Studio 17 2022" -A x64
cmake --build build64-tests --config RelWithDebInfo --target check
```
The unit tests (doctest, no graphics card, no game data).

```bat
cmake --install build64-ninja --component Game --prefix <your game folder>
<your game folder>\mc2.exe -mission mc2_01
```
The build folder is not a game you can play: the game data comes from the release zips. Unpack a release into
a folder of your own and install your build over it. Never copy the exe or the shaders by hand. To keep the log:
`set MC2_LOG=1`, then `mc2.exe >stderr.log 2>&1`. Without `MC2_LOG` the game throws its log away.

The maintainers' own test, deploy and merge tools are NOT in this repository (`tools/TOOLKIT` says why). A page
that tells you to run ninja_build.py, deploy_payload.py, run_smoke.py,
gate_gen.py or lane_*.py describes those tools. You do not need them: use the commands above.

## Ten traps (each one has cost us days)

1. **`STOP`, `Fatal`, `gosASSERT` and `assert` do not stop anything.** In the builds we ship, `STOP(...)` and
   `Fatal(...)` print one line (on Windows only to the debugger) and return; `gosASSERT` and `assert` are compiled to nothing.
   The code after them runs with the bad value. In new code use `MC2_VERIFY` (`GameOS/include/mc2_verify.h`) for
   a broken rule and `mc2::content::error` (`mclib/content_error.h`) for a bad data file, and return the failure.
2. **Old code is the game's rules.** Before you "fix" a file from the Microsoft list, run
   `git show 305ad8746b:<path>`. If the code is the same there, every shipped script and map was made against
   it: name one shipped script or map that is wrong today, or leave it alone.
3. **A save file is the struct layout.** Adding, moving or retyping a member of a saved struct changes the file
   format without any error. `code/save_layout_guard.h` holds the sizes and explains what to do. The layout is
   the 64-bit Windows one (`long` is 4 bytes there and 8 on Linux and macOS).
4. **State has lists beside it.** A new member of `LogisticsData`, `Mission` or the preferences must be written
   by save, read by load and cleared when a new campaign starts. Missing one gives a bug that shows only in the
   second campaign or after a load.
5. **The same rule is often written twice:** what is drawn and what a click hits, what a check accepts and what
   the loader reads, what the editor writes and what the game reads. Search for the second place before you
   edit. When you find one, make both call one function and test that they agree.
6. **Both computers of a match must compute the same thing.** Nothing that differs between two PCs may reach
   the simulation step: the clock, the frame rate, a graphics option, the order of a pointer-keyed container,
   plain `rand()`. Simulation settings are the `SIM_GATES` list in `cmake/gen_build_fingerprint.py`.
7. **Units.** `GameObject::distanceFrom` returns metres. Positions, weapon ranges and map sizes are world
   units. Path finding uses cells, and a cell on the map is not the same cell inside a path-finder window.
8. **One file name, three ways to read it.** `File` (`mclib/file.h`) reads from memory, from an archive member
   or from a loose file, and a mod's file wins over the game's. A fix in one of the three read paths needs the
   same look at the other two. A failed seek or a short read is reported only by the return value.
9. **A new file the game needs at run time must be on the ship lists** (`tools/cooked_outputs.json`,
   `scripts/release-dlls.txt`, the install rules in `CMakeLists.txt`). Otherwise it works in your folder and is
   missing for every player.
10. **A new `MC2_*` switch is a row in the table** (`Gates/README.md`), read with `gate::get<"MC2_X">()`; a
    name that is not in the table does not compile. Features ship ON; a switch is a temporary off-button.
    Players' games ignore most switches unless `MC2_DEV=1` is set.

## Rules for a change

- Smallest change that does the job. One topic per commit. Do not reformat or tidy code you are not changing.
- Vulkan only. Every shader is Slang (`shaders/vulkan/*.slang`). A page that talks about gl-prefixed calls or
  GLSL (frag) files describes the removed OpenGL renderer.
- Do not trade looks for speed. Make it fast first, then win the looks back on the fast path.
- A test must fail without your change. Put it as one more row in an existing `tests/unit/test_*.cpp`; a new
  test file only runs once it is listed in `tests/unit/CMakeLists.txt`.
- No new Python files. Tools that ship to players run on a PC that has none of our tools installed.
- Comments say what and why, in plain words. No emoji in code, logs or pages.
- Never add game data from any MechWarrior or MechCommander product, or any file you may not share.
- Do not edit `README.md` unless you were asked to.

## Where to read more, and what to skip

| You want to | Read |
|---|---|
| find the folder and the two files to start with | [docs/SOURCE-MAP.md](docs/SOURCE-MAP.md) |
| send a change | [docs/CONTRIBUTING.md](docs/CONTRIBUTING.md) |
| make a mod, a mission, a mech | [docs/howto/README.md](docs/howto/README.md) |
| know what is broken today | [docs/known_issues.md](docs/known_issues.md) |
| understand two-player mode | [docs/multiplayer.md](docs/multiplayer.md) |

Skip unless your task names them: `docs/plans/`, `docs/archive/`, `docs/superpowers/`,
`docs/render-backend-seams/`, `.claude/cleanup/`. They are dated work notes, and many describe code that is gone.
If a page and the code disagree, the code is right: say so in your hand-in so the page gets fixed.

## Hand-in

Say what you changed, which command you ran and what it printed, and what you did not check. "Builds" and
"the test passes" are two different sentences. If you could not run the game, say so.

Maintainers' own helpers: the order and the card in your prompt name your folder, branch, tools and hand-in
steps. Where they differ from this page, they win.
