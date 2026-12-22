<!-- doc-status: current | reviewed:2026-10-11 -->
# Release process (maintainer runbook)

End-to-end recipe for cutting a public release. Wraps
[release-checklist.md](release-checklist.md) (the zip-integrity gate) with the
surrounding steps: version bump, changelog, tagging, packaging, verification,
and upload.

## 1. Where the version lives (bump policy)

Before publishing game-data assets, the owner must re-confirm redistribution
rights under EULA.txt (non-commercial Microsoft assets). Each zip carries
EULA.txt, license.txt, LICENSES.md and THIRD_PARTY_NOTICES.md. Automated smoke
proves installation, not permission to redistribute those assets.

Stage every DLL in `scripts/release-dlls.txt` before packaging. Reconcile this
list with the release binaries' PE imports after toolchain updates. MSVC
helpers must be app-local even when the build host finds them in System32:
copy the listed CRT files from the toolchain's x64 Microsoft.VC143.CRT redist
directory together. The fresh-install gate rejects missing or extra DLLs.

`project(mc2 VERSION ...)` in `CMakeLists.txt` is the semantic release version.
Use that version for the release tag and folder; the runtime fingerprint
identifies the exact source commit. Do not infer a version from an old install.

| Place | What it carries | Bump action |
|---|---|---|
| `cmake/gen_build_fingerprint.py` → `build64/generated/build_fingerprint.h` | git SHA + dirty flag, embedded in the exe and printed as the `[BUILD_FINGERPRINT v1]` startup banner | automatic — but **commit before building**; a `-dirty` fingerprint is unattributable and `scripts/deploy_payload.py` warns on it |
| Release lane / deploy folder name (e.g. `<releases-dir>/mc2-win64-v0.1.1`) and the `DEPLOY` env consumed by `scripts/build_release.sh` | the human-facing version string | create a new lane per release; point `DEPLOY` at it |
| `CMakeLists.txt` project VERSION + GitHub Release tag/name | what users see | bump the project VERSION; tag `v<version>` |

Bump policy: patch (`v0.1.0` → `v0.1.1`) for fix rounds on the same feature
set; minor for a new feature wave; `-rc1` suffixes for candidate lanes that
may still be respun.

## 2. Per-release changelog template

Draft release notes as `.claude/RELEASE-NOTES-DRAFT-v<version>.md` while the
merge wave is in flight, then finalize into the GitHub Release body. Use this
shape:

```markdown
# MC2 Remastered v<version> — release notes

## Fixed GitHub issues
- **#NN** — one line: symptom -> fix (note any opt-in gate + default).

## Display / UI
## World rendering
## Vulkan backend            (drop sections that had no changes)
## Fixtures / tooling (modder- and dev-facing)

## Not in this release
- deferred items, with the branch they sit on and why.
```

Rules: every fixed issue gets its number; kill-switches state their
gate name and default (nothing ships default-OFF); staged-but-unmerged work goes under "Not in this
release" — never listed as shipped until re-verified against the merged tree.

## 3. End-to-end runbook

