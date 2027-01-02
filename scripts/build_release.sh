#!/usr/bin/env bash
# build_release.sh — package release zips from a deployed install + mc2srcdata.
#
# Why this script exists: v0.2 shipped without the burnin_4x overlay, which made
# terrain colormaps blurry (every per-mission .burnin.tga was at stock resolution
# instead of 4× upscaled). The packaging step had been done manually and the
# overlay was forgotten. This script codifies the recipe so it cannot regress.
#
# Output: zips in release_assets/ plus SHA256SUMS.txt. The base game (engine, gamedata, art, movies and every pak) is
# filled into the fewest mc2-base-ptN.zip parts that each stay under GitHub's 2 GiB asset cap (scripts/release_packer.py,
# 1.95 GiB target); the community campaigns are filled into mc2-campaigns-ptN.zip the same way. The April 4x burn-in
# overlay is no longer shipped (owner 12-04: never loaded, the .burnin.jpg colormap wins; the stock-res burnins inside
# stock.mc2pak remain the fallback). INSTALL.txt and RELEASE_README.md are rendered from the real parts and ride in
# mc2-base-pt1.zip; scripts/check_release_docs.py fails the cut if any document names a file the output lacks.
#
# Inputs:
#   $DEPLOY  — full deployed install (mc2.exe + data/ + *.fst). Default:
#              A:/Games/mc2-opengl/mc2-win64-v0.2
#   $SRCDATA — mc2srcdata tree. Default: A:/Games/mc2-srcdata
#   $OUTDIR  — where zips land. Default: <repo>/release_assets
#
# Re-running is safe: the set is cut beside $OUTDIR and replaces it only after every guard passes.

set -euo pipefail

if [ "${1:-}" = "-h" ] || [ "${1:-}" = "--help" ]; then
    cat <<'HELP'
build_release.sh: package the release zips from a staged install (configuration is by environment, see the header of this file).

Pipeline seed (Windows cut; always present: recorded by the cut itself unless you opt out):
  (nothing set)             the cut records the seed by playing $DEPLOY (tools/record_pipeline_seed.py; needs a GPU), then checks it against the staged exe.
  MC2_RELEASE_SEED_MANIFEST=<pipeline_recipes.bin>  or bring a manifest recorded by THIS build's exe. The cut recomputes the staged exe's
                            pipeline fingerprint (exe_def), refuses a manifest from any other build, and ships it as
                            shaders/vulkan/pipeline_recipes.seed so the first mission load does not wait on a driver-cold compile.
  MC2_RELEASE_NO_SEED=1     explicit opt-out: ship without a seed (and drop any stale seed from the install).

Remastered Trees (required choice):
  MC2_RELEASE_TREE_PACK=<dir>  the cooked tree pack (manifest.json + GLB/KTX2, e.g. E:/mc2-live/release-inputs/tree-maker-2/pack-v2); staged under
                            data/tree_maker with the repo's mapping.json and verified by release_asset_guard.
  MC2_RELEASE_TREE_PACK=none   cut without a pack on purpose (data/tree_maker is removed). Unset = the cut stops before any work.

New trees (required):
  MC2_RELEASE_CANOPY_PACK=<dir>  the remastered-trees folder; every file is checked against scripts/release-canopy-pack.sha256 and
                            staged under mods/remastered-trees.

Baked ground detail (required):
  MC2_BAKED_DETAIL_SRC=<dir>   the ten files of tools/mc2texcook/baked_detail_set.sha256 (not in git; restore them with
                            scripts/restore_release_inputs.py --loose-pak <v0.4 paks/loose.mc2pak>). Each is checked against its pin
                            before any work and staged under data/terrain_layers/baked; unset, missing or wrong = the cut stops.

Mission Editor (Windows cut; always built here):
  The supported editor is inside mc2.exe (mc2.exe --editor). The cut builds the small launcher for it (target mc2_editor_launcher via
  scripts/ninja_build.py in this repo's build64-release tree, which has no compile cache) from the release commit and stages it as "Mission Editor.exe" (the game icon and
  the project version resource); run-editor.bat starts the same thing. The legacy standalone editor (EditRel) is no longer shipped. The cut
  fails unless the staged "Mission Editor.exe" is that launcher with a clean fingerprint equal to mc2.exe's, and unless mc2.exe
  itself is the one built in build64-release (scripts/check_release_editor.py).
                                 (the cut prints a warning; never use it for a normal release).
HELP
    exit 0
fi


