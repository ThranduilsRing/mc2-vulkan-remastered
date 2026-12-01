"""Prepare/grade SDL migration receipts; games are run separately by run_smoke.py.

prepare writes the existing input player's commands. check consumes kept smoke,
AudioBackend doctest, and traced player-path logs; --baseline compares SDL3
against the SDL2 receipt. Missing coverage is NOT RUN and makes the gate fail.
"""
import argparse
import json
from pathlib import Path
import re


INPUT_CASES = (
    "key-edge-repeat", "flush-held", "key-held", "key-release", "key-free",
    "key-tie", "key-shift", "key-return", "key-escape", "focus-loss",
    "focus-regain", "mouse-absolute-relative", "mouse-last-motion",
    "mouse-wheel", "mouse-frame-reset", "mouse-focus-quarantine", "mouse-down", "mouse-held",
    "mouse-drag-ownership", "mouse-capture", "mouse-capture-held", "mouse-capture-rearm", "mouse-up",
)
# These require separate observations beyond the state-polling probe. Keeping
# them explicit prevents a green simulation or synthetic input from claiming
# hardware/text/window/audio parity.
REQUIRED = INPUT_CASES + (
    "text-input", "mouse-five-buttons", "dpi-scaling", "window-resize",
    "fullscreen-toggle", "sfx-music", "cinematic-av-sync", "comm-av-sync",
    "window-hidden-resize", "fullscreen-hidden-toggle",
)


def grade(input_log, audio_log="", video_log="", comm_log=""):
    rows = dict.fromkeys(REQUIRED, "NOT RUN")
    observed = re.findall(r"\[INPUT_SCRIPT v1\] frame=\d+ cmd=mark SDL_ACCEPT ([\w-]+) (PASS|FAIL)", input_log)
    for name, verdict in observed:
        if name in rows:
            # A later PASS must not hide an earlier failed observation.
            rows[name] = "FAIL" if verdict == "FAIL" or rows[name] == "FAIL" else "PASS"
    cases = re.search(r"test cases:\s*(\d+)\s*\|\s*(\d+) passed\s*\|\s*(\d+) failed", audio_log)
    if cases and "AudioBackend PCM:" in audio_log:
        rows["sfx-music"] = "PASS" if int(cases[1]) > 0 and cases[1] == cases[2] and cases[3] == "0" else "FAIL"
    # Clock observations must include >1 second of progression, not just a
    # zero/zero startup sample. Separate movie classes remain separate rows.
    clocks = {}
    for name, log in (("cinematic-av-sync", video_log), ("comm-av-sync", comm_log)):
        sync = re.findall(r"sync: video_pts=([\d.]+) audio_pts=([\d.]+) offset_ms=([-\d.]+)", log)
        offsets = [float(s[2]) for s in sync]
        has_audio = "audio=1" in log and re.search(r"\[AUDIO_START\].*channel=video-pcm", log)
        if has_audio and len(sync) >= 2 and any(float(b[1]) - float(a[1]) >= 1 for a, b in zip(sync, sync[1:])):
            rows[name] = "PASS" if max(map(abs, offsets)) <= 100 and "master clock fallback" not in log else "FAIL"
        clocks[name] = {"samples": len(sync), "max_abs_offset_ms": max(map(abs, offsets), default=None)}
    return {"rows": rows, "clocks": clocks}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    sub = ap.add_subparsers(dest="action", required=True)
    prepare = sub.add_parser("prepare")
    prepare.add_argument("script", type=Path)
    check = sub.add_parser("check")
    check.add_argument("--input-log", type=Path, required=True)
    check.add_argument("--audio-log", type=Path)
    check.add_argument("--video-log", type=Path)
    check.add_argument("--comm-log", type=Path)
    check.add_argument("--baseline", type=Path)
    check.add_argument("--out", type=Path, required=True)
    args = ap.parse_args()
    if args.action == "prepare":
        args.script.parent.mkdir(parents=True, exist_ok=True)
        args.script.write_text("wait 10\nsdlcheck\nmark SDL_ACCEPT_DONE\n", encoding="utf-8")
        print(args.script)
        return 0
    def read(path):
        data = path.read_bytes() if path else b""
        encoding = "utf-16" if data.startswith((b"\xff\xfe", b"\xfe\xff")) else "utf-8-sig"
        return data.decode(encoding, errors="replace")
    result = grade(read(args.input_log), read(args.audio_log), read(args.video_log), read(args.comm_log))
    if args.baseline:
        baseline = json.loads(read(args.baseline))["rows"]
        result["differences"] = {name: {"baseline": baseline.get(name), "candidate": verdict}
                                 for name, verdict in result["rows"].items() if baseline.get(name) != verdict}
    result["passed"] = all(v == "PASS" for v in result["rows"].values()) and not result.get("differences")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    for name, verdict in result["rows"].items():
        print(f"{name}: {verdict}")
    return 0 if result["passed"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