```
0. Land the merge wave. Re-verify every release-note bullet against the
   actual merged tree (a drafted bullet is a claim, not evidence).
1. Bump the CMake project VERSION before the cut. Commit everything, THEN build (RelWithDebInfo) — commit-first keeps
   build_fingerprint.h attributable. Build without the shared compile cache, in a tree of its own:
   `MC2_COMPILE_CACHE=0 MC2_NINJA_TREE=build64-release py -3 scripts/ninja_build.py mc2 mc2_asset_viewer mc2_mod_load`, and deploy
   from it (`--build-dir build64-release`); the cut refuses any other mc2.exe. Deploy to the release lane with
   scripts/deploy_payload.py (it verifies exe+shaders lockstep and refuses
   dirty fingerprints under --require-clean).
2. Smoke the deployed lane: py -3 scripts/run_smoke.py --tier tier1
   --duration 30 --keep-logs  (plus any release-specific click-throughs).
2a. Capture a Tracy perf baseline for the release (see §3a below).
3. Update release/RELEASE_README.md (version header, known-issues table) and finalize
   the changelog from the draft.
4. Tag: git tag v<version> && push the tag (user-gated).
5. Package: DEPLOY=<release lane> bash scripts/build_release.sh
   -> release_assets/mc2-base-ptN.zip (engine, gamedata, art, movies and paks,
   filled into the fewest parts under 1.95 GiB), mc2-campaigns-ptN.zip and SHA256SUMS.txt;
   the script verifies nothing leaked between zips and that INSTALL.txt, RELEASE_README.md
   and SHA256SUMS.txt name exactly the files produced (scripts/check_release_docs.py); the April 4x burn-in overlay is not shipped).
   Launch mc2.exe directly; the standalone launcher is retired. Example
   mods come from mods/examples/ and ship outside active mods/ so they
   cannot alter stock missions. No local deploy mods belong in the release.
   The cut archives the matching PDBs alongside the release evidence.
   No tree models ship (owner 12-05): build_release.sh empties data/model_overrides/ to a
   models.json with no overrides, and release_asset_guard.py rejects any data/model_overrides
   *.glb or *.mci, any cache/ directory and any *.vpb.
6. Gate: py -3 scripts/test_release_zip_install.py --zip-dir <OUTDIR>
   -> must PASS (exit 0). This is the zips-only install + smoke proof; see
   release-checklist.md for exit codes and why.
   Take release verification captures from the zip install via mc2.exe.
7. Archive release_install_manifest.csv + release_install_report.json
   alongside the published zips (provenance: exe sha + commit + zip set).
8. GitHub Release: create release on the tag, paste the changelog, upload the
   zips + the two manifest files. Include RELEASE_README.md content as the
   install instructions.
```

Steps 4 and 8 (tag push, publish) are user-gated — agents prepare, the
maintainer pulls the trigger.

Generate the download table and total from the cut with
`py -3 scripts/release_notes_table.py --zip-dir <OUTDIR>`.

### Incremental cut (a patch release from the previous zips; about 9 minutes)

Step 5 without re-encoding anything: the previous release's zips supply data, art, movies and campaigns; the
deploy supplies this build's `mc2.exe`, `crashpad_handler.exe` and `shaders/vulkan`.
Set `MC2_RELEASE_PRIOR_COMMIT` to the source commit of the previous zips so
the cut overlays repo data changed since that commit and drops data deleted since then.

```
DEPLOY=<install holding the release build> \
MC2_RELEASE_PRIOR_ZIPS=G:/mc2-releases/vulkan-0.1 \
MC2_RELEASE_PRIOR_COMMIT=<previous-release-commit> \
RELEASE_PAKS=G:/mc2-release-inputs/vulkan-0.1.1/paks \
MC2_OMNI_OBJECTS=G:/mc2-assets-src/campaign-sources/MechCommanderOmnitech/data/objects \
OUTDIR=G:/mc2-releases/vulkan-0.1.1 TMPDIR=<scratch drive with 30 GB free> \
bash scripts/build_release.sh
```

`MC2_OMNI_OBJECTS` is required in practice: without it the campaign repair cannot pull the Omnitech chassis tables
(atlas, bushwacker, ...) and `mc2-campaigns-pt2.zip` differs from the install-tested bytes (35 object files missing,
14 clan-wars missions clamped differently). The sand layer is staged from `G:/mc2-release-inputs/shoreline-sand`
(`MC2_RELEASE_LATE_DIR` overrides). Only `mc2-base-pt2.zip` (and the Linux tarball) change with the engine; the other
three zips can remain byte-identical across engine-only changes, so compare their SHA256 to the previous cut.

For one small, accepted change to a verified candidate, merge the change, run one
box build/unit/smoke-lite pass and one PC build, then repack incrementally. Verify
the required zips with `py -3 scripts/test_release_zip_install.py --zip-dir <OUTDIR> --base-only`.
This path skips the full re-gate.