REPO="$(cd "$(dirname "$0")/.." && pwd)"
if [ "$(uname -s)" = Darwin ]; then
    : "${DEPLOY:?Set DEPLOY to the staged macOS install}"
    OUTDIR="${OUTDIR:-$REPO/release_assets}"
    [ "$(uname -m)" = arm64 ] || { echo "The macOS release requires Apple Silicon"; exit 1; }
    for file in mc2 crashpad_handler; do
        [ -x "$DEPLOY/$file" ] || { echo "Missing executable: $DEPLOY/$file"; exit 1; }
        lipo "$DEPLOY/$file" -verify_arch arm64
    done
    [ -d "$DEPLOY/shaders/vulkan" ] || { echo "Missing Vulkan shaders"; exit 1; }
    STAGE=$(mktemp -d)
    trap 'rm -rf "$STAGE"' EXIT
    cp "$DEPLOY/mc2" "$DEPLOY/crashpad_handler" "$STAGE/"
    mkdir -p "$STAGE/shaders/vulkan" "$OUTDIR"
    cp "$DEPLOY"/shaders/vulkan/*.spv "$STAGE/shaders/vulkan/"
    # the water's loose foam texture and its provenance, and the remaster string catalogue the menus and pause screen read
    [ "$(wc -c < "$REPO/shaders/shore_foam.rgba")" -eq 1048576 ] || { echo "shaders/shore_foam.rgba must be 1048576 bytes"; exit 1; }
    cp "$REPO/shaders/shore_foam.rgba" "$REPO/shaders/PROVENANCE" "$STAGE/shaders/"
    mkdir -p "$STAGE/data" && cp -R "$REPO/data/defs" "$STAGE/data/defs"
    cp "$REPO/release/RELEASE_README_MACOS.md" "$STAGE/README.md"
    cp "$REPO/LICENSE" "$REPO/release/notices/CREDITS.txt" "$REPO/release/notices/EULA.txt" \
       "$REPO/release/notices/LICENSES.md" "$REPO/release/notices/microsoft-files.txt" "$REPO/release/notices/THIRD_PARTY_NOTICES.md" "$REPO/release/notices/THIRD_PARTY_NOTICES.txt" "$STAGE/"
    cp -r "$REPO/release/licenses" "$STAGE/licenses"
    ditto -c -k "$STAGE" "$OUTDIR/mc2-remastered-engine-macos-arm64.zip"
    exit 0
fi

: "${DEPLOY:?Set DEPLOY to the clean, unpacked release staging install}"
SRCDATA="${SRCDATA:-A:/Games/mc2-srcdata}"
OUTDIR="${OUTDIR:-$REPO/release_assets}"
RELEASE_PAKS="${RELEASE_PAKS:-A:/Games/mc2-opengl/mc2-win64-v0.4/paks}"
SEVENZIP="${SEVENZIP:-/c/Program Files/7-Zip/7z.exe}"
# MC2_RELEASE_PRIOR_ZIPS=<dir of the previous release's zips> cuts INCREMENTALLY (owner 12-05: no re-encode, no full rebuild):
# $DEPLOY then only supplies this build's mc2.exe, crashpad_handler.exe, mc2res_64.dll and shaders/ (system.cfg and the loose shaders/
# files come from the repo); the previous release's data, art, movies,
# engine files and campaigns are reused, RELEASE_PAKS supplies the recooked loose/stock paks plus pack-manifest.json, and the
# only campaign change is scripts/release_incremental.py's content-warning repair. MC2_OMNI_OBJECTS = the Omnitech data/objects
# dir (optional; a campaign that needs a chassis table the stock base lacks takes it from there).
PRIOR_ZIPS="${MC2_RELEASE_PRIOR_ZIPS:-}"
# MC2_RELEASE_BASE_ONLY=1 cuts the base zips without importing or packaging any campaign (size work on the base payload).
if [ "${MC2_RELEASE_BASE_ONLY:-0}" != "1" ] && [ -z "$PRIOR_ZIPS" ]; then
    : "${MC2_CAMPAIGN_SOURCES:?Set MC2_CAMPAIGN_SOURCES to the prepared source directory in docs/release-campaigns.md}"
fi

# Pipeline seed (see --help): a Windows cut either brings a manifest recorded by this exe or says explicitly that it ships none.
SEED_MANIFEST="${MC2_RELEASE_SEED_MANIFEST:-}"
if [ "${MC2_RELEASE_NO_SEED:-0}" = "1" ]; then
    echo "[seed] MC2_RELEASE_NO_SEED=1: this cut ships WITHOUT a pipeline seed (first mission load compiles cold)"
    SEED_MANIFEST=""
elif [ -z "$SEED_MANIFEST" ]; then
    # Every cut records its own seed (a seed from any other build is refused below, so a hand-carried one can never be stale).
    SEED_MANIFEST="AUTO"; echo "[seed] no MC2_RELEASE_SEED_MANIFEST: this cut records the seed itself by playing \$DEPLOY (tools/record_pipeline_seed.py)"
elif [ ! -f "$SEED_MANIFEST" ]; then
    echo "[seed] FAIL: MC2_RELEASE_SEED_MANIFEST not found: $SEED_MANIFEST"; exit 1
fi
[ -d "$DEPLOY" ]   || { echo "DEPLOY not found: $DEPLOY"; exit 1; }
# Fail closed before any work: no tree pack choice would ship the previous trees, no baked set the old ground.
: "${MC2_RELEASE_TREE_PACK:?set MC2_RELEASE_TREE_PACK to the cooked tree pack directory, or none to cut without one}"
py -3 "$REPO/scripts/release_incremental.py" require-baked
: "${MC2_RELEASE_CANOPY_PACK:?set MC2_RELEASE_CANOPY_PACK to the remastered-trees folder pinned in scripts/release-canopy-pack.sha256}"
if [ -n "$PRIOR_ZIPS" ]; then
    [ -d "$PRIOR_ZIPS" ] || { echo "MC2_RELEASE_PRIOR_ZIPS not found: $PRIOR_ZIPS"; exit 1; }
    # Fail closed before any work: a cut without the Omnitech object tables silently yields a different campaigns zip.
    py -3.14 "$REPO/scripts/release_incremental.py" require-omni ${MC2_OMNI_OBJECTS:+--omni "$MC2_OMNI_OBJECTS"}
    [ -f "$RELEASE_PAKS/pack-manifest.json" ] || { echo "RELEASE_PAKS needs the recook's pack-manifest.json: $RELEASE_PAKS"; exit 1; }
    for need in mc2.exe crashpad_handler.exe mc2res_64.dll shaders/vulkan; do
        [ -e "$DEPLOY/$need" ] || { echo "DEPLOY is missing $need (incremental cut: DEPLOY supplies the build output)"; exit 1; }
    done
else
    [ -f "$DEPLOY/mission.fst" ] || { echo "DEPLOY is missing stock mission.fst for Magic Enhanced AI"; exit 1; }
    [ -d "$SRCDATA" ]  || { echo "SRCDATA not found: $SRCDATA"; exit 1; }
fi
[ -x "$SEVENZIP" ] || { echo "7z not at: $SEVENZIP"; exit 1; }
[ -f "$RELEASE_PAKS/stock.mc2pak" ] && [ -f "$RELEASE_PAKS/loose.mc2pak" ] || {
    echo "RELEASE_PAKS must contain stock.mc2pak and loose.mc2pak: $RELEASE_PAKS"
    exit 1
}
LANE_DIR=""
if [ -n "$PRIOR_ZIPS" ]; then
    # The release lane is the previous release unpacked with this build laid over it; every later step packages it as a normal DEPLOY.
    # Before the first byte: the unpacked lane takes 8 GB or more. Exit 1 of the check is a warning, 2 and 3 are a stop (disk_guard below).
    rc=0; py -3 "$REPO/scripts/check-disk-space.py" --path "${TMPDIR:-/tmp}" --need-gb 12 --label "previous release unpacked (mktemp -d)" || rc=$?
    [ "$rc" -le 1 ] || { echo "[build_release] ABORT: no room to unpack the previous release; nothing was written."; exit 1; }
    LANE_DIR="$(mktemp -d)"
    trap 'rm -rf "$LANE_DIR"' EXIT   # replaced by the wider trap once the staging tree exists
    CAMP_DIR="$LANE_DIR/campaigns"
    py -3.14 "$REPO/scripts/release_incremental.py" lane --prior "$PRIOR_ZIPS" --engine "$DEPLOY" \
        --lane "$LANE_DIR/lane" --camp "$CAMP_DIR" --prior-commit "${MC2_RELEASE_PRIOR_COMMIT:?set MC2_RELEASE_PRIOR_COMMIT to the commit the previous release was cut from}"         --tree-pack "$MC2_RELEASE_TREE_PACK"
    ENGINE_DIR="$DEPLOY"   # the staging the caller gave: release_update.py build reads mc2_updater.exe from it
    DEPLOY="$LANE_DIR/lane"
fi
if [ -f "$DEPLOY/paks/loose.mc2pak" ]; then
    # A deployed install carries the pinned 6.5 GB paks/loose.mc2pak (scripts/pak-pin.json). A full cut would have to re-split it into
    # <= 1900 MiB release paks (pack_assets.pack_release_loose) to fit GitHub's 2 GiB asset cap, and the pinned pak is never rewritten
    # (owner 12-17). The cut that reuses paks byte-for-byte is the incremental one (MC2_RELEASE_PRIOR_ZIPS, release_incremental stage_paks).
    echo "DEPLOY contains packed overrides (the pinned loose.mc2pak). A full cut would re-split that pak; cut incrementally with"
    echo "MC2_RELEASE_PRIOR_ZIPS (paks reused byte-for-byte) or stage the unpacked release inputs."
    exit 1
fi

py -3 - "$REPO" "$DEPLOY/mc2.exe" <<'PY'
import sys
from pathlib import Path

repo, exe = map(Path, sys.argv[1:])
sys.path.insert(0, str(repo / 'scripts'))
from test_release_zip_install import verify_binary_head

sys.exit(verify_binary_head(exe))
PY

# ---------------------------------------------------------------------------
# The Mission Editor ships with every cut freshly built (owner 2026-12-06: "it should always be current"); it used to be a stale copy
# carried in $DEPLOY. Built from $REPO's HEAD, the same commit verify_binary_head just required of mc2.exe.
echo "[editor] building the editor launcher at $(git -C "$REPO" rev-parse --short=12 HEAD)"
(cd "$REPO" && MC2_COMPILE_CACHE=0 MC2_NINJA_TREE=build64-release py -3 scripts/ninja_build.py mc2_editor_launcher)
# $DEPLOY is written below: a dev install (it holds .deployed_manifest.csv) must never be it. The 12-08 cut most likely wrote this
# launcher over v0.4's Mission Editor.exe, which left the install manifest and its seed disagreeing with the exe on disk.
[ ! -e "$DEPLOY/.deployed_manifest.csv" ] || { echo "[editor] FAIL: DEPLOY is a deployed dev install ($DEPLOY has .deployed_manifest.csv); stage a release lane and point DEPLOY at it"; exit 1; }
cp "$REPO/build64-release/out/tools/editor_launcher/Mission Editor Launcher.exe" "$DEPLOY/Mission Editor.exe"
# 1560: the update helper the game starts (from its copy in .mc2-update/<version>/), built from the same commit, shipped beside mc2.exe.
echo "[updater] building mc2_updater at $(git -C "$REPO" rev-parse --short=12 HEAD)"
(cd "$REPO" && MC2_COMPILE_CACHE=0 MC2_NINJA_TREE=build64-release py -3 scripts/ninja_build.py mc2_updater)
cp "$REPO/build64-release/out/tools/mc2_updater/mc2_updater.exe" "$DEPLOY/mc2_updater.exe"
# An incremental cut builds in a temporary lane that is deleted on exit: the freshly built updater goes into the engine staging too.
if [ -n "${ENGINE_DIR:-}" ] && [ "$ENGINE_DIR" != "$DEPLOY" ]; then cp "$DEPLOY/mc2_updater.exe" "$ENGINE_DIR/mc2_updater.exe"; fi
# This also refuses a staged mc2.exe that build64-release did not make: a release never holds objects of the shared compile cache.
py -3 "$REPO/scripts/check_release_editor.py" "$DEPLOY"
# $DEPLOY (never a dev install, checked above) plays for the pipeline seed below: it must hold the baked ground the release
# ships, a key of the terrain pipelines.
py -3 "$REPO/scripts/release_incremental.py" require-baked --data-parent "$DEPLOY"

# ---------------------------------------------------------------------------
# BEAUTY-SIDECAR-INSTALL-GATE-1 (2026-07-30 uninstalled-cook audit)
# ---------------------------------------------------------------------------
# THE v0.5.2 BUG, exactly: this script packages whatever is in $DEPLOY/data.
# docs/RELEASE-PROCESS.md tells you to create a NEW lane per release and point
# $DEPLOY at it -- but deploy_payload.py carries exe/shaders/manifest only and
# deliberately never walks data/missions/*.beauty/. So a fresh release lane
# starts with ZERO terrain-beautify sidecars, and the only thing that ever put
# them in a lane was a MANUAL copy someone remembered to run. v0.5.2 was cut
# from releases/mc2-win64-v0.5.1 and shipped 0 of them. Nothing failed: the
# engine loaders fopen(), miss, log one line, carry on -- and
# MC2_WATER_SHORE_MASK (default-ON) degrades to a complete no-op.
#
# Runs BEFORE any byte is written so a bad lane costs seconds, not an 18 GB
# re-cut. Fix with:
#   py -3 scripts/check-beauty-sidecars.py --target "$DEPLOY" --install
# MC2_RELEASE_SKIP_SIDECAR_GATE=1 is a deliberate, loud escape hatch for a cut
# that genuinely ships no mission content.
if [ "${MC2_RELEASE_SKIP_SIDECAR_GATE:-0}" = "1" ]; then
    echo "[sidecars] WARNING: MC2_RELEASE_SKIP_SIDECAR_GATE=1 -- cooked-sidecar"
    echo "[sidecars]          install gate BYPASSED for $DEPLOY"
elif ! py -3 "$REPO/scripts/check-beauty-sidecars.py" --target "$DEPLOY"; then
    echo "[sidecars] FAIL — \$DEPLOY is missing cooked terrain-beautify sidecars."
    echo "[sidecars]        \$DEPLOY = $DEPLOY"
    echo "[sidecars]        Packaging now would ship a release whose .beauty"
    echo "[sidecars]        loaders all miss silently. Install them first:"
    echo "[sidecars]          py -3 scripts/check-beauty-sidecars.py --target \"\$DEPLOY\" --install"
    exit 1
fi

# ---------------------------------------------------------------------------
# DISK-GUARD-1 (2026-07-29 ENOSPC incident)
# ---------------------------------------------------------------------------
# Runs BEFORE mkdir -p / mktemp -d, i.e. before the first byte is written. A
# full re-cut peaks around 18.2 GB of zips, plus a staging tree that holds a
# second copy of the burnin overlay. OUTDIR and $TMPDIR can be on different
# volumes, so both are checked separately.
#
# CRITICAL (exit 3) is FATAL here, not advisory. A 7z run that hits ENOSPC
# mid-stream leaves a truncated zip that still looks like a file -- exactly the
# silent-corruption mode that cost four lanes their work. LOW (exit 1) warns
# and proceeds; the guard has already printed the detail.
#
# DISK-GUARD-3: a guard that cannot RUN is also fatal, not a shrug. Only rc 0
# (OK) and rc 1 (LOW) let the cut proceed; everything else -- CRITICAL, the
# guard's own ERROR, a missing check-disk-space.py (python exits 2), a missing
# `py` launcher (127) -- aborts. Failing open on a missing dependency retires
# the protection at exactly the moment the checkout is in an unverified state.
disk_guard() {   # $1=path  $2=need-gb  $3=label
    set +e
    py -3 "$REPO/scripts/check-disk-space.py" --path "$1" --need-gb "$2" --label "$3"
    local rc=$?
    set -e
    if [ "$rc" -eq 3 ] || [ "$rc" -eq 2 ]; then
        echo "[build_release] ABORT: insufficient free space for $3 — nothing was written."
        echo "[build_release] Reclaim first (.claude/DISK-RECLAIM-PLAN.md), then re-run."
        exit 1
    fi
    if [ "$rc" -ne 0 ] && [ "$rc" -ne 1 ]; then
        echo "[build_release] ABORT: free-space guard failed to run for $3 (exit $rc)."
        echo "[build_release] Refusing to cut a release UNGUARDED — a 7z run that hits"
        echo "[build_release] ENOSPC leaves a truncated zip that still looks like a file."
        exit 1
    fi
    return 0
}
# The whole zip set is cut into a fresh sibling directory and promoted over $FINAL_OUTDIR only after every guard has passed:
# a failed re-cut leaves the previous release set untouched, and zips of a part this cut does not make (art) cannot survive.
FINAL_OUTDIR="$OUTDIR"
CUT_DIR="$FINAL_OUTDIR.cut"
OUTDIR="$CUT_DIR"
rm -rf "$CUT_DIR"
# The previous set stays until promotion, so both sets share the volume for a while.
disk_guard "$FINAL_OUTDIR"    40 "release re-cut (old set kept beside the new one)"
disk_guard "${TMPDIR:-/tmp}"   8 "release staging tree (mktemp -d)"

mkdir -p "$OUTDIR"

promote_release_set() {   # $1=fresh cut dir  $2=release dir: replace the old set with the new one
    local new="$1" final="$2" f
    mkdir -p "$final"
    for f in "$final"/*.zip; do
        [ -e "$f" ] && [ ! -e "$new/${f##*/}" ] && rm -f "$f"
    done
    rm -rf "$final/import-logs" "$final/release_install_manifest.csv" "$final/release_install_report.json"
    for f in "$new"/*; do
        [ -e "$f" ] && mv -f "$f" "$final/"
    done
    rmdir "$new"
}

# Per-mission HDRI skies (owner 12-08 "yes B and D"): the cooked 8K BC6H tiers go into $DEPLOY/data/hdr so the packer carries them
# (pack_assets.is_release_excluded_sky keeps *_8k/_4k.ktx2 and drops the 16K masters). Manifest-verified, never hand-copied.
py -3 "$REPO/scripts/install_sky_tiers.py" "$DEPLOY" --tier "${MC2_RELEASE_SKY_TIER:-8}" || { echo "[sky] FAIL: sky tiers not installable"; exit 1; }
# The new trees lie in the played install too: the pipeline seed below must record their shaders.
py -3 "$REPO/scripts/release_incremental.py" canopy-pack --pack "$MC2_RELEASE_CANOPY_PACK" --dest "$DEPLOY"

# Stage a clean tree we can shape, so we can exclude stock-resolution burnins
# from gamedata without touching the deployed install.
STAGE="$(mktemp -d)"
trap 'rm -rf "$STAGE" "$CUT_DIR" ${LANE_DIR:+"$LANE_DIR"}' EXIT   # a cut that fails before promotion leaves nothing behind

py -3 - "$REPO" "$DEPLOY" "$STAGE/engine" <<'PY'
import os
import shutil
import sys
from pathlib import Path

repo, deploy, engine = map(Path, sys.argv[1:])
sys.path.insert(0, str(repo / 'scripts'))
from deploy_payload import magic_brain_payload

profile = magic_brain_payload(repo, deploy)
if os.environ.get('MC2_RELEASE_PRIOR_ZIPS'):
    # An incremental cut has no stock mission.fst to regenerate the warrior brains from: the previous release's generated
    # warriors stay, and the repo's tracked profile files (mod.json, corebrain.abx) are laid over them.
    have = {relative for _, relative, _ in profile}
    prior = deploy / 'mods/magic-brain-1.45'
    profile += [(str(p), 'mods/magic-brain-1.45/' + p.relative_to(prior).as_posix(), 'support')
                for p in sorted(prior.rglob('*')) if p.is_file()
                and 'mods/magic-brain-1.45/' + p.relative_to(prior).as_posix() not in have]
required = {'mods/magic-brain-1.45/mod.json', 'mods/magic-brain-1.45/data/missions/corebrain.abx'}
paths = {relative for _, relative, _ in profile}
if not required <= paths or not any('/warriors/' in path for path in paths):
    sys.exit('[engine] FAIL: incomplete Magic Enhanced AI profile')
for source, relative, _ in profile:
    target = engine / relative
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source, target)
# New Campaign starts with these two gameplay packs on (code/game_rules.h newCampaignDefaults), so they ship active in
# mods/ from the repo tree like the brain profile; a missing one would silently drop the defaults the owner chose.
import subprocess
for pack, needed in (('magic-ballistic-weapons', 'data/objects/compbas.csv'), ('magic-gamesys-tweaks', 'data/missions/gamesys.fit')):
    tracked = subprocess.run(['git', '-C', str(repo), 'ls-files', '-z', '--', f'mods/{pack}'],
                             check=True, capture_output=True).stdout.decode().split('\0')
    files = [name for name in tracked if name and (repo / name).is_file()]
    if f'mods/{pack}/mod.json' not in files or f'mods/{pack}/{needed}' not in files:
        sys.exit(f'[engine] FAIL: incomplete {pack} default pack')
    for name in files:
        target = engine / name
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(repo / name, target)
shutil.copyfile(repo / 'release/notices/THIRD_PARTY_NOTICES.txt', engine / 'THIRD_PARTY_NOTICES.txt')
PY
py -3 "$REPO/scripts/release_incremental.py" canopy-pack --pack "$MC2_RELEASE_CANOPY_PACK" --dest "$STAGE/engine"

# ---------- gamedata (packed into mc2-base-ptN.zip) ----------
# Everything in DEPLOY/data/ except loose burnin .tga (never shipped; stock.mc2pak carries the stock-res fallback)
# and movies/*.BIK (now in the mc2-base-ptN.zip parts). Root FSTs are import inputs;
# their verified stock pak is the only archive representation shipped.
echo "[gamedata] staging"
mkdir -p "$STAGE/gamedata"
cp -r "$DEPLOY/data" "$STAGE/gamedata/"
# MC2_RELEASE_TREE_PACK=<cooked tree pack dir> (e.g. E:/mc2-live/release-inputs/tree-maker-2/pack-v2) ships the Remastered Trees under
# data/tree_maker (an incremental cut stages it in the lane step above); none omits the pack on purpose (checked at the top).
if [ "$MC2_RELEASE_TREE_PACK" = "none" ]; then
    rm -rf "$STAGE/gamedata/data/tree_maker"
elif [ -z "$PRIOR_ZIPS" ]; then
    py -3.14 "$REPO/scripts/release_incremental.py" tree-pack --pack "$MC2_RELEASE_TREE_PACK" --dest "$STAGE/gamedata"
fi
# Owner 12-05: no high-poly tree models and no vegetation population in the release. Every model_overrides tree dir
# (island_tree_*, broadleaf-*, ...) and cooked/*.mci recipe goes; models.json stays as an EMPTY list so the engine
# keeps its stock trees. The runtime caches (cache/veg-population *.vpb, cache/content-model) are never copied.
rm -rf "$STAGE/gamedata/data/model_overrides" "$STAGE/gamedata/cache"
mkdir -p "$STAGE/gamedata/data/model_overrides"
printf '{"overrides": []}\n' > "$STAGE/gamedata/data/model_overrides/models.json"
find "$STAGE/gamedata" -name '*.vpb' -type f -delete
# The local Gaea terrain experiment is not part of the release mission catalog.
rm -rf "$STAGE/gamedata/data/missions/gaea_peaks_01.beauty"
rm -f "$STAGE/gamedata/data/missions/gaea_peaks_01.fit" "$STAGE/gamedata/data/missions/gaea_peaks_01.pak" \
    "$STAGE/gamedata/data/art/missionmaps/gaea_peaks_01.png"
find "$STAGE/gamedata/data/textures" -maxdepth 1 -name "*.burnin.tga" -delete
find "$STAGE/gamedata/data/movies" -maxdepth 1 -iname "*.bik" -delete 2>/dev/null || true
# Owner 12-04: no loose .txm terrain-tile cache (the engine rebuilds it) and no CPU-water *.water*.tga (the Vulkan GPU
# water never samples them). Rules live in tools/assets/pack_assets.py runtime_cache_rule; campaign zips apply the same
# rule in tools/import_campaign.py write_release_campaigns.
py -3.14 -c "import sys; sys.path.insert(0, sys.argv[1]); from assets.pack_assets import prune_runtime_cache; prune_runtime_cache(sys.argv[2], 'gamedata: ')" "$REPO/tools" "$STAGE/gamedata"
[ -n "$PRIOR_ZIPS" ] || cp "$DEPLOY"/*.fst "$STAGE/gamedata/"
cp "$DEPLOY"/{mc2.exe,system.cfg} "$STAGE/gamedata/"
# The campaigns import in parallel worker installs (tools/release_import.py; MC2_RELEASE_IMPORT_JOBS, 1 = the serial
# importer) and are then packaged by import_campaign.release_campaigns unchanged.
if [ -n "$PRIOR_ZIPS" ]; then
    py -3.14 "$REPO/scripts/release_incremental.py" content --lane "$DEPLOY" --camp "$CAMP_DIR" --paks "$RELEASE_PAKS" \
        --stage "$STAGE" --out "$OUTDIR" --prior "$PRIOR_ZIPS" ${MC2_OMNI_OBJECTS:+--omni "$MC2_OMNI_OBJECTS"}
elif [ "${MC2_RELEASE_BASE_ONLY:-0}" = "1" ]; then
    RELEASE_PAKS="$RELEASE_PAKS" RELEASE_BURNINS="$SRCDATA/textures/burnin_4x" RELEASE_MOVIES="$DEPLOY/data/movies" \
        py -3.14 "$REPO/tools/release_import.py" --base-only \
        --deploy "$STAGE/gamedata" --release-zip-dir "$OUTDIR"
else
    RELEASE_PAKS="$RELEASE_PAKS" RELEASE_BURNINS="$SRCDATA/textures/burnin_4x" RELEASE_MOVIES="$DEPLOY/data/movies" \
        py -3.14 "$REPO/tools/release_import.py" "$MC2_CAMPAIGN_SOURCES" \
        --deploy "$STAGE/gamedata" --release-zip-dir "$OUTDIR"
fi
# The paks, gamedata data/, art, movies and engine trees are packed together into mc2-base-ptN.zip below.
# data/hdr ships only the cooked sky tiers (owner 12-08; pack_assets.is_release_excluded_sky drops the 16K masters, the EXR
# sources and the licence texts from the stage and the paks). The 16K masters must never ship; every picked sky must.
if [ -d "$STAGE/gamedata/data/hdr" ] && ls "$STAGE/gamedata/data/hdr" | grep -i -E '_16k|\.exr$|\.txt$' | grep -q .; then
    echo "[gamedata] FAIL: a 16K master, EXR or licence text survived in data/hdr"; exit 1
fi
py -3 "$REPO/scripts/install_sky_tiers.py" "$STAGE/gamedata" --tier "${MC2_RELEASE_SKY_TIER:-8}" --check >/dev/null \
    || { echo "[gamedata] FAIL: the cooked sky tiers are missing or altered in the release stage"; exit 1; }
# Sanity: the staged gamedata must NOT carry loose burnin tgas or .BIK movies.
if find "$STAGE/gamedata/data" -iname "*.burnin.tga" -print -quit | grep -q .; then
    echo "[gamedata] FAIL - burnin.tga leaked into the gamedata stage"; exit 1
fi
if find "$STAGE/gamedata/data" -iname "*.bik" -print -quit | grep -q .; then
    echo "[gamedata] FAIL - .BIK leaked into the gamedata stage"; exit 1
fi
# Sanity (BEAUTY-SIDECAR-INSTALL-GATE-1, 2026-07-30): terrain-beautify sidecars
# under data/missions/<stem>.beauty/ must survive the staging copy. This is the
# SECOND half of the gate — it only proves the `cp -r` above did not drop them.
# The FIRST half (the one that actually catches the v0.5.2 loss) is the
# check-beauty-sidecars.py preflight near the top of this script: for v0.5.2
# $DEPLOY was overridden to the fresh release lane
# A:/Games/mc2-opengl/releases/mc2-win64-v0.5.1, which had ZERO .beauty dirs
# because deploy_payload.py carries exe/shaders/manifest only and nobody ran the
# manual sidecar copy for that lane. There was nothing here to drop, so a
# copy-integrity check alone would have passed the broken cut.
# This assertion still earns its place: it compares COUNTS, so a partial copy
# cannot pass by shipping one token .beauty file.
src_beauty=$(find "$DEPLOY/data/missions" -mindepth 2 -path "*.beauty/*" ! -path "*/gaea_peaks_01.beauty/*" ! -ipath '*/missions/*.beauty/visual_height_16x.r32' ! -iname '*.bak-bilinear' -type f 2>/dev/null | wc -l)
zip_beauty=$(find "$STAGE/gamedata/data/missions" -mindepth 2 -path "*.beauty/*" -type f 2>/dev/null | wc -l)
if [ "$src_beauty" -gt 0 ] && [ "$zip_beauty" -lt "$src_beauty" ]; then
    echo "[gamedata] FAIL — beauty sidecars dropped by staging:"
    echo "           $DEPLOY/data/missions has $src_beauty file(s) under *.beauty/,"
    echo "           the staged gamedata has $zip_beauty. The engine reads these from"
    echo "           data/missions/<stem>.beauty/ and fails SILENTLY when absent."
    echo "           Check the 'cp -r \$DEPLOY/data' above and free space on \$STAGE"
    echo "           (\$STAGE is a mktemp -d, i.e. the SYSTEM temp drive, not \$OUTDIR)."
    exit 1
fi
echo "[gamedata] beauty sidecars: $zip_beauty file(s) (source has $src_beauty)"

# ---------- movies (packed into mc2-base-ptN.zip) ----------
# Operation intro and unit briefing cinematics. Source: $DEPLOY/data/movies/*.BIK.
# Sidecar WAVs (cinema1..5.wav) ride in the base parts alongside data/sound/
# — that ladder is what makes the Operation intros audible in our FFmpeg path.
echo "[movies] staging"
mkdir -p "$STAGE/movies/data/movies"
shopt -s nullglob nocaseglob
biks=( "$DEPLOY"/data/movies/*.bik )
shopt -u nocaseglob
if [ "${#biks[@]}" -eq 0 ]; then
    echo "[movies] FAIL — no .BIK in $DEPLOY/data/movies/"; exit 1
fi
for f in "${biks[@]}"; do cp -f "$f" "$STAGE/movies/data/movies/"; done
py -3 "$REPO/scripts/release_asset_guard.py" "$STAGE/movies"
echo "[movies] ${#biks[@]} BIK files staged"

# ---------- art (packed into mc2-base-ptN.zip) ----------
if [ -z "$PRIOR_ZIPS" ] && [ -d "$SRCDATA/art_4x_gpu" ]; then
    mkdir -p "$STAGE/art/data"
    cp -r "$SRCDATA/art_4x_gpu" "$STAGE/art/data/art"
    py -3 "$REPO/scripts/release_asset_guard.py" "$STAGE/art"
fi

# ---------- interface remaster (loose data/art TGAs in mc2-base-ptN.zip) ----------
# Owner-made 4x tiles from E:/mc2-live/release-inputs/ui-remaster-4x/<set> (loading, menu; MC2_RELEASE_UI_DIR overrides the root), sha-pinned in
# scripts/release-ui-remaster-<set>.sha256. The incremental cut stages them in release_incremental.py content.
if [ -z "$PRIOR_ZIPS" ]; then
    py -3 -c "import sys, os, pathlib; sys.path.insert(0, sys.argv[1]); import release_packer as p; p.stage_ui_remaster_sets(pathlib.Path(sys.argv[2]))" "$REPO/scripts" "$STAGE"
fi

# The ten baked ground files (not in git), verified again against their pins as they are staged.
py -3 "$REPO/scripts/release_incremental.py" require-baked --stage "$STAGE"

# ---------- engine (packed into mc2-base-ptN.zip) ----------
# mc2.exe + shaders/ + runtime DLLs at the install root + assets/ (font data)
# + *.cfg prefs files at the install root.
# Excludes data/ and FSTs (those live in the gamedata stage).
#
# assets/ carries .d3f + .glyph font data needed by the gos_font.cpp D3F
# loader (introduced 2026-04-25 by alexbeav). v0.1.1.zip shipped these
# inline, v0.2's per-zip layout dropped them, and v0.3's font sprint
# requires them again — without these files the engine boots but renders
# UI text as boxes.
#
# *.cfg files are required by the sniffer-bypass path in mechcmd2.cpp:971.
# On startup the engine checks for options.cfg; if missing, it sets
# SnifferMode=true and tries CopyFile("minprefs.cfg","options.cfg",...) as
# a self-heal. Without minprefs.cfg the CopyFile silently fails (return
# value ignored) and the user is stuck in an infinite loop where every
# launch shows the IDS_SNIFFER_INIT_MSG dialog ("will now check your
# computer's hardware") and quits without persisting anything. v0.2's
# engine zip shipped options.cfg/orgprefs.cfg/system.cfg explicitly; v0.3
# regressed when this script first codified the packaging recipe and
# forgot the cfg glob. Issue: ThranduilsRing/mc2-vulkan-remastered#22.
echo "[engine] staging"
mkdir -p "$STAGE/engine"
cp "$DEPLOY/mc2.exe" "$STAGE/engine/"
cp -r "$DEPLOY/shaders" "$STAGE/engine/"
if ! find "$STAGE/engine/shaders/vulkan" -name '*.spv' -type f -size +0c -print -quit | grep -q .; then
    echo "[engine] FAIL: missing baked Vulkan SPIR-V"; exit 1
fi
if find "$STAGE/engine/shaders/vulkan" -name '*.spv' -type f -size 0c -print -quit | grep -q .; then
    echo "[engine] FAIL: an empty baked .spv"; exit 1
fi
# The build's shader list rides in the engine part: the release gate and the Linux cut compare against it, so one
# surviving .spv cannot stand in for the set.
(cd "$STAGE/engine/shaders/vulkan" && sha256sum -- *.spv) > "$STAGE/engine/shaders/vulkan/SPV-MANIFEST.txt"
# Pipeline seed: ships beside the shaders, tied to this exe. A manifest from another build fails the cut (it would be ignored at runtime).
rm -f "$STAGE/engine/shaders/vulkan/pipeline_recipes.seed"
# An incremental lane has no loose/stock paks (release_incremental SKIP_BASE; stage_paks put the verified ones in the stage), so the seed
# recording and the precook below, which both play the lane, would mount empty FSTs and die on the first read (lane 711). Hardlink the staged
# paks into the lane until the precook is done (no pak copy or rewrite).
LANE_PAKS=()
if [ -n "$PRIOR_ZIPS" ]; then
    mkdir -p "$DEPLOY/paks"
    for pak in loose.mc2pak stock.mc2pak pack-manifest.json; do
        ln "$STAGE/gamedata/paks/$pak" "$DEPLOY/paks/$pak" || { echo "[lane] FAIL: cannot hardlink the staged $pak into the lane"; exit 1; }
        LANE_PAKS+=("$DEPLOY/paks/$pak")
    done
fi
if [ "$SEED_MANIFEST" = "AUTO" ]; then
    SEED_MANIFEST="$(mktemp -d)/pipeline_recipes.bin"
    py -3 "$REPO/tools/record_pipeline_seed.py" --install "$DEPLOY" --missions mc2_01,mc2_01@low,mc2_01@deck --out "$SEED_MANIFEST" || { echo "[seed] FAIL: could not record the seed (needs a GPU on this machine); set MC2_RELEASE_NO_SEED=1 to ship without one"; exit 1; }
fi
if [ -n "$SEED_MANIFEST" ]; then
    py -3 "$REPO/tools/make_pipeline_seed.py" --manifest "$SEED_MANIFEST" --exe "$STAGE/engine/mc2.exe"         --shaders "$STAGE/engine/shaders/vulkan" --force-validate --install "$STAGE/engine/shaders/vulkan"         || { echo "[seed] FAIL: the manifest does not belong to this mc2.exe; record a new one (see --help)"; exit 1; }
fi
# The in-game campaign importer's file set lives in one list so the closure test and the packager cannot drift.
git -C "$REPO" archive HEAD $(grep -v '^#' "$REPO/scripts/release_importer_files.txt") | tar -x --exclude='.git*' -C "$STAGE/engine"
# The modkit (how-to pages, example scripts and the pure-Python modding tools they call) rides in the base zip's engine files, so a
# zip-only player can follow every page. Tracked files only, from one list, so build output and local junk cannot enter.
git -C "$REPO" archive --prefix=modkit/ HEAD $(grep -v '^#' "$REPO/scripts/release_modkit_files.txt") | tar -x --exclude='.git*' -C "$STAGE/engine"
# The campaign converters come from the tools repo: one commit, named in the list with every file it may bring.
MODKIT_TOOLS="$REPO/scripts/release_modkit_tools.txt"
MODKIT_TOOLS_COMMIT="$(sed -n 's/^commit \([0-9a-f]\{40\}\)$/\1/p' "$MODKIT_TOOLS")"
MODKIT_TOOLS_TMP="$(mktemp -d "$STAGE/modkit-tools.XXXXXX")"
git --git-dir "${MC2_TOOLKIT_GIT:-E:/mc2-live/git/mc2-tools.git}" -c core.autocrlf=false archive "$MODKIT_TOOLS_COMMIT" modkit | tar -x -C "$MODKIT_TOOLS_TMP"
diff <(cd "$MODKIT_TOOLS_TMP/modkit" && find . -type f | sed 's|^\./||' | LC_ALL=C sort) <(grep -v -e '^#' -e '^commit ' "$MODKIT_TOOLS" | LC_ALL=C sort) \
    || { echo "[modkit] FAIL: tools commit $MODKIT_TOOLS_COMMIT does not hold exactly the files of $MODKIT_TOOLS"; exit 1; }
cp -r "$MODKIT_TOOLS_TMP/modkit/." "$STAGE/engine/modkit/"
rm -rf "$MODKIT_TOOLS_TMP"
printf 'Campaign converters: tools commit %s\n' "$MODKIT_TOOLS_COMMIT" > "$STAGE/engine/modkit/CONVERTERS.txt"
echo "[modkit] campaign converters from tools commit $MODKIT_TOOLS_COMMIT"
# The player's own Python (modkit/python): built by the tools repo's script at the same commit, then checked file by file against the
# pinned list. A download failure, a missing file, an extra file or a changed hash stops the release.
MODKIT_PY_TMP="$STAGE/modkit-python.tmp"
MODKIT_PY_LIST="$REPO/scripts/release_modkit_python.sha256"
git --git-dir "${MC2_TOOLKIT_GIT:-E:/mc2-live/git/mc2-tools.git}" -c core.autocrlf=false show "$MODKIT_TOOLS_COMMIT:scripts/make_modkit_python.py" > "$STAGE/make_modkit_python.py" \
    || { echo "[modkit] FAIL: tools commit $MODKIT_TOOLS_COMMIT has no scripts/make_modkit_python.py"; exit 1; }
py -3 "$STAGE/make_modkit_python.py" "$MODKIT_PY_TMP" < /dev/null || { echo "[modkit] FAIL: modkit/python could not be built (network, hash or wheel problem)"; exit 1; }
rm -f "$STAGE/make_modkit_python.py" "$MODKIT_PY_TMP"/Lib/site-packages/scipy-*.whl
diff <(cd "$MODKIT_PY_TMP" && find . -type f | sed 's|^\./||' | LC_ALL=C sort | xargs sha256sum) <(grep -v '^#' "$MODKIT_PY_LIST") > /dev/null \
    || { echo "[modkit] FAIL: modkit/python differs from scripts/release_modkit_python.sha256 (renew the list only after reading why)"; exit 1; }
for lic in LICENSE.txt Lib/site-packages/tpk_ar-LICENSE.txt; do
    [ -s "$MODKIT_PY_TMP/$lic" ] || { echo "[modkit] FAIL: licence text missing: modkit/python/$lic"; exit 1; }
done
for di in "$MODKIT_PY_TMP"/Lib/site-packages/*.dist-info; do
    [ -n "$(find "$di" \( -ipath '*licen*' -o -ipath '*copying*' -o -ipath '*notice*' \) -type f -size +0 | head -1)" ] \
        || { echo "[modkit] FAIL: no licence text in $(basename "$di")"; exit 1; }
done
mv "$MODKIT_PY_TMP" "$STAGE/engine/modkit/python"
echo "[modkit] modkit/python built and verified ($(find "$STAGE/engine/modkit/python" -type f | wc -l) files)"
cp "$REPO/scripts/release_modkit_start_here.txt" "$STAGE/engine/modkit/START-HERE.txt"
# KTX-Software (Apache-2.0): the importer packs textures with it. Taken from the tools folder, never from git; the front finds modkit/bin/ktx.exe.
KTX_SRC="${MC2_KTX_DIR:-A:/Games/mc2-tools/ktx}"
mkdir -p "$STAGE/engine/modkit/bin"
for f in ktx.exe ktx.dll; do
    [ -s "$KTX_SRC/$f" ] || { echo "[modkit] FAIL: $KTX_SRC/$f missing (KTX-Software 4.4.2 for the importer)"; exit 1; }
    cp "$KTX_SRC/$f" "$STAGE/engine/modkit/bin/$f"
done
{ printf 'KTX-Software v4.4.2 (ktx.exe, ktx.dll), Copyright The Khronos Group Inc., https://github.com/KhronosGroup/KTX-Software
Licensed under the Apache License 2.0:

'; cat "$REPO/release/licenses/Apache-2.0.txt"; } > "$STAGE/engine/modkit/bin/LICENSE-KTX-Software.txt"
# The MechWarrior 5 import needs no install on the player's PC: UE Viewer (MIT) with its SDL2 DLL (zlib), and Mw5Extract published
# self-contained for win-x64 (no .NET on the PC). Programs only; every one is named with its sha256 in scripts/release_modkit_bin.sha256
# and the asset guard refuses any other file of these names. The codec DLL of the games (oo2core*) is the player's own and never ships.
UMODEL_SRC="${MC2_UMODEL_DIR:-A:/Games/mc2-tools/umodel}"
for f in umodel_64.exe SDL2_64.dll LICENSE.txt; do
    [ -s "$UMODEL_SRC/$f" ] || { echo "[modkit] FAIL: $UMODEL_SRC/$f missing (UE Viewer umodel_win32 for the importer)"; exit 1; }
done
cp "$UMODEL_SRC/umodel_64.exe" "$UMODEL_SRC/SDL2_64.dll" "$STAGE/engine/modkit/bin/"
cp "$UMODEL_SRC/LICENSE.txt" "$STAGE/engine/modkit/bin/LICENSE-UE-Viewer.txt"
cp "$REPO/release/licenses/SDL2-zlib.txt" "$STAGE/engine/modkit/bin/LICENSE-SDL2.txt"
MW5X_TMP="$STAGE/mw5extract.tmp"
( cd "$REPO/tools/mw5_kit/extract" && dotnet publish Mw5Extract.csproj -c Release -r win-x64 --self-contained true -p:RestoreLockedMode=true \
    -p:DebugType=none -o "$MW5X_TMP/out" --artifacts-path "$MW5X_TMP/art" > "$MW5X_TMP.log" 2>&1 ) \
    || { cat "$MW5X_TMP.log"; echo "[modkit] FAIL: Mw5Extract could not be published (.NET 8 SDK and the NuGet cache are needed on the build machine)"; exit 1; }
( cd "$MW5X_TMP/out" && rm -f *.pdb createdump.exe mscordbi.dll mscordaccore*.dll )
# The licence texts of every package and of the runtime are kept whole in release/notices/Mw5Extract-licenses.txt, whose first line
# names the packages.lock.json they were written for: another package set stops the release until the texts are renewed.
MW5X_LOCK_SUM="$(tr -d '\r' < "$REPO/tools/mw5_kit/extract/packages.lock.json" | sha256sum | cut -d' ' -f1)"
[ "$(head -n 1 "$REPO/release/notices/Mw5Extract-licenses.txt" | tr -d '\r')" = "packages.lock.json (CR removed) sha256 $MW5X_LOCK_SUM" ] \
    || { echo "[modkit] FAIL: release/notices/Mw5Extract-licenses.txt was not written for this packages.lock.json"; exit 1; }
cp "$REPO/release/notices/Mw5Extract-licenses.txt" "$MW5X_TMP/out/LICENSES.txt"
mkdir -p "$STAGE/engine/modkit/bin/Mw5Extract"
cp -r "$MW5X_TMP/out/." "$STAGE/engine/modkit/bin/Mw5Extract/"
rm -rf "$MW5X_TMP" "$MW5X_TMP.log"
diff <(cd "$STAGE/engine/modkit/bin" && find . -type f ! -name 'ktx.*' ! -name 'LICENSE-*' | sed 's|^\./||' | LC_ALL=C sort | xargs sha256sum | LC_ALL=C sort -k2) \
     <(grep -v '^#' "$REPO/scripts/release_modkit_bin.sha256" | LC_ALL=C sort -k2) > /dev/null \
    || { echo "[modkit] FAIL: modkit/bin differs from scripts/release_modkit_bin.sha256 (renew the list only after reading why)"; exit 1; }
echo "[modkit] UE Viewer and self-contained Mw5Extract staged and verified ($(du -sm "$STAGE/engine/modkit/bin" | cut -f1) MB)"
cp "$REPO/release/notices/CREDITS.txt" "$STAGE/engine/"
if [ -d "$DEPLOY/assets" ]; then
    cp -r "$DEPLOY/assets" "$STAGE/engine/"
fi
# Mission Editor ships in the engine zip alongside mc2.exe (2026-05-25:
# editor + game share one install; mc2-editor/ has been collapsed into v0.4).
# .pdb is intentionally excluded (46 MB; ships separately on demand).
if [ -f "$DEPLOY/Mission Editor.exe" ]; then
    cp "$DEPLOY/Mission Editor.exe" "$STAGE/engine/"
fi
cp "$DEPLOY/crashpad_handler.exe" "$STAGE/engine/"
cp "$DEPLOY/mc2_updater.exe" "$STAGE/engine/"
if [ -f "$STAGE/engine/Mission Editor.exe" ]; then
    printf '%s\r\n' '@echo off' 'cd /d "%~dp0" || exit /b 1' '"mc2.exe" --editor %* 2>editor-stderr.log' > "$STAGE/engine/run-editor.bat"
fi
# Example mods (documented in the modding guide + STARTER-GUIDE): shipped from
# the REPO tree (canonical, reviewed content) — NOT from the deploy's mods/
# dir, which accumulates local/third-party mods that must never leak into a
# public zip. mods/dist (packed .mc2mod artifacts) is build output, excluded.
echo "[engine] staging examples (mods/examples/ in the repo, examples/mods/ in the zip) outside active mods/"
mkdir -p "$STAGE/engine/examples/mods"
for moddir in "$REPO"/mods/examples/*/; do
    [ -d "$moddir" ] || continue
    modname="$(basename "$moddir")"
    [ "$modname" = "dist" ] && continue
    cp -r "$moddir" "$STAGE/engine/examples/mods/$modname"
