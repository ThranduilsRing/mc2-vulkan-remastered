#!/bin/bash
# Run the gulag save against the PUBLIC 0.1.3 release data (unpacked by gulag_release_fetch.sh) with the engine built from HEAD.
# usage: gulag_release_rows.sh <bay|pilots|mission> <present|absent>   (needs $I the lane install, $OUT the report dir)
set -e
R=/workspace/lanes/rel013; run=$R/run
if [ ! -d $run ]; then
  cp -al $R/inst $run
fi
# engine + its libs + any engine-only dirs from the lane install; the release's own data/paks stay as shipped
for f in "$I"/*; do
  b=$(basename "$f")
  if [ -d "$f" ]; then [ -e "$run/$b" ] || cp -al "$f" "$run/$b"
  else case "$b" in *.dll|*.exe) ;; *) cp -f "$f" "$run/$b";; esac; fi
done
# mods present = the two magic packs from the lane install (the release ships none)
mkdir -p $run/mods
for m in magic-ballistic-weapons magic-gamesys-tweaks; do [ -d "$I/mods/$m" ] && [ ! -e "$run/mods/$m" ] && cp -al "$I/mods/$m" "$run/mods/$m"; done
ls $run/mods; ls $run | head -60
python3 scripts/gulag_save_repro.py --install $run --exe $run/mc2 --out $OUT/rel-$1-$2 --screen $1 --mods $2 --timeout 150