## 3a. Per-release Tracy perf baseline

Every release gets a Tracy baseline so later releases can be regression-checked
against it. Capture Vulkan at the canonical pose and store the
result under `release_assets/<version>/tracy/`:

```
py -3 tools/tracy_capture_compare.py baseline \
    --install <deployed release folder, e.g. <releases-dir>/mc2-win64-v0.1.1> \
    --name v<version> --out-dir release_assets/v<version>/tracy
```

This writes `.tracy` traces plus `baseline.json` + `summary.md`
(frames, fps, per-zone means) into that dir. `release_assets/` is gitignored, so
archive the `summary.md` + `baseline.json` alongside the published zips (step 7)
as the perf provenance for the release — the multi-MB `.tracy` files stay local.

Hygiene is baked in: uncapped (`MC2_FPS_CAP=0`), free-timestep, no
`MC2_VK_PRESENT_VERIFY`. Vulkan is mandatory; there is no GL fallback.
Full details and the `regress` cross-check against a
prior release's baseline: [tracy-harness.md](tracy-harness.md).

## 3b. Linux-hosted beta builds

Build from a clean, committed checkout. Use the same revision for both
platforms and keep the generated shaders with their executable.

### Linux x86-64

On the Linux box, the native build and doctest commands from the lane checkout
are:

```powershell
py -3 tools/box_run.py --gpu 0 build unit
```

The box configures Ninja with Clang 20 and `RelWithDebInfo`. In its configured
source tree, build the portable editor with
`cmake --build build64-ninja --target EditorShell`. Package the resulting
`Mission Editor Shell` as the WIP editor.

Use a gzip-compressed tarball for the Ubuntu 24.04 x86-64 beta. It preserves
executable permissions and can be extracted with standard tools without a
FUSE dependency. The native vcpkg triplet links SDL3 and SDL3_mixer statically.
The host supplies the Vulkan loader and driver, FFmpeg 6, libc++, libc++abi,
libunwind, libatomic, and libcurl.

Assemble in a fresh directory from the release-reviewed stock install. Run
`python3 scripts/release_asset_guard.py "$stage"` on the loose inputs before
packing. Keep local mods out of the stage. Run
the following from the source root with Python 3.14, NumPy, and Pillow:

```bash
PYTHONPATH=scripts python3.14 tools/mc2pak.py pack --install "$stage"
PYTHONPATH=scripts python3.14 tools/assets/pack_assets.py build "$stage" "$packed"
python3 tools/assets/apply_pack.py "$stage" "$packed"
cmake --install build64-ninja --prefix "$stage" --component LinuxBeta
```

Carry the stock FSTs for the compatibility fallback and
the reviewed files outside the packer's coverage. Include `mc2`, its shaders,
the editor, `crashpad_handler`, `EULA.txt`, `license.txt`, `LICENSES.md`, and
`THIRD_PARTY_NOTICES.md`. The install component places the launcher and license
files beside `mc2`. Archive the final stage with
`tar --format=posix -I 'gzip -1' -cf mc2-linux-x86_64.tar.gz -C "$stage" .`.

To cut the tarball from the release zips instead (the same paks and campaigns
Windows ships, no second data set), run
`python3 scripts/build_release_linux.py --zip-dir <release zips> --linux-install <dir with mc2, crashpad_handler, shaders/vulkan> --out <dir>`.
`--editor <Mission Editor Shell>` adds the WIP editor and `--bundle-data` unpacks the
shared data zips into one self-contained tarball. It drops the Windows binaries,
DLLs and guides, writes `INSTALL-LINUX.txt` and a sha256 manifest, and runs
`release_asset_guard.py` on the finished tarball, which also rejects any ELF image
other than `mc2`, `crashpad_handler` and `Mission Editor Shell`. `build_release.sh`
calls it when `LINUX_INSTALL` is set and writes the tarball beside the zips in `$OUTDIR`
(`mc2-linux-x86_64.tar.gz`), then runs `scripts/test_linux_clean_install.py` on the box.