done
# Only reviewed runtime DLLs ship. Missing dependencies fail the cut.
while IFS= read -r dll || [ -n "$dll" ]; do
    dll="${dll%$'\r'}"
    [ -f "$DEPLOY/$dll" ] || { echo "[engine] missing runtime: $dll"; exit 1; }
    cp "$DEPLOY/$dll" "$STAGE/engine/"
done < "$REPO/scripts/release-dlls.txt"
# Editor splashes at the deploy root (esplash.bmp, tacsplash.bmp).
for f in "$DEPLOY"/esplash.bmp "$DEPLOY"/tacsplash.bmp; do
    [ -e "$f" ] && cp "$f" "$STAGE/engine/"
done
# Factory preferences only. First launch creates options.cfg from hiprefs.cfg;
# never distribute the packager's personal settings or harness configurations.
for cfg in minprefs.cfg orgprefs.cfg prefs.cfg system.cfg; do
    cp "$DEPLOY/$cfg" "$STAGE/engine/"
done
cp "$REPO/res/hiprefs.cfg" "$STAGE/engine/"
# Pre-cooked content (owner 12-08: shipped content is cooked in the runtime format, the game only loads it): the stock shapes cooked by
# THIS cut's cooker (mc2_mod_load must carry the same sha as $DEPLOY/mc2.exe, precook_pack.py checks) and written beside the exe as
# precooked.mc2pc. Sources the release does not ship (model_overrides, stripped above) are left out. MC2_RELEASE_NO_PRECOOK=1 = explicit opt-out.
if [ "${MC2_RELEASE_NO_PRECOOK:-0}" != "1" ]; then
    MOD_LOAD="${MC2_MOD_LOAD:-$REPO/build64-release/mc2_mod_load.exe}"
    [ -f "$MOD_LOAD" ] || { echo "[precook] FAIL: $MOD_LOAD missing; build target mc2_mod_load at the release sha (or MC2_RELEASE_NO_PRECOOK=1)"; exit 1; }
    py -3.14 "$REPO/tools/precook_pack.py" run --install "$DEPLOY" --mod-load "$MOD_LOAD" --only base --out-root "$STAGE/engine"         --exclude-prefix data/model_overrides/ || { echo "[precook] FAIL: base pack"; exit 1; }
    [ -s "$STAGE/engine/precooked.mc2pc" ] || { echo "[precook] FAIL: no precooked.mc2pc staged"; exit 1; }
    # PRECOOK-02: the release carries no raw static model source the pack already holds cooked (the game loads the pack source-free).
    # Static sources the pack does NOT list are reported ("left raw"): they ship as before and show up in the proof as an uncooked class.
    py -3.14 "$REPO/tools/precook_pack.py" prune --pack "$STAGE/engine/precooked.mc2pc" --root "$STAGE/gamedata" || { echo "[precook] FAIL: prune"; exit 1; }
