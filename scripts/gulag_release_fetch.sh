#!/bin/bash
# Fetch + unpack the public 0.1.3 release (what a player downloads) into /workspace/lanes/rel013 on the box; idempotent.
set -e
D=/workspace/lanes/rel013; mkdir -p $D/zips $D/inst; cd $D/zips
U=https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/download/vulkan-0.1.3
df -h /workspace | tail -1
for f in mc2-base-pt1 mc2-base-pt2 mc2-campaigns-pt1 mc2-campaigns-pt2 mc2-update-0.1.3 SHA256SUMS; do
  ext=zip; [ $f = SHA256SUMS ] && ext=txt
  [ -s $f.$ext ] || curl -sSL --retry 3 -o $f.$ext $U/$f.$ext
done
sha256sum -c SHA256SUMS.txt 2>&1 | tail -6
cd $D/inst
for f in mc2-base-pt1 mc2-base-pt2 mc2-campaigns-pt1 mc2-campaigns-pt2 mc2-update-0.1.3; do unzip -oq ../zips/$f.zip; done
ls $D/inst | head -30; du -sh $D/inst
