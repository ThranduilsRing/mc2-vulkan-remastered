#!/usr/bin/env python3
"""Summarise an inventory.json written by probe.py (resolution / fps / audio groups, totals)."""
import json, collections, sys
d = json.load(open(sys.argv[1]))
print(len(d), "clips")
c = collections.Counter((x["w"], x["h"], x["avg_fps"], len(x["audio"]), x["audio"][0]["rate"] if x["audio"] else 0) for x in d)
for k, v in sorted(c.items()):
    print(v, k)
print(sum(x["frames"] for x in d), "frames", round(sum(x["duration"] for x in d)), "sec")
print("no audio:", [x["name"] for x in d if not x["audio"]])