fi
rm -f "${LANE_PAKS[@]}"
py -3 "$REPO/scripts/release_asset_guard.py" "$STAGE/engine"
py -3 - "$REPO" "$STAGE/engine" <<'PY'
import sys
from pathlib import Path

repo, output = map(Path, sys.argv[1:])
sys.path.insert(0, str(repo / 'scripts'))
from test_release_zip_install import verify_exe_imports

failures = verify_exe_imports(output)
if failures:
    sys.exit('\n'.join(failures))
PY
# Sanity: the staged engine must contain the factory preference files.
for required_cfg in hiprefs.cfg minprefs.cfg orgprefs.cfg prefs.cfg system.cfg; do
    if [ ! -f "$STAGE/engine/$required_cfg" ]; then
        echo "[engine] FAIL - $required_cfg missing from the engine stage (sniffer-loop regression)"; exit 1
    fi
done
# Sanity: the update helper ships beside mc2.exe (1560); the game opens the release page without it.
[ -s "$STAGE/engine/mc2_updater.exe" ] || { echo "[engine] FAIL - mc2_updater.exe missing from the engine stage"; exit 1; }
# Sanity: editor binary + launcher must ship (2026-05-25 editor+game shared install). Skip if DEPLOY doesn't have the
# editor yet (allows running this script against a game-only install during dev).
if [ -f "$DEPLOY/Mission Editor.exe" ]; then
    for required_editor in "Mission Editor.exe" "run-editor.bat"; do
        if [ ! -f "$STAGE/engine/$required_editor" ]; then
            echo "[engine] FAIL - '$required_editor' missing from the engine stage"; exit 1
        fi
    done
