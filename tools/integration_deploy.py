"""Only the approved game install, via the existing green-gate publish path."""
import csv
import subprocess
from pathlib import Path

from integration_gate import Red, digest, run
from integration_journal import read

TARGET = Path("A:/Games/mc2-opengl/mc2-win64-v0.4")
MAINT = Path("A:/Games/mc2-maintools")


def installed(candidate):
    manifest = TARGET / ".deployed_manifest.csv"
    if not manifest.is_file():
        return None
    with manifest.open(newline="", encoding="utf-8") as stream:
        next(stream, None)
        for row in csv.DictReader(stream):
            if row["relpath"].lower() == "mc2.exe" and row["src_commit"] == candidate:
                if digest(TARGET / "mc2.exe") == row["sha256"]:
                    return row["sha256"]
    return None


def safe(state, candidate):
    approval = state / "publish-approved.json"
    if not approval.exists() or read(approval) != {"candidate": candidate, "target": str(TARGET)}:
        return False
    if TARGET.resolve() != TARGET or not TARGET.is_dir():
        raise Red("unexpected publish target")
    return subprocess.run(["py", "-3", "A:/Games/mc2-ops/whose_mc2.py"], timeout=30).returncode == 0


def deploy(slot, proof, candidate):
    identity = installed(candidate)
    if not identity:
        run(slot, proof / "publish.log", "scripts/merge_gate.py", "--expect-head", candidate, "--publish")
        identity = installed(candidate)
    if not identity:
        raise Red("installed manifest or executable mismatch")
    return identity


def smoke(slot, proof, candidate, identity):
    if installed(candidate) != identity:
        raise Red("installed executable changed")
    run(slot, proof / "promotion.log", "scripts/run_smoke.py", "--lite", "--keep-logs",
        "--exe", TARGET / "mc2.exe")
    if installed(candidate) != identity:
        raise Red("installed executable changed during smoke")