Options and ImGui settings are stored under `$XDG_CONFIG_HOME/mechcommander2` (default
`~/.config/mechcommander2`). Saves are under
`$XDG_DATA_HOME/mechcommander2/savegame` (default
`~/.local/share/mechcommander2/savegame`). Existing Linux saves can be copied
there from the prior `.mechcommander2/savegame` directory. Cooked caches and
diagnostics use `$XDG_CACHE_HOME/mechcommander2` and
`$XDG_STATE_HOME/mechcommander2` (defaults `~/.cache/mechcommander2` and
`~/.local/state/mechcommander2`).

### Windows x86-64 from Linux

Provision the Microsoft headers and import libraries with [xwin](https://github.com/Jake-Shadle/xwin)
and use [LLVM's WinMsvc toolchain](https://github.com/llvm/llvm-project/blob/llvmorg-20.1.8/llvm/cmake/platforms/WinMsvc.cmake)
with native Clang, LLD, and LLVM resource tools. The Windows vcpkg triplet must
chainload that toolchain and disable its Visual Studio environment discovery.
Keep the Windows target dependencies separate from the Linux triplet. Set
`cross` to an absolute scratch path without spaces, `vcpkg` to the repository's
pinned vcpkg checkout, and `vulkan` to the Linux Vulkan SDK root.

```bash
xwin --accept-license splat --output "$cross/sdk" \
  --use-winsysroot-style --preserve-ms-arch-notation
llvm_platforms=https://raw.githubusercontent.com/llvm/llvm-project/llvmorg-20.1.8/llvm/cmake/platforms
for file in WinMsvc.cmake ClangClCMakeCompileRules.cmake; do
  curl -fLsS "$llvm_platforms/$file" -o "$cross/$file"
done
mkdir -p "$cross/triplets"
ln -s "$cross"/sdk/"Windows Kits"/10/Include/* "$cross/rc-include"
ln -s "$cross"/sdk/VC/Tools/MSVC/*/include "$cross/crt-include"
ln -s "$PWD/3rdparty/glm/glm" "$cross/crt-include/glm"
rc_flags="-I$cross/rc-include/um -I$cross/rc-include/shared -I$cross/rc-include/ucrt -I$cross/crt-include"
curl -fLsS https://raw.githubusercontent.com/KhronosGroup/Vulkan-Loader/v1.4.350/loader/vulkan-1.def \
  -o "$cross/vulkan-1.def"
/usr/lib/llvm-20/bin/llvm-dlltool -m i386:x86-64 -d "$cross/vulkan-1.def" -l "$cross/vulkan-1.lib"
cat >"$cross/llvm-rc.sh" <<'EOF'
#!/bin/sh
set -eu
root=$(dirname "$0")
set -- "$root"/sdk/"Windows Kits"/10/Include/* "$@"
sdk=$1
shift
exec /usr/lib/llvm-20/bin/llvm-rc /C 1252 /I "$sdk/um" /I "$sdk/shared" /I "$sdk/ucrt" "$@"
EOF
chmod +x "$cross/llvm-rc.sh"
cat >"$cross/triplets/x64-windows.cmake" <<EOF
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE dynamic)
set(VCPKG_LIBRARY_LINKAGE dynamic)
set(VCPKG_BUILD_TYPE release)
set(VCPKG_LOAD_VCVARS_ENV OFF)
set(VCPKG_CHAINLOAD_TOOLCHAIN_FILE "$cross/WinMsvc.cmake")
set(VCPKG_CMAKE_CONFIGURE_OPTIONS
    -DLLVM_NATIVE_TOOLCHAIN=/usr/lib/llvm-20
    -DLLVM_WINSYSROOT=$cross/sdk
    -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL
    -DCMAKE_RC_COMPILER=$cross/llvm-rc.sh
    "-DCMAKE_RC_FLAGS=$rc_flags"
    -DHOST_ARCH=x86_64)
EOF
cmake -S . -B build-win-beta -G Ninja \
  -DCMAKE_SYSTEM_NAME=Windows -DCMAKE_BUILD_TYPE=RelWithDebInfo -DMC2_IMGUI=ON \
  -DCMAKE_POLICY_DEFAULT_CMP0091=NEW -DCMAKE_TRY_COMPILE_CONFIGURATION=RelWithDebInfo \
  -DCMAKE_TOOLCHAIN_FILE="$vcpkg/scripts/buildsystems/vcpkg.cmake" \
  -DVCPKG_CHAINLOAD_TOOLCHAIN_FILE="$cross/WinMsvc.cmake" \
  -DVCPKG_OVERLAY_TRIPLETS="$cross/triplets" -DVCPKG_TARGET_TRIPLET=x64-windows \
  -DVCPKG_HOST_TRIPLET=x64-linux -DVCPKG_MANIFEST_DIR="$PWD/3rdparty" \
  -DLLVM_NATIVE_TOOLCHAIN=/usr/lib/llvm-20 -DLLVM_WINSYSROOT="$cross/sdk" \
  -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL "-DCMAKE_RC_FLAGS=$rc_flags" \
  -DHOST_ARCH=x86_64 -DCMAKE_RC_COMPILER="$cross/llvm-rc.sh" \
  -DVulkan_LIBRARY="$cross/vulkan-1.lib" -DVulkan_INCLUDE_DIR="$vulkan/include" \
  -DCMAKE_EXE_LINKER_FLAGS_RELWITHDEBINFO='/debug /INCREMENTAL:NO /DEFAULTLIB:gdi32.lib' \
  -DCMAKE_C_FLAGS_RELWITHDEBINFO='/O2 /Z7 /DNDEBUG /clang:-flto=thin' \
  -DCMAKE_CXX_FLAGS_RELWITHDEBINFO='/O2 /Z7 /DNDEBUG /clang:-flto=thin /clang:-Wno-enum-enum-conversion'
cmake --build build-win-beta --target mc2
```

The shared FP contract applies `/fp:precise` and
`/clang:-ffp-contract=off`. Keep fast math disabled. Package the Windows
executable with its matching shaders, DLLs, portable editor, and the same
license files. Reseed the farm harness with `tools/farm/host.py reseed`, then
submit smoke-lite with the cross-built executable and check its fingerprint.
The Windows farm smoke is the release verification step.

## 4. References

- [release-checklist.md](release-checklist.md) — the zip gate in detail
  (why zips-only, manifest schema, exit codes).
- `scripts/build_release.sh` — packaging recipe (reads `DEPLOY`, `SRCDATA`,
  `OUTDIR`).
- `scripts/test_release_zip_install.py` — the release gate.
- `scripts/deploy_payload.py` — canonical deploy (exe+shader lockstep,
  manifest, dirty-fingerprint guard).
- [data-provenance.md](data-provenance.md) — what game data ships and where
  it came from.
- [tracy-harness.md](tracy-harness.md) — the Tracy perf harness and the
  per-release baseline command (step 2a / §3a).

## 4. Signed installer parts (not part of the zip release)

`scripts/make_release_manifest.py` builds signed, split release parts from a deployed install and never publishes anything; `scripts/installer/mc2_setup.py` is the matching installer. The `scripts/build_release.sh` zip flow above does not call either. If you use it: Python 3.14 plus `cryptography`, `MC2_RELEASE_SIGNING_KEY` naming an external Ed25519 PEM key (keep it outside the checkout and reuse it across updates so existing installers can authenticate), a new output directory per release, and rehearse over loopback before publishing. The old runbook is archived at [archive/RELEASING.md](archive/RELEASING.md).