fi
# Sanity: the gamedata must carry the editor's Buildings.csv (v0.1.1 stock; required by the editor (EditorInterface*.cpp)).
if [ -f "$DEPLOY/data/art/Buildings.csv" ] && [ ! -f "$STAGE/gamedata/data/art/Buildings.csv" ]; then
    echo "[gamedata] FAIL - Buildings.csv missing from the gamedata stage (editor regression)"; exit 1
fi

# ---------- pack: the base game into the fewest <2 GiB parts, then the player guides and checksums ----------
echo "[pack] filling mc2-base-ptN.zip"
py -3 "$REPO/scripts/release_packer.py" base --stage "$STAGE" --out "$OUTDIR"
py -3 "$REPO/scripts/release_packer.py" guides --out "$OUTDIR"
# Check the actual player parts before promotion, including incremental cuts.
bash "$REPO/scripts/verify_startup_payload.sh" "$STAGE/engine" "$OUTDIR"
for archive in "$OUTDIR"/*.zip; do
    bytes=$(wc -c < "$archive")
    if [ "$bytes" -ge 2147483648 ]; then
        echo "[release] FAIL — ${archive##*/} exceeds 2 GiB ($bytes bytes)"
        exit 1
    fi
    py -3 "$REPO/scripts/release_asset_guard.py" "$archive"
    echo "[release] guard PASS ${archive##*/} ($bytes bytes)"
