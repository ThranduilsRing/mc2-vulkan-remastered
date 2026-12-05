#!/usr/bin/env bash
# Box proof rows for the data-path seam: a hardlink copy of the lane install ($I) altered on purpose, then run.
#   py -3 tools/box_run.py --gpu auto -- 'gpu:bash scripts/box_install_variant.sh recase'   # re-cased stock names
#   py -3 tools/box_run.py --gpu auto -- 'gpu:bash scripts/box_install_variant.sh mods'     # mixed-case mod tree mounts
#   py -3 tools/box_run.py --gpu auto -- 'sh:bash scripts/box_install_variant.sh empty'     # no stock files: clean exit + message
#   py -3 tools/box_run.py --gpu auto -- 'gpu:bash scripts/box_install_variant.sh recase-full'  # EVERY data dir Capitalized, every file UPPER
# Renames only change the copy's directory entries (the golden's inodes are shared, never rewritten).
set -u
variant=${1:?recase|mods|empty}
: "${I:?run through tools/box_run.py (needs \$I and \$OUT)}"
R="$(dirname "$I")/tmp/variant-$variant"
rm -rf "$R"; mkdir -p "$R"
cp -alL "$I/." "$R/" || { echo "VARIANT_COPY_FAILED"; exit 9; }
upper() { local d=$1 f; for f in "$d"/*; do [ -e "$f" ] || continue; local b=${f##*/} u; u=$(printf %s "$b" | tr a-z A-Z); [ "$b" = "$u" ] || mv "$f" "$d/$u"; done; }

case $variant in
recase)
    mv "$R/system.cfg" "$R/System.CFG"
    for f in "$R"/*.fst; do b=${f##*/}; mv "$f" "$R/$(printf %s "${b%.fst}" | tr a-z A-Z).FST"; done
    mv "$R/data" "$R/Data"
    mv "$R/Data/missions" "$R/Data/Missions"; upper "$R/Data/Missions"
    mv "$R/Data/tgl" "$R/Data/TGL"; upper "$R/Data/TGL/128"
    ls "$R" | head -40; ls "$R/Data/Missions" | head -5
    ;;
recase-full)
    mv "$R/system.cfg" "$R/System.CFG"
    for f in "$R"/*.fst; do b=${f##*/}; mv "$f" "$R/$(printf %s "${b%.fst}" | tr a-z A-Z).FST"; done
    mv "$R/data" "$R/Data"
    python3 - "$R/Data" <<'PY'
import os, sys
n = 0
for dirpath, dirs, files in os.walk(sys.argv[1], topdown=False):
    for name in files:
        if name.upper() != name:
            os.rename(os.path.join(dirpath, name), os.path.join(dirpath, name.upper())); n += 1
    for name in dirs:
        cap = name[:1].upper() + name[1:]
        if cap != name and not os.path.exists(os.path.join(dirpath, cap)):
            os.rename(os.path.join(dirpath, name), os.path.join(dirpath, cap)); n += 1
print("recased entries:", n)
PY
    ls "$R/Data" | head -30; ls "$R/Data/Missions" | head -5
    ;;
mods)
    m="$R/mods/Sample_Mixed"
    mkdir -p "$m/Data/Objects"
    cp "$S/examples/mods/sample_new_variant/data/objects/atlas.csv" "$m/Data/Objects/ATLAS.CSV"
    sed 's/"sample_new_variant"/"Sample_Mixed"/' "$S/examples/mods/sample_new_variant/mod.json" > "$m/mod.json"
    export MC2_ACTIVE_MOD=Sample_Mixed
    ;;
empty)
    rm -f "$R/system.cfg" "$R"/*.fst; rm -rf "$R/data/tgl"
    cd "$R" || exit 9
    unset DISPLAY SDL_VIDEODRIVER MC2_LOG
    timeout -k 5 60 ./mc2 > "$OUT/empty.out" 2> "$OUT/empty.err"; rc=$?
    echo "empty-install exit code: $rc"; echo "--- stderr:"; cat "$OUT/empty.err"; echo "--- stdout:"; cat "$OUT/empty.out"
    rm -rf "$R"
    [ "$rc" = 2 ] && grep -q "cannot start: required game files" "$OUT/empty.err"; exit $?
    ;;
esac

export MC2_SMOKE_ARTIFACT_ROOT="$OUT/smokes/variant-$variant"; rm -rf "$MC2_SMOKE_ARTIFACT_ROOT"
python3 scripts/run_smoke.py --lite --keep-logs --exe "$R/mc2"; rc=$?
echo "variant=$variant smoke rc=$rc"
echo "--- evidence (engine logs of this run):"
grep -ah "\[VFS\] mount \(loose\|mod\)\|\[mod\]\|Content errors" $(find "$MC2_SMOKE_ARTIFACT_ROOT" -name '*.log' 2>/dev/null) 2>/dev/null | sort | uniq -c | cut -c1-200
# The loose data/ mount must see the tree whatever its case (an unresolved data/ lists 0 files and the run still passes on the FSTs).
maxloose=$(grep -ah "\[VFS\] mount loose" $(find "$MC2_SMOKE_ARTIFACT_ROOT" -name '*.log' 2>/dev/null) 2>/dev/null | sed 's/.*files=\([0-9]*\).*/\1/' | sort -n | tail -1)
echo "max loose files mounted: ${maxloose:-none}"
[ "${maxloose:-0}" -gt 1000 ] || { echo "LOOSE_MOUNT_EMPTY"; [ "$rc" != 0 ] || rc=3; }
rm -rf "$R"
exit $rc
