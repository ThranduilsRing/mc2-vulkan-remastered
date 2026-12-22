#!/usr/bin/env python3
"""Frames and output pixels per resolution group of inventory.json (for full-batch time estimates). usage: estimate.py inventory.json"""
import json, sys, collections
d = json.load(open(sys.argv[1])); g = collections.defaultdict(lambda: [0, 0, 0.0])
for x in d:
    k = f'{x["w"]}x{x["h"]}'; g[k][0] += 1; g[k][1] += x["frames"]; g[k][2] += x["duration"]
for k, (n, f, s) in sorted(g.items(), key=lambda t: -t[1][1]): print(f"{k:>9} clips={n:3d} frames={f:6d} sec={s:7.0f}")
print("total frames", sum(v[1] for v in g.values()), "seconds", round(sum(v[2] for v in g.values())))