done

py -3 "$REPO/scripts/release_packer.py" sums --out "$OUTDIR"
py -3 "$REPO/scripts/check_release_docs.py" --zip-dir "$OUTDIR"
# MC2_EXPECT_STABLE_SUMS=<sha256sum-format file> pins the engine-independent zips (e.g. the uploaded draft's SHA256SUMS.txt);
# a drift stops the cut before it replaces the output.
if [ -n "${MC2_EXPECT_STABLE_SUMS:-}" ]; then
    py -3.14 "$REPO/scripts/release_incremental.py" check --out "$OUTDIR" --expect-stable-sums "$MC2_EXPECT_STABLE_SUMS"
fi
py -3 - "$REPO" "$STAGE/engine" "$FINAL_OUTDIR" <<'PY'
import sys
from pathlib import Path

repo, engine, output = map(Path, sys.argv[1:])
sys.path.insert(0, str(repo / "scripts"))
from release_packer import archive_symbols
from test_release_zip_install import exe_fingerprint

try:
    archive_symbols(engine, repo / "build64-release", output, Path("E:/mc2-live/crashes"),
                    exe_fingerprint.extract(engine / "mc2.exe")["sha"])
except (OSError, ValueError) as exc:
    sys.exit(f"[symbols] FAIL: {exc}")
