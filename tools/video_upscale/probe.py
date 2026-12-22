#!/usr/bin/env python3
"""Inventory every source movie: size, fps, frame count, duration, audio -> JSON on stdout.
usage: probe.py <movies_dir>"""
import json, subprocess, sys, hashlib
from pathlib import Path

def probe(p):
    j = json.loads(subprocess.check_output(["ffprobe", "-v", "error", "-count_frames", "-show_streams", "-show_format", "-of", "json", str(p)], creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)))
    v = next(s for s in j["streams"] if s["codec_type"] == "video")
    a = [s for s in j["streams"] if s["codec_type"] == "audio"]
    return {"name": p.name, "sha256": hashlib.sha256(p.read_bytes()).hexdigest(), "w": v["width"], "h": v["height"],
            "r_fps": v["r_frame_rate"], "avg_fps": v["avg_frame_rate"], "frames": int(v.get("nb_read_frames") or 0),
            "duration": float(j["format"].get("duration", 0)), "vcodec": v["codec_name"], "pix_fmt": v.get("pix_fmt"),
            "audio": [{"codec": s["codec_name"], "rate": int(s["sample_rate"]), "ch": s["channels"]} for s in a]}

if __name__ == "__main__":
    d = Path(sys.argv[1])
    print(json.dumps([probe(p) for p in sorted(d.iterdir()) if p.suffix.lower() == ".bik"], indent=1))
