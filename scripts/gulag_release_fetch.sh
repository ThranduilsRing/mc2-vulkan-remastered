#!/bin/bash
# Fetch + unpack the public 0.1.3 release (what a player downloads) into /workspace/lanes/rel013 on the box; idempotent.
set -eu
D=/workspace/lanes/rel013; mkdir -p $D/zips $D/inst; cd $D/zips
U=https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/download/vulkan-0.1.3
df -h /workspace | tail -1
for f in mc2-base-pt1 mc2-base-pt2 mc2-campaigns-pt1 mc2-campaigns-pt2 mc2-update-0.1.3 SHA256SUMS; do
  ext=zip; [ $f = SHA256SUMS ] && ext=txt
  # --fail: an HTTP error page must not be saved as the zip; download to .part and rename so an interrupted fetch is never mistaken for a finished one
  [ -s $f.$ext ] || { curl -sSL --fail --retry 3 -o $f.$ext.part $U/$f.$ext && mv $f.$ext.part $f.$ext; }
done
if ! sha256sum -c SHA256SUMS.txt > sums.log 2>&1; then   # a bad zip is removed so the next run refetches it, and this run fails
  tail -6 sums.log; for f in $(grep -- ': FAILED' sums.log | cut -d: -f1); do rm -f "$f"; done
  echo "checksum failure: bad files removed, rerun to refetch" >&2; exit 1
fi
tail -6 sums.log
cd $D/inst
for f in mc2-base-pt1 mc2-base-pt2 mc2-campaigns-pt1 mc2-campaigns-pt2 mc2-update-0.1.3; do unzip -oq ../zips/$f.zip; done
ls $D/inst | head -30; du -sh $D/inst