PY
promote_release_set "$CUT_DIR" "$FINAL_OUTDIR"
OUTDIR="$FINAL_OUTDIR"

# A tarball's player guide is a template in the repo (the data step is filled in when the tarball is cut), so the
# upload check reads the rendered copy from inside the tarball: every file name it uses must be a real upload.
refer_tarball_guide() {  # tarball guide-name
    local scratch
    scratch=$(mktemp -d)
    tar --force-local -xzf "$1" -C "$scratch" "$2"
    local status=0
    py -3 "$REPO/scripts/check_release_docs.py" --zip-dir "$OUTDIR" --refer "$(cygpath -m "$scratch" 2>/dev/null || echo "$scratch")/$2" || status=$?
    rm -rf "$scratch"
    return $status
}

# Linux x86-64 tarball from the same zips (shared paks and campaigns); LINUX_INSTALL is a Linux install holding
# mc2, crashpad_handler and shaders/vulkan. The tarball lands in $OUTDIR with the zips.
if [ -n "${LINUX_INSTALL:-}" ]; then
    py -3 "$REPO/scripts/build_release_linux.py" --zip-dir "$OUTDIR" --linux-install "$LINUX_INSTALL" \
        --out "$OUTDIR" ${LINUX_EDITOR:+--editor "$LINUX_EDITOR"}
    # The tarball is an upload beside the zips: SHA256SUMS.txt lists it and INSTALL-LINUX.txt may only name real files.
    py -3 "$REPO/scripts/release_packer.py" sums --out "$OUTDIR"
    refer_tarball_guide "$OUTDIR/mc2-linux-x86_64.tar.gz" INSTALL-LINUX.txt
    # A tarball that cannot start from the zips must not ship: extract the base zips and the tarball into an empty folder
    # the way INSTALL-LINUX.txt says, then reach the main menu and a mission frame (runs on the build box; fails closed).
    py -3 "$REPO/scripts/test_linux_clean_install.py" --zip-dir "$OUTDIR" --box
