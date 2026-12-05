#!/usr/bin/env bash
# Box proof rows for the data-path seam: a hardlink copy of the lane install ($I) altered on purpose, then run.
#   py -3 tools/box_run.py --gpu auto -- 'gpu:bash scripts/box_install_variant.sh recase'   # re-cased stock names
#   py -3 tools/box_run.py --gpu auto -- 'gpu:bash scripts/box_install_variant.sh mods'     # mixed-case mod tree mounts
#   py -3 tools/box_run.py --gpu auto -- 'sh:bash scripts/box_install_variant.sh empty'     # no stock files: clean exit + message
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
    [ "$rc" = 2 ] && grep -q STOCK_FILES_MISSING "$OUT/empty.err"; exit $?
    ;;
esac

python3 scripts/run_smoke.py --lite --keep-logs --exe "$R/mc2"; rc=$?
echo "variant=$variant smoke rc=$rc"
grep -a "\[VFS\] mount" "$OUT"/smokes/*/*.log 2>/dev/null | head -20
rm -rf "$R"
exit $rc