fi

# EXPERIMENTAL macOS Apple Silicon tarball from the same zips. MACOS_RUNTIME is the output of
# `build_release_macos.py bundle` run on the Mac (mc2, crashpad_handler, lib/*.dylib, vulkan/, shaders/vulkan), copied
# here: the bundle step needs otool and codesign, the package step does not. The tarball lands in $OUTDIR with the zips.
if [ -n "${MACOS_RUNTIME:-}" ]; then
    py -3 "$REPO/scripts/build_release_macos.py" package --zip-dir "$OUTDIR" --runtime "$MACOS_RUNTIME" --out "$OUTDIR"
    py -3 "$REPO/scripts/release_packer.py" sums --out "$OUTDIR"
    refer_tarball_guide "$OUTDIR/mc2-macos-arm64-experimental.tar.gz" INSTALL-MACOS.txt
fi

echo
echo "Done. Zips in $OUTDIR :"
ls -lh "$OUTDIR"/*.zip

echo
echo "RELEASE GATE (do NOT publish until this passes):"
echo "  py -3 scripts/test_release_zip_install.py --engine-build \"$REPO/build64-release\" --zip-dir \"$OUTDIR\""
echo "  -> installs the zips ONLY (no dev deploy) into a temp tree, verifies,"
echo "     runs lite and menu smokes, writes release_install_{manifest.csv,report.json}."
echo "  Archive release_install_report.json (verdict must be PASS) WITH the zips."
echo "  See docs/release-checklist.md."
